#pragma once
// Recording and playing back a game as the messages a client received (docs/studio-plan.md
// "Replays: a recorded connection"). Times are seconds on the replay's own timeline, from 0.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/net/transport.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::net {

class GameClient;

struct ReplayMod {
    std::string name;
    std::string fingerprint;
};
struct ReplayBookmark {
    double time = 0;
    std::uint64_t tick = 0;
    std::string text;
};
// What the caller knows and the recorder does not.
struct ReplayMeta {
    std::vector<ReplayMod> mods;
    std::string player;
    std::string date;
    Bytes picture; // PNG, may be empty
};
// The head of a replay: what a library list shows.
struct ReplayInfo {
    std::uint32_t protocol = 0;
    std::string map;
    std::vector<ReplayMod> mods;
    std::string player;
    std::string date;
    double length = 0;
    std::uint32_t tick_rate = 0;
    Bytes picture;
    std::vector<ReplayBookmark> bookmarks;
};

// One chunk's full state and messages, compressed on first use. Thread-safe.
class ReplayChunkData {
  public:
    struct Message {
        std::uint32_t time_us = 0; // after the chunk's start
        std::shared_ptr<const Bytes> data;
    };
    struct Content {
        Bytes full; // an encoded State message, from nothing
        std::vector<Message> messages;
    };
    struct Packed {
        Bytes bytes;
        std::uint32_t raw_size = 0;
    };
    explicit ReplayChunkData(Packed packed);
    // `build` runs once, on the first thread that asks. `estimate` is its size until then.
    ReplayChunkData(std::function<Content()> build, std::size_t estimate);

    const Packed& packed();
    Result<Content> content();
    // Bytes held, for the memory bound.
    std::size_t size() const { return size_.load(); }

  private:
    std::once_flag once_;
    std::function<Content()> build_;
    Packed packed_;
    std::atomic<std::size_t> size_;
};

struct ReplayChunk {
    double start = 0, end = 0;
    std::uint64_t first_tick = 0;
    std::uint32_t welcome = 0; // index into Replay::welcomes
    bool restart = false;      // its full state is also played when running into it (a join)
    std::shared_ptr<ReplayChunkData> data;
};
struct Replay {
    ReplayInfo info;
    std::vector<Bytes> welcomes; // encoded Welcome messages
    std::vector<ReplayChunk> chunks;
};

// --- Files (.oereplay); paths are UTF-8 -------------------------------------------

inline constexpr std::uint32_t kReplayFormat = 1;

// Writes to a temporary name and renames. Compresses what is not yet; run it off the frame thread.
Result<void> write_replay(const std::string& path, const Replay& replay);
// Fails for another protocol version.
Result<Replay> load_replay(const std::string& path);
Result<Replay> parse_replay(ByteView file);
// The head only; succeeds for any protocol version, so a list can say why one does not open.
Result<ReplayInfo> read_replay_info(const std::string& path);

// --- Recording ------------------------------------------------------------------

struct ReplayLimits {
    double keep_seconds = 600;
    double chunk_seconds = 20;
    std::size_t max_bytes = std::size_t{512} << 20;
};

// Used from the client's thread; a worker of its own encodes and compresses.
// Usage: wrap() the connection given to GameClient, then call frame() after every
// GameClient::update(). The recorder must outlive the wrapped connection.
class ReplayRecorder {
  public:
    // Ring keeps the last keep_seconds; Manual keeps everything until stop() or max_bytes.
    enum class Mode { Off, Ring, Manual };

    ReplayRecorder();
    explicit ReplayRecorder(ReplayLimits limits);
    ~ReplayRecorder();
    ReplayRecorder(const ReplayRecorder&) = delete;
    ReplayRecorder& operator=(const ReplayRecorder&) = delete;

    std::unique_ptr<Connection> wrap(std::unique_ptr<Connection> connection);

    void start(Mode mode); // drops what was held
    void stop();           // keeps what was recorded, for take()
    Mode mode() const { return mode_; }
    bool full() const { return full_; } // a manual recording reached max_bytes and stopped

