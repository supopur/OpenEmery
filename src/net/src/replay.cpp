#include "oe/net/replay.hpp"

#include "oe/net/client.hpp"
#include "oe/net/protocol.hpp"
#include "oe/net/replication.hpp"
#include "oe/net/wire.hpp"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <thread>
#include <utility>

namespace oe::net {
namespace {

// A pause or a reconnect takes at most this long on the timeline.
constexpr double kMaxGap = 2.0;
constexpr double kEpsilon = 1e-7;

std::uint8_t type_of(const ServerMessage& message) {
    return static_cast<std::uint8_t>(message.index());
}
const std::uint8_t kWelcomeType = type_of(ServerMessage{Welcome{}});
const std::uint8_t kStateType = type_of(ServerMessage{State{}});

double end_of(double start, const std::vector<ReplayChunkData::Message>& messages) {
    return messages.empty() ? start : start + static_cast<double>(messages.back().time_us) * 1e-6;
}

std::optional<std::uint64_t> tick_of(const Bytes& data) {
    if (data.empty() || data[0] != kStateType) {
        return std::nullopt;
    }
    const auto message = decode_server(data);
    const State* state = message ? std::get_if<State>(&*message) : nullptr;
    if (!state) {
        return std::nullopt;
    }
    ByteReader in(state->payload); // a snapshot begins with its tick (write_shared)
    wire::Reader read(in);
    const std::uint64_t tick = read.varint();
    return read.ok() ? std::optional(tick) : std::nullopt;
}

// Messages were stamped as they arrived, some 20 ms early or late: shown at those times everything that
// moves stutters. Puts each tick onto a line fitted through its neighbours' times. The chunk's first and
// last times stay, so chunks still meet. A pause or a hitch of the recording ends a line.
void even_out(ReplayChunkData::Content& content) {
    constexpr std::size_t kReach = 20;  // ticks on either side
    constexpr double kBreak = 0.15;     // seconds a tick may be off before the line ends
    struct Point {
        double tick = 0, time = 0;
        std::size_t message = 0; // the first of this tick; 0: the full state, else index + 1
    };
    auto& messages = content.messages;
    const auto first = tick_of(content.full);
    if (!first || messages.size() < 3) {
        return;
    }
    std::vector<Point> points{{static_cast<double>(*first), 0, 0}};
    for (std::size_t i = 0; i < messages.size(); ++i) {
        const auto tick = tick_of(*messages[i].data);
        if (!tick) {
            return;
        }
        const auto t = static_cast<double>(*tick);
        if (t < points.back().tick) {
            return; // the server started over
        }
        if (t > points.back().tick) {
            points.push_back({t, static_cast<double>(messages[i].time_us) * 1e-6, i + 1});
        }
    }
    std::vector<double> even(points.size());
    for (std::size_t from = 0; from < points.size();) {
        std::size_t to = from + 1; // one past the run
        while (to < points.size()) {
            const Point &a = points[to - 1], &b = points[to];
            const double usual = to - from > 1
                                     ? (a.time - points[from].time) / (a.tick - points[from].tick)
                                     : 0.05;
            if (std::abs(b.time - a.time - usual * (b.tick - a.tick)) > kBreak) {
                break;
            }
            ++to;
        }
        const std::size_t n = to - from;
        for (std::size_t i = from; i < to; ++i) {
            const std::size_t lo = i - std::min(kReach, i - from), hi = std::min(to - 1, i + kReach);
            double mean_tick = 0, mean_time = 0, xx = 0, xy = 0;
            const auto count = static_cast<double>(hi - lo + 1);
            for (std::size_t k = lo; k <= hi; ++k) {
                mean_tick += points[k].tick / count;
                mean_time += points[k].time / count;
            }
            for (std::size_t k = lo; k <= hi; ++k) {
                const double x = points[k].tick - mean_tick;
                xx += x * x;
                xy += x * (points[k].time - mean_time);
            }
            even[i] = xx > 0 ? mean_time + xy / xx * (points[i].tick - mean_tick) : points[i].time;
        }
        // The run's ends keep their times; what the line is off there fades out over the reach.
        const double at_start = points[from].time - even[from], at_end = points[to - 1].time - even[to - 1];
        const double fade = std::min(static_cast<double>(kReach), static_cast<double>(n - 1));
        for (std::size_t i = from; i < to && fade > 0; ++i) {
            const auto a = std::max(0.0, 1 - static_cast<double>(i - from) / fade);
            const auto b = std::max(0.0, 1 - static_cast<double>(to - 1 - i) / fade);
            even[i] += at_start * a + at_end * b;
        }
        from = to;
    }
    std::uint32_t last = 0;
    std::size_t p = 0;
    for (std::size_t i = 0; i < messages.size(); ++i) {
        while (p + 1 < points.size() && points[p + 1].message <= i + 1) {
            ++p;
        }
        // Another state of the same tick (a pause began, an order answered) keeps its distance.
        const double extra =
            points[p].message == i + 1 ? 0.0 : static_cast<double>(messages[i].time_us) * 1e-6 - points[p].time;
        double time = std::max(even[p] + std::max(extra, 0.0), 0.0);
        if (p + 1 < points.size()) {
            time = std::min(time, std::max(even[p + 1], 0.0));
        }
        last = std::max(last, static_cast<std::uint32_t>(std::llround(time * 1e6)));
        messages[i].time_us = last;
    }
}

} // namespace

// --- Recording ------------------------------------------------------------------

// A chunk's full state, encoded once, on the worker or whoever needs it first.
struct ReplayRecorder::Head {
    std::once_flag once;
    std::function<Bytes()> build;
    Bytes bytes;

