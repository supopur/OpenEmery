#pragma once
// The supervisor window (UI/Game/Supervisor/supervisor.xml, 222 x 161): at the right edge above the
// info bar, the dispatcher's video clip of a free-play event, a mission comment or an award, with its
// sound, played into the dialog's `supervisor` picture (`base:Textures/Buffer/supervisor.dds`, a
// buffer the original renders the video into). Its button collapses it to a tab at the right edge.
// docs/legacy/ui.md "Supervisor window", docs/presentation.md "In-game interface".
//
// This is the window's logic and layout without decoding: which clip plays and which wait
// (SupervisorQueue), where the window is and what it shows. The caller decodes the clip and hands
// over the picture to show (show_picture) as an image path its UiResources know: a video's texture
// under a name of its own, or a still picture (an OpenEmery extension: OEUI::ShowSupervisor).

#include "oe/model/ui.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/panel.hpp"

#include <cstddef>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace oe::ui {

// What the game asked the window to show.
struct SupervisorClip {
    // A key ("ID_SUPERV_EVENT09": Lang/<lang>/Supervisor/<key>.mpg) or a file ("mod:Lang/de/Melder/EVENT_FEU1",
    // with or without its extension; a picture's extension shows a still picture).
    std::string name;
    // How long a still picture stays, in seconds; negative: SupervisorSettings::picture_seconds. A video
    // plays to its end.
    float seconds = -1;
    bool operator==(const SupervisorClip&) const = default;
};

struct SupervisorSettings {
    // A clip asked for while another plays waits for it (**unknown** in the original, which may cut the
    // playing one off; false does that).
    bool queue = true;
    // More waiting clips than this: the oldest waiting one is dropped (a burst of events does not keep
    // the window busy for minutes).
    std::size_t max_waiting = 4;
    // A collapsed window opens when a clip starts (**unknown** in the original).
    bool open_on_clip = true;
    float picture_seconds = 6; // ours: the original shows no pictures
};

// Which clip plays and which wait. No pictures, no time: the caller says when the playing clip ended.
class SupervisorQueue {
  public:
    explicit SupervisorQueue(SupervisorSettings settings = {}) : settings_(settings) {}

    // A clip asked for. Empty names are ignored.
    void push(SupervisorClip clip);
    // Once per frame. `current_done`: the playing clip ended or could not be played. Returns the clip to
    // start now (the caller stops the one that played), or nothing.
    std::optional<SupervisorClip> next(bool current_done);

    // The clip playing, or null.
    const SupervisorClip* current() const { return current_ ? &*current_ : nullptr; }
    std::size_t waiting() const { return waiting_.size(); }
    // Drops everything (a map ends).
    void clear();
    const SupervisorSettings& settings() const { return settings_; }

  private:
    SupervisorSettings settings_;
    std::deque<SupervisorClip> waiting_;
    std::optional<SupervisorClip> current_;
    bool cut_ = false; // without queueing: a new clip replaces the playing one at the next call
};

// A clip's file is a still picture (an OpenEmery extension): .png, .jpg, .jpeg, .dds, .tga or .bmp.
bool is_supervisor_picture(std::string_view path);

// The file a clip plays, or "" if there is none. `exists` answers for a virtual path ("mod:..." is the
// whole stack, "base:..." the base game alone). docs/presentation.md "In-game interface":
// - A name with a folder or a device ("mod:Lang/de/Melder/EVENT_FEU1", "lang:Supervisor/x") is a file:
//   as it is when it has a video or picture extension, else with .mpg, then a picture's extension.
//   `lang:` is Lang/<language>/; a name without a device is looked up through `mod:`.
// - A key ("ID_SUPERV_EVENT09") is looked for in Lang/<language>/Supervisor/, Supervisor/ (BFERF keeps
//   its own event clips there, **likely** a folder the original reads too), then Lang/us/ and Lang/de/,
//   each as .mpg, then as a picture. A file only a mod has wins over the base game's in any of these
//   folders, so a mod's clip in its own language replaces the base game's.
using SupervisorFileExists = std::function<bool(const std::string& path)>;
std::string find_supervisor_file(std::string_view name, std::string_view language,
                                 const SupervisorFileExists& exists);

class SupervisorWindow {
  public:
    SupervisorWindow() = default;
    // `resources` must outlive the window; it resolves the picture path given to show_picture() too.
    SupervisorWindow(model::UiDialog dialog, UiResources& resources, SupervisorSettings settings = {});

    bool empty() const { return panel_.empty(); }
    SupervisorQueue& queue() { return queue_; }
    const SupervisorQueue& queue() const { return queue_; }
    // SupervisorQueue::next(), and opens a collapsed window for the clip that starts
    // (SupervisorSettings::open_on_clip).
    std::optional<SupervisorClip> next(bool current_done);

    // After Hud::update, use the current HUD's right edge and info bar, including its tab.
    void update(const HudInput& input, const Hud& hud);
    // Places the window at `scale` (the HUD's: pixels per layout pixel) with its right edge at `right`
    // and its bottom at `bottom` (the info bar's top), and handles the pointer: a click on its button
    // collapses or opens it.
    void update(const HudInput& input, float scale, float right, float bottom);
    void draw(render::UiDrawList& list, double time) const;
    // The pointer is over the window (or holds its button): the world must ignore the mouse.
    bool captures_mouse() const { return captures_; }

    bool collapsed() const { return collapsed_; }
    void set_collapsed(bool c) { collapsed_ = c; }

    // The screen shows `image` (a path of the resources), of which the top left `width` x `height`
    // texels are the picture, stretched over the screen. Clearing it hides the whole window and
    // releases the mouse, including when a mod uses the background as a pager.
    void show_picture(const std::string& image, int width, int height);

    // Screen rectangles: the window's picture and its screen (the clip's place); empty when not shown.
    render::UiRect frame_rect() const;
    render::UiRect screen_rect() const;
    // The collapse button (tests, input scripts).
    render::UiRect button_rect() const;

  private:
    void update_at(const HudInput& input, UiPlacement open);
    render::UiRect to_screen(const render::UiRect& r) const;
    render::UiRect clip_rect() const;

    Panel panel_;
    UiPlacement at_;
    SupervisorQueue queue_;
    render::UiRect frame_; // layout pixels: the background picture's visible part
    int screen_ = -1;      // the `supervisor` picture element
    int button_ = -1;      // btnOpenClose
    bool collapsed_ = false;
    bool captures_ = false;
    bool held_ = false; // the button was pressed and the left button is still down
    std::string picture_;
};

} // namespace oe::ui
