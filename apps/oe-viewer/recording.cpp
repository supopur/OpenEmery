#include "recording.hpp"

#include "oe/codec/image/image.hpp"
#include "studio_files.hpp"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <ctime>
#include <deque>
#include <future>
#include <utility>

namespace oe::viewer {
namespace {

using Clock = std::chrono::steady_clock;
using Mode = net::ReplayRecorder::Mode;

// How long a save waits for its picture.
constexpr std::chrono::seconds kPictureWait{1};

net::ReplayLimits limits_for(float minutes) {
    net::ReplayLimits limits;
    if (minutes > 0) {
        limits.keep_seconds = static_cast<double>(minutes) * 60.0;
    }
    return limits;
}

std::string date_now() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32] = {};
    std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &local);
    return text;
}

std::string clock_text(double seconds) {
    const auto whole = static_cast<long long>(seconds);
    const std::string rest = std::to_string(whole % 60);
    return std::to_string(whole / 60) + (rest.size() < 2 ? ":0" : ":") + rest;
}

std::string map_name(const std::string& map) {
    const auto slash = map.find_last_of("/\\:");
    std::string name = slash == std::string::npos ? map : map.substr(slash + 1);
    if (const auto dot = name.rfind('.'); dot != std::string::npos) {
        name.erase(dot);
    }
    return name;
}

// Runs on the worker. Returns the line for the player.
std::string write_file(net::Replay replay, model::Image picture) {
    const auto failed = [](const std::string& why) {
        std::fprintf(stderr, "recording: %s\n", why.c_str());
        return "Not saved: " + why;
    };
    if (!picture.rgba.empty()) {
        if (auto png = codec::image::write_png(picture)) {
            replay.info.picture = std::move(png).value();
        }
    }
    const auto folder = replays_folder();
    if (!folder) {
        return failed(folder.error().message);
    }
    const std::string name =
        free_name(*folder, map_name(replay.info.map) + " " + replay.info.date, "oereplay");
    if (const auto written = net::write_replay(*folder + name, replay); !written) {
        return failed(written.error().message);
    }
    return "Saved " + clock_text(replay.info.length);
}

} // namespace

struct Recording::Data {
    explicit Data(RecordingSettings given)
        : settings(std::move(given)), recorder(limits_for(settings.minutes)) {}

    RecordingSettings settings;
    net::ReplayRecorder recorder;
    bool manual = false;
    std::deque<net::Replay> waiting; // taken from the recorder, not yet written
    bool asked = false;              // a picture is wanted for the first of them
    Clock::time_point asked_at{};
    std::future<std::string> writing;
    std::deque<std::string> notices;

    // The recorder as it is when nobody records by hand.
    void rest() {
        manual = false;
        recorder.start(settings.minutes > 0 ? Mode::Ring : Mode::Off);
    }

    void queue() {
        net::ReplayMeta meta;
        meta.mods = settings.mods;
        meta.player = settings.player;
        meta.date = date_now();
        auto replay = recorder.take(std::move(meta));
        if (!replay) {
            notices.push_back("Not saved: " + replay.error().message);
            return;
        }
        waiting.push_back(std::move(replay).value());
    }

    void write(model::Image picture) {
        net::Replay replay = std::move(waiting.front());
        waiting.pop_front();
        asked = false;
        writing = std::async(std::launch::async, write_file, std::move(replay), std::move(picture));
    }

    // One save at a time: collect the finished one, then ask for the next one's picture.
    void pump() {
        if (writing.valid()) {
            if (writing.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                return;
            }
            notices.push_back(writing.get());
        }
        if (waiting.empty()) {
            return;
        }
        if (!asked) {
            asked = true;
            asked_at = Clock::now();
        } else if (Clock::now() - asked_at >= kPictureWait) {
            write({});
        }
    }
};

Recording::Recording(RecordingSettings settings) : data_(std::make_unique<Data>(std::move(settings))) {
    data_->rest();
}

Recording::~Recording() {
    if (data_->manual) {
        data_->recorder.stop();
        data_->queue();
    }
    if (data_->writing.valid()) {
        data_->writing.wait();
    }
    for (net::Replay& replay : data_->waiting) {
        write_file(std::move(replay), {});
    }
}

bool Recording::on() const {
    return data_->recorder.mode() != Mode::Off;
}

bool Recording::by_hand() const {
    return data_->manual;
}

std::unique_ptr<net::Connection> Recording::wrap(std::unique_ptr<net::Connection> connection) {
    return data_->recorder.wrap(std::move(connection));
}

void Recording::frame(const net::GameClient& client) {
    data_->recorder.frame(client);
    if (data_->manual && data_->recorder.full()) {
        data_->notices.push_back("Recording full");
        data_->queue();
        data_->rest();
    }
    data_->pump();
}

void Recording::keys(drivers::InputFrame& input, const model::ControlMap& bindings) {
    using drivers::Key;
    const auto take = [&](model::Control control) {
        bool pressed = false;
        for (std::size_t k = 0; k < bindings.keys.size(); ++k) {
            if (bindings.keys[k] == control && input.pressed[k]) {
                input.held[k] = input.pressed[k] = input.struck[k] = false;
                pressed = true;
            }
        }
        return pressed;
    };
    const bool toggling = take(model::Control::ToggleRecording);
    if (!take(model::Control::SaveRecording) && !toggling) {
        return;
    }
    const bool command = input.is_held(Key::Ctrl) || input.is_held(Key::LCtrl) ||
                         input.is_held(Key::RCtrl) || input.is_held(Key::Cmd);
    const bool shift =
        input.is_held(Key::Shift) || input.is_held(Key::LShift) || input.is_held(Key::RShift);

    Data& d = *data_;
    if (command && !toggling) {
        const bool recording = on() && d.recorder.bytes() > 0;
        if (recording) {
            d.recorder.bookmark();
        }
        d.notices.push_back(recording ? "Bookmark" : "Not recording");
    } else if (!shift && !toggling) {
        save();
    } else if (d.manual) {
        d.recorder.stop();
        d.queue();
        d.rest();
        d.pump();
    } else {
        d.manual = true;
        d.recorder.start(Mode::Manual);
    }
}

void Recording::save() {
    // A save under way stands for a second press.
    if (data_->writing.valid() || !data_->waiting.empty()) {
        return;
    }
    data_->queue();
    data_->pump();
}

bool Recording::wants_picture() const {
    return data_->asked && Clock::now() - data_->asked_at < kPictureWait;
}

void Recording::take_picture(const Result<model::Image>& picture) {
    if (data_->asked) {
        data_->write(picture ? *picture : model::Image{});
    }
}

std::optional<std::string> Recording::take_notice() {
    data_->pump();
    if (data_->notices.empty()) {
        return std::nullopt;
    }
    std::string line = std::move(data_->notices.back());
    data_->notices.clear();
    return line;
}

} // namespace oe::viewer