    const Bytes& get() {
        std::call_once(once, [this] {
            if (build) {
                bytes = build();
                build = nullptr;
            }
        });
        return bytes;
    }
};

struct ReplayRecorder::Worker {
    std::mutex mutex;
    // Held while a job lets go of a client's snapshot, and taken by the client's thread before
    // the client may reuse one.
    std::shared_ptr<std::mutex> release = std::make_shared<std::mutex>();
    std::condition_variable wake;
    std::deque<std::function<void()>> jobs;
    bool quit = false;
    std::thread thread;

    ~Worker() {
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        wake.notify_all();
        if (thread.joinable()) {
            thread.join();
        }
    }
    void post(std::function<void()> job) {
        {
            std::lock_guard lock(mutex);
            jobs.push_back(std::move(job));
        }
        if (!thread.joinable()) {
            thread = std::thread([this] { run(); });
        }
        wake.notify_one();
    }
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return quit || !jobs.empty(); });
                if (quit) {
                    return;
                }
                job = std::move(jobs.front());
                jobs.pop_front();
            }
            job();
        }
    }
};

class ReplayRecorder::Tap final : public Connection {
  public:
    Tap(ReplayRecorder& recorder, std::unique_ptr<Connection> inner)
        : recorder_(recorder), inner_(std::move(inner)) {}
    bool send(Bytes message) override { return inner_->send(std::move(message)); }
    std::optional<Delivery> receive() override {
        auto delivery = inner_->receive();
        if (delivery) {
            recorder_.on_message(*delivery);
        }
        return delivery;
    }
    std::size_t unread() const override { return inner_->unread(); }
    bool backlogged() const override { return inner_->backlogged(); }
    std::string peer_id() const override { return inner_->peer_id(); }
    bool open() const override { return inner_->open(); }
    void loading() override { inner_->loading(); }
    void close() override { inner_->close(); }

  private:
    ReplayRecorder& recorder_;
    std::unique_ptr<Connection> inner_;
};

ReplayRecorder::ReplayRecorder() : ReplayRecorder(ReplayLimits{}) {}
ReplayRecorder::ReplayRecorder(ReplayLimits limits) : limits_(limits), worker_(std::make_unique<Worker>()) {}
ReplayRecorder::~ReplayRecorder() = default;

std::unique_ptr<Connection> ReplayRecorder::wrap(std::unique_ptr<Connection> connection) {
    return std::make_unique<Tap>(*this, std::move(connection));
}

void ReplayRecorder::start(Mode mode) {
    open_.reset();
    sealed_.clear();
    bookmarks_.clear();
    full_ = false;
    mode_ = mode;
}

void ReplayRecorder::stop() {
    seal();
    mode_ = Mode::Off;
}

