#pragma once
// What Studio's parts share: the film, what is picked, and what the interface asks for. StudioView
// (studio_view.hpp) owns it; the panels, the timeline and the handles in the world read and change it.

#include "oe/net/replay.hpp"
#include "oe/render/camera.hpp"
#include "oe/studio/evaluate.hpp"
#include "oe/studio/history.hpp"
#include "oe/studio/project.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace oe::viewer {

// What is picked. Ids of studio::Project; 0 or empty: nothing. Things may vanish (undo): check them.
struct StudioPick {
    enum class Kind : std::uint8_t { None, Clip, Camera, Key, Cut, Light, Title, Sound, Bolt };
    Kind kind = Kind::None;
    std::uint32_t clip = 0;
    std::uint32_t camera = 0; // of the clip; also of a camera's key
    std::uint32_t item = 0;   // light, title or sound; a bolt's seed
    std::string track;        // of a key: value id
    double time = 0;          // of a key (empty track: all of the camera's, or the clip's, there) or cut, clip seconds (a sound's: from its start)
    bool operator==(const StudioPick&) const = default;
};

struct StudioExportSettings {
    enum class Format : std::uint8_t { Mp4, Pictures };
    Format format = Format::Mp4;
    std::uint32_t width = 1920, height = 1080, fps = 30; // even sizes
    // Draft: half the size. Best: every picture is the mean of many, over the shutter's time and the lens.
    enum class Quality : std::uint8_t { Draft, Normal, Best };
    Quality quality = Quality::Normal;
    bool sound = true;
};

// Asked for by the interface, answered and reset by StudioView at the next frame.
struct StudioAsk {
    bool save = false, undo = false, redo = false, leave = false;
    bool pick_unit = false; // the next click in the picture picks a unit for the picked camera
    std::optional<StudioExportSettings> start_export;
    bool cancel_export = false;
    std::optional<std::string> add_replay; // a file: a clip of all of it, at the end
    std::optional<std::string> add_sound;  // a file, at the playhead
};

struct StudioExportStatus {
    bool running = false;
    float done = 0;           // 0..1
    double seconds_left = -1; // unknown while negative
    std::string message;      // why the last one failed
    std::string saved;        // the finished video or folder of pictures, until the player closes the window
};

enum class StudioTool : std::uint8_t { Select, Razor };
enum class StudioPanel : std::uint8_t { Monitor, Effects, Project, Timeline };

struct StudioState {
    studio::Project project;
    studio::History history;
    std::string file; // of the project, UTF-8; empty: never saved
    bool dirty = false;

    double time = 0; // the playhead, film seconds
    bool playing = false;
    float play_rate = 1; // of the preview: 0.25, 0.5, 1, 2
    StudioPick pick;
    StudioTool tool = StudioTool::Select;
    StudioPanel panel = StudioPanel::Monitor; // clicked last: gets the letter keys
    std::set<std::string> armed; // stopwatches that are on with one key so far (studio_keys.hpp)

    // While the player moves the camera the picture shows `free_camera`, not the film's; when it comes to
    // rest it is written into the film (write_view).
    bool flying = false;
    render::Camera free_camera;
    render::Lens free_lens;

    bool interface_hidden = false;
    bool show_paths = true;
    bool snap = true; // of the timeline, to frames, keys and edges
    std::string message; // shown for a few seconds
    double message_until = 0;

    StudioAsk ask;
    StudioExportStatus exporting;

    // Of this frame, for the interface: what the film shows at `time`.
    studio::FilmFrame shown;
    // During a crossfade whose outgoing pictures are ready the incoming clip is on screen from the start,
    // under the outgoing picture of the moment.
    bool blended = false;
    std::uint32_t fade_texture = 0; // drawn over the picture, this opaque
    float fade_opacity = 0;

    // The files the pickers offer: replays of this map (file, name).
    struct File {
        std::string path, name;
    };
    std::vector<File> replays;
    // A unit's name for lists; empty: unknown.
    std::function<std::string(std::uint32_t)> unit_name;

    // Every change of the film goes through here: undoable, marks it unsaved. Edits with the same
    // `merge` key one after another are one step until history.seal() (call it when a drag ends).
    bool edit(std::string_view label, std::string_view merge,
              const std::function<void(studio::Project&)>& change) {
        const bool changed = history.edit(project, label, merge, change);
        dirty = dirty || changed;
        return changed;
    }
};

} // namespace oe::viewer