    void frame(const GameClient& client);
    void bookmark(std::string text = {}); // at the newest state
    double length() const;
    std::size_t bytes() const;
    // What is held now, sharing its data; recording goes on. Cheap.
    Result<Replay> take(ReplayMeta meta) const;

  private:
    class Tap;
    struct Head;
    struct Worker;
    struct Open {
        double start = 0;
        std::uint64_t first_tick = 0;
        std::shared_ptr<const Bytes> welcome;
        bool restart = false;
        std::shared_ptr<Head> head;
        std::vector<ReplayChunkData::Message> messages;
        std::size_t bytes = 0;
    };
    struct Sealed {
        double start = 0, end = 0;
        std::uint64_t first_tick = 0;
        std::shared_ptr<const Bytes> welcome;
        bool restart = false;
        std::shared_ptr<ReplayChunkData> data;
    };

    void on_message(const Delivery& delivery);
    void seal();
    void trim();
    std::shared_ptr<ReplayChunkData> make_data(const Open& open) const;

    ReplayLimits limits_;
    Mode mode_ = Mode::Off;
    bool full_ = false;
    std::unique_ptr<Worker> worker_;
    std::deque<Sealed> sealed_;
    std::optional<Open> open_;
    std::deque<ReplayBookmark> bookmarks_;

    double timeline_ = 0; // of the newest state; long gaps are shortened
    std::chrono::steady_clock::time_point last_arrived_{};
    bool arrived_ = false;
    bool awaiting_full_ = false; // between a Welcome and its first state
    bool welcome_dirty_ = true;
    bool was_held_ = false;
    std::shared_ptr<const Bytes> welcome_;
    std::string map_;
    std::uint64_t tick_ = 0;
};

// --- Playing back ---------------------------------------------------------------

// A replay as if it were a server. Drive the client with its clock:
// connection->advance(dt); client.update(connection->now()). Used from one thread.
class ReplayConnection final : public Connection {
  public:
    explicit ReplayConnection(std::shared_ptr<const Replay> replay);

    bool send(Bytes message) override; // only Hello is answered
    std::optional<Delivery> receive() override;
    std::size_t unread() const override { return 0; }
    bool open() const override { return open_; }
    void close() override { open_ = false; }

    double time() const { return time_; }
    double length() const { return replay_->info.length; }
    std::chrono::steady_clock::time_point now() const { return at(time_); }
    double rate() const { return rate_; }
    void set_rate(double rate) { rate_ = rate > 0 ? rate : 0; } // 0 holds
    void advance(double seconds) { set_time(time_ + seconds * rate_); }
    // Moves to `time`; going back or far ahead is a seek.
    void set_time(double time);
    // Sends the full state of the chunk at `time` and what follows up to it.
    void seek(double time);
    // Delivers one state beyond time() as well, so that a client can show the moment between two
    // (GameClient::set_exact_clock sets it). Never across a new join in the recording.
    void set_look_ahead(bool on) { look_ahead_ = on; }
    // Grows with every seek: views restart their effects when it changes.
    std::uint64_t seeks() const { return seeks_; }
    const std::string& error() const { return error_; } // of a damaged replay

  private:
    static std::chrono::steady_clock::time_point at(double seconds);
    std::size_t chunk_at(double time) const;
    bool load(std::size_t chunk);
    void queue_full();

    std::shared_ptr<const Replay> replay_;
    double time_ = 0;
    double rate_ = 1;
    std::uint64_t seeks_ = 0;
    bool hello_ = false;
    bool open_ = true;
    std::string error_;
    std::size_t chunk_ = 0, next_ = 0;
    bool loaded_ = false; // content_ is that of chunk_
    bool look_ahead_ = false;
    double state_time_ = 0; // of the newest state queued or delivered
    std::optional<std::uint32_t> welcome_sent_;
    ReplayChunkData::Content content_;
    std::deque<Delivery> pending_;
};

} // namespace oe::net