void ReplayRecorder::on_message(const Delivery& delivery) {
    { std::lock_guard sync(*worker_->release); }
    const Bytes& data = delivery.data;
    if (data.empty()) {
        return;
    }
    if (data[0] == kWelcomeType) {
        seal();
        welcome_dirty_ = true;
        awaiting_full_ = true;
        return;
    }
    if (data[0] != kStateType || data.size() < 2) {
        return; // answers to the player's input are not needed to watch
    }
    if (arrived_) {
        const double gap = std::chrono::duration<double>(delivery.arrived - last_arrived_).count();
        timeline_ += std::clamp(gap, 0.0, kMaxGap);
    }
    arrived_ = true;
    last_arrived_ = delivery.arrived;

    const bool from_nothing = data[1] != 0; // State::full is the first field
    if (from_nothing) {
        awaiting_full_ = false;
    }
    if (mode_ == Mode::Off) {
        return;
    }
    if (from_nothing) {
        seal();
        Open open;
        open.start = timeline_;
        open.restart = true;
        open.head = std::make_shared<Head>();
        open.head->bytes = data;
        open.bytes = data.size();
        open_ = std::move(open);
    } else if (open_) {
        const double offset = std::max(0.0, timeline_ - open_->start);
        open_->messages.push_back({static_cast<std::uint32_t>(std::llround(offset * 1e6)),
                                   std::make_shared<const Bytes>(data)});
        open_->bytes += data.size();
    }
}

void ReplayRecorder::frame(const GameClient& client) {
    { std::lock_guard sync(*worker_->release); }
    // While the picture is held, and on the frame it is let go, the client does not show the state
    // the next delta applies to: the open chunk goes on until it does.
    const bool stale = client.held() || was_held_;
    was_held_ = client.held();
    if (mode_ == Mode::Off || awaiting_full_ || !client.joined()) {
        return;
    }
    const GameClient::View view = client.view();
    if (!view.newest) {
        return;
    }
    if (welcome_dirty_) {
        Welcome welcome = client.welcome();
        welcome.host = false; // a viewer has no debug tools
        if (!map_.empty() && map_ != welcome.map) {
            sealed_.clear(); // another map cannot be played in the same replay
            bookmarks_.clear();
        }
        map_ = welcome.map;
        welcome_ = std::make_shared<const Bytes>(encode(ServerMessage{std::move(welcome)}));
        welcome_dirty_ = false;
    }
    if (!stale) {
        tick_ = view.newest->tick;
    }
    if (open_ && !open_->welcome) {
        open_->welcome = welcome_;
        open_->first_tick = tick_;
    }
    if (!stale && open_ && timeline_ - open_->start >= limits_.chunk_seconds) {
        seal();
    }
    if (!stale && !open_) {
        State state;
        state.full = true;
        state.paused = client.paused();
        state.time_scale = client.time_scale();
        state.stats = client.stats();
        state.cameras = client.cameras(*view.newest);

        Open open;
        open.start = timeline_;
        open.first_tick = tick_;
        open.welcome = welcome_;
        open.head = std::make_shared<Head>();
        open.head->build = [snapshot = view.newest, objects = client.object_list(),
                            navigator = client.navigator(), message = std::move(state),
                            release = worker_->release]() mutable {
            SharedState shared;
            shared.snapshot = *snapshot;
            shared.objects = std::move(objects);
            write_shared(nullptr, shared, message.payload);
            write_player(nullptr, nullptr, shared.snapshot, navigator, message.payload);
            {
                std::lock_guard lock(*release);
                shared.snapshot = {};
                snapshot.reset();
            }
            return encode(ServerMessage{std::move(message)});
        };
        open.bytes = view.newest->objects.size() * sizeof(sim::ObjectState);
        worker_->post([head = open.head] { head->get(); });
        open_ = std::move(open);
    }
    trim();
}

std::shared_ptr<ReplayChunkData> ReplayRecorder::make_data(const Open& open) const {
    return std::make_shared<ReplayChunkData>(
        [head = open.head, messages = open.messages] {
            return ReplayChunkData::Content{head->get(), messages};
        },
        open.bytes);
}

