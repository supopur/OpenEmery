#pragma once
// Recording a running game (docs/studio-plan.md "Replays"): owns the net::ReplayRecorder, its keys, and
// the saving on a worker. Off: costs nothing.

#include "oe/drivers/renderer.hpp"
#include "oe/model/controls.hpp"
#include "oe/model/image.hpp"
#include "oe/net/replay.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::viewer {

struct RecordingSettings {
    float minutes = 0; // kept in the background; 0: off
    std::vector<net::ReplayMod> mods;
    std::string player;
};

class Recording {
  public:
    explicit Recording(RecordingSettings settings);
    ~Recording(); // waits for a save under way
    Recording(const Recording&) = delete;
    Recording& operator=(const Recording&) = delete;

    bool on() const;
    bool by_hand() const; // started with its key, not the last minutes kept in the background
    // For the client's connection, also after a reconnect. Taps it also while off, so that a recording
    // by hand can start at any time; off, that costs a lock and a clock difference per message.
    std::unique_ptr<net::Connection> wrap(std::unique_ptr<net::Connection> connection);
    // Once a frame after GameClient::update().
    void frame(const net::GameClient& client);
    // The key of ToggleRecording (F8) starts or stops a recording by hand. That of SaveRecording (F5) saves
    // the last minutes, with Shift it does what F8 does, with Ctrl it sets a bookmark. Both are taken out
    // of `input`.
    void keys(drivers::InputFrame& input, const model::ControlMap& bindings);
    void save(); // what is held, in the background

    // A small picture of the game for the file is wanted: take the next frame at this size.
    bool wants_picture() const;
    static constexpr std::uint32_t kPictureWidth = 480, kPictureHeight = 270;
    void take_picture(const Result<model::Image>& picture);

    // A line for the player, once: "Saved 10:00", "Bookmark", why it failed. Only the newest counts.
    std::optional<std::string> take_notice();

  private:
    struct Data;
    std::unique_ptr<Data> data_;
};

} // namespace oe::viewer