void ReplayRecorder::seal() {
    if (!open_) {
        return;
    }
    Open open = std::move(*open_);
    open_.reset();
    if (!open.welcome) {
        open.welcome = welcome_;
    }
    if (!open.welcome) {
        return;
    }
    Sealed sealed;
    sealed.start = open.start;
    sealed.end = end_of(open.start, open.messages);
    sealed.first_tick = open.first_tick;
    sealed.welcome = std::move(open.welcome);
    sealed.restart = open.restart;
    sealed.data = make_data(open);
    worker_->post([data = sealed.data] { data->packed(); });
    sealed_.push_back(std::move(sealed));
}

void ReplayRecorder::trim() {
    if (mode_ == Mode::Manual) {
        if (bytes() > limits_.max_bytes) {
            full_ = true;
            stop();
        }
        return;
    }
    const double oldest_wanted = timeline_ - limits_.keep_seconds;
    while (!sealed_.empty()) {
        const bool has_next = sealed_.size() > 1 || open_.has_value();
        const double next = sealed_.size() > 1 ? sealed_[1].start : open_ ? open_->start : 0.0;
        if (!((has_next && next <= oldest_wanted) || bytes() > limits_.max_bytes)) {
            break;
        }
        sealed_.pop_front();
    }
    const double first = !sealed_.empty() ? sealed_.front().start : open_ ? open_->start : 0.0;
    while (!bookmarks_.empty() && bookmarks_.front().time < first) {
        bookmarks_.pop_front();
    }
}

void ReplayRecorder::bookmark(std::string text) {
    if (mode_ != Mode::Off && open_) {
        bookmarks_.push_back({timeline_, tick_, std::move(text)});
    }
}

double ReplayRecorder::length() const {
    if (!sealed_.empty()) {
        return (open_ ? timeline_ : sealed_.back().end) - sealed_.front().start;
    }
    return open_ ? timeline_ - open_->start : 0.0;
}

std::size_t ReplayRecorder::bytes() const {
    std::size_t total = open_ ? open_->bytes : 0;
    for (const Sealed& s : sealed_) {
        total += s.data->size();
    }
    return total;
}

Result<Replay> ReplayRecorder::take(ReplayMeta meta) const {
    Replay out;
    std::vector<const Bytes*> welcomes;
    const auto add = [&](double start, double end, std::uint64_t tick, const std::shared_ptr<const Bytes>& welcome,
                         bool restart, std::shared_ptr<ReplayChunkData> data) {
        if (welcomes.empty() || welcomes.back() != welcome.get()) {
            welcomes.push_back(welcome.get());
            out.welcomes.push_back(*welcome);
        }
        out.chunks.push_back({start, end, tick, static_cast<std::uint32_t>(welcomes.size() - 1), restart,
                              std::move(data)});
    };
    for (const Sealed& s : sealed_) {
        add(s.start, s.end, s.first_tick, s.welcome, s.restart, s.data);
    }
    if (open_ && open_->welcome) {
        add(open_->start, end_of(open_->start, open_->messages), open_->first_tick, open_->welcome, open_->restart, make_data(*open_));
    }
    if (out.chunks.empty()) {
        return make_error("nothing recorded");
    }
    const auto welcome = decode_server(out.welcomes.back());
    const auto* last = welcome ? std::get_if<Welcome>(&*welcome) : nullptr;
    if (!last) {
        return make_error("recording without a welcome");
    }
    const double first = out.chunks.front().start;
    for (ReplayChunk& c : out.chunks) {
        c.start -= first;
        c.end -= first;
    }
    ReplayInfo& info = out.info;
    info.protocol = kProtocolVersion;
    info.map = last->map;
    info.tick_rate = last->tick_rate;
    info.mods = std::move(meta.mods);
    info.player = std::move(meta.player);
    info.date = std::move(meta.date);
    info.picture = std::move(meta.picture);
    info.length = out.chunks.back().end;
    for (const ReplayBookmark& b : bookmarks_) {
        if (b.time >= first) {
            info.bookmarks.push_back({std::min(b.time - first, info.length), b.tick, b.text});
        }
    }
    return out;
}

// --- Playing back ---------------------------------------------------------------

ReplayConnection::ReplayConnection(std::shared_ptr<const Replay> replay) : replay_(std::move(replay)) {}

std::chrono::steady_clock::time_point ReplayConnection::at(double seconds) {
    // Away from the epoch, which a client could take for "never".
    return std::chrono::steady_clock::time_point(std::chrono::hours(1)) +
           std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

std::size_t ReplayConnection::chunk_at(double time) const {
    const auto& chunks = replay_->chunks;
    const auto after = std::upper_bound(chunks.begin(), chunks.end(), time + kEpsilon,
                                        [](double t, const ReplayChunk& c) { return t < c.start; });
    return after == chunks.begin() ? 0 : static_cast<std::size_t>(after - chunks.begin()) - 1;
}

bool ReplayConnection::load(std::size_t chunk) {
    if (loaded_ && chunk == chunk_) { // scrubbing within a chunk: no need to unpack it again
        next_ = 0;
        return true;
    }
    const ReplayChunk& c = replay_->chunks[chunk];
    auto content = c.data ? c.data->content() : Result<ReplayChunkData::Content>(make_error("replay chunk missing"));
    if (!content || c.welcome >= replay_->welcomes.size()) {
        error_ = content ? "replay chunk without a welcome" : content.error().message;
        pending_.clear();
        open_ = false;
        return false;
    }
    content_ = std::move(content).value();
    even_out(content_);
    chunk_ = chunk;
    next_ = 0;
    loaded_ = true;
    return true;
}

void ReplayConnection::queue_full() {
    const ReplayChunk& c = replay_->chunks[chunk_];
    if (welcome_sent_ != c.welcome) {
        welcome_sent_ = c.welcome;
        pending_.push_back({replay_->welcomes[c.welcome], at(c.start)});
    }
    pending_.push_back({content_.full, at(c.start)});
    state_time_ = c.start;
}

bool ReplayConnection::send(Bytes message) {
    if (!open_) {
        return false;
    }
    static const auto hello_type = static_cast<std::uint8_t>(ClientMessage{Hello{}}.index());
    if (!hello_ && !message.empty() && message[0] == hello_type) {
        if (replay_->chunks.empty()) {
            error_ = "empty replay";
            open_ = false;
            return false;
        }
        hello_ = true;
        if (load(chunk_at(time_))) {
            queue_full();
        }
    }
    return true;
}

std::optional<Delivery> ReplayConnection::receive() {
    while (open_ && hello_) {
        if (!pending_.empty()) {
            Delivery out = std::move(pending_.front());
            pending_.pop_front();
            return out;
        }
        const auto& chunks = replay_->chunks;
        if (next_ < content_.messages.size()) {
            const ReplayChunkData::Message& m = content_.messages[next_];
            const double time = chunks[chunk_].start + static_cast<double>(m.time_us) * 1e-6;
            if (time > time_ + kEpsilon && (!look_ahead_ || state_time_ > time_ + kEpsilon)) {
                break;
            }
            ++next_;
            state_time_ = time;
            return Delivery{*m.data, at(time)};
        }
        if (chunk_ + 1 >= chunks.size()) {
            break;
        }
        // Looking ahead runs on into the next chunk, but a new join would drop the state shown.
        const ReplayChunk& after = chunks[chunk_ + 1];
        if (after.start > time_ + kEpsilon &&
            (!look_ahead_ || after.restart || state_time_ > time_ + kEpsilon)) {
            break;
        }
        if (!load(chunk_ + 1)) {
            break;
        }
        // Running on needs no full state, unless the recording itself started over here.
        if (chunks[chunk_].restart) {
            queue_full();
        }
    }
    return std::nullopt;
}

void ReplayConnection::seek(double time) {
    time_ = std::isfinite(time) ? std::clamp(time, 0.0, std::max(0.0, length())) : 0.0;
    if (!hello_ || !open_) {
        return;
    }
    ++seeks_;
    if (!pending_.empty()) {
        welcome_sent_.reset(); // it may not have been received
        pending_.clear();
    }
    if (load(chunk_at(time_))) {
        queue_full();
    }
}

void ReplayConnection::set_time(double time) {
    if (!std::isfinite(time)) {
        return;
    }
    const double clamped = std::clamp(time, 0.0, std::max(0.0, length()));
    if (clamped < time_ || (hello_ && open_ && chunk_at(clamped) > chunk_ + 1)) {
        seek(clamped);
    } else {
        time_ = clamped;
    }
}

} // namespace oe::net
