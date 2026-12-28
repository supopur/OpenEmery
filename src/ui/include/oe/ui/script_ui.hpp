#pragma once
// The interface elements scripts make (model::ScriptUiView, `namespace OEUI`): laid out in
// the original's 1024 x 768 layout pixels, drawn in the HUD's look into a render::UiDrawList
// and asked what the pointer does with them. Like ui::Hud it knows nothing of the game: it
// gets the elements and the pointer and answers with what the player did.
//
// Panels sit at their anchor; panels with no offset on the same anchor stack. A panel and a
// column lay their children out below each other, a row side by side, in the order the
// elements were made.

#include "oe/model/script_ui.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/panel.hpp"
#include "oe/ui/text_edit.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::ui {

// What the player did with an element (becomes cmd::UiInput).
struct ScriptUiEvent {
    std::uint32_t widget = 0;
    model::UiInputKind kind = model::UiInputKind::Click;
    std::int32_t value = 0;
    std::string text{}; // UiInputKind::Text: the line typed
    bool operator==(const ScriptUiEvent&) const = default;
};

class ScriptUi {
  public:
    explicit ScriptUi(UiResources& resources) : resources_(&resources) {}

    // Lays the elements out for a window (`scale` screen pixels per layout pixel), takes the
    // pointer and the wheel (steps, positive away from the player) and appends what the player
    // did to `out`.
    void update(const std::shared_ptr<const model::ScriptUiView>& view, const HudInput& input, float wheel,
                float width, float height, float scale, std::vector<ScriptUiEvent>& out);
    void draw(render::UiDrawList& list) const;

    // Reads a mod's dialog file (for WidgetKind::Dialog); set by whoever has the files.
    using DialogLoader = std::function<std::optional<model::UiDialog>(const std::string& path)>;
    void set_dialog_loader(DialogLoader loader) { dialog_loader_ = std::move(loader); }

    // Whether the pointer is over a panel (or holding a button pressed on one): the HUD and
    // the world must then ignore the mouse. A full-screen menu takes all of it.
    bool captures_mouse() const { return captures_; }
    // Where the screen position of a world label's point is (pixels), false if it is not on
    // screen; called every frame for every label.
    using Projector = std::function<bool(const model::Widget&, float& x, float& y)>;
    void set_projector(Projector projector) { projector_ = std::move(projector); }
    // The HUD's command bar and info panel (screen pixels, empty if not shown), whose strips
    // (OEUI::COMMAND_BAR, INFO_BAR) sit above them.
    void set_hud_rects(const render::UiRect& command_bar, const render::UiRect& info_bar);
    // A full-screen menu is open; Escape closes it: the click on its X to send.
    bool fullscreen_open() const { return fullscreen_ >= 0; }
    std::optional<ScriptUiEvent> close_fullscreen() const;
    bool empty() const { return nodes_.empty(); }
    // A text field has the keyboard: nothing else should read keys.
    bool text_focused() const { return focus_ != 0; }
    // The tooltip under the pointer (already translated), or empty.
    const std::string& tooltip() const { return tooltip_; }
    // Where an element (or a list row) is on screen; empty if it is not shown.
    render::UiRect rect(std::uint32_t widget) const;
    render::UiRect row_rect(std::uint32_t list, int row) const;

  private:
    struct Node {
        const model::Widget* widget = nullptr;
        int parent = -1;
        std::vector<int> children; // in creation order
        render::UiRect rect;       // layout pixels on screen
        float width = 0, height = 0;
        bool enabled = true; // and every element around it
        std::array<std::string, 4> icons; // normal, over, pressed, disabled
    };
    struct Hit {
        int node = -1;
        int row = -1;  // list row
        int arrow = 0; // list scroll arrow: -1 up, 1 down
        bool close = false; // the X of a full-screen menu
        bool operator==(const Hit&) const = default;
    };

    Hit pick_in(int panel, float x, float y) const;
    void place_labels();
    void layout(float width, float height);
    void measure(int i);
    void place(int i, float x, float y);
    Hit pick(float x, float y) const; // layout pixels
    int rows_shown(const model::Widget& w) const;
    int first_row(const Node& n) const;
    const std::string& text(const std::string& id_or_text) const;
    float line_height() const;
    float text_width_of(const std::string& s, bool title = false) const;
    render::UiTextStyle style(std::uint32_t color, bool title = false) const;
    void draw_node(render::UiDrawList& list, int i) const;
    void draw_box(render::UiDrawList& list, const render::UiRect& r, std::uint32_t color,
                  std::uint32_t border = 0) const;
    void draw_label(render::UiDrawList& list, const std::string& s, const render::UiRect& r, std::uint32_t color,
                    model::UiHAlign halign = model::UiHAlign::Left, bool title = false) const;
    void draw_picture(render::UiDrawList& list, const std::string& path, const render::UiRect& r) const;
    render::UiRect to_screen(const render::UiRect& r) const;

    // A mod's own dialog: its panel, and where this frame's window puts it.
    struct Dialog {
        std::string path;
        std::unique_ptr<Panel> panel; // null: the file could not be read
        float x = 0, y = 0;           // the dialog's own position, layout pixels of 1024 x 768
        std::vector<render::UiRect> home; // the root's children as the file places them
        std::unordered_map<std::string, int> ids;
        std::weak_ptr<const model::ScriptUiView> applied;
        std::vector<int> changed;
    };
    void update_field(const HudInput& input, std::vector<ScriptUiEvent>& out);
    void commit_field(std::vector<ScriptUiEvent>& out);
    void update_dialogs(const HudInput& input, std::vector<ScriptUiEvent>& out);
    void apply_dialog(Dialog& d, const model::Widget& w);
    void draw_dialogs(render::UiDrawList& list) const;

    DialogLoader dialog_loader_;
    std::unordered_map<std::uint32_t, Dialog> dialogs_;
    std::vector<std::uint32_t> dialog_order_; // shown, oldest first
    std::uint32_t dialog_held_ = 0;
    int dialog_held_node_ = -1;
    bool over_dialog_ = false;
    double dialog_time_ = 0;

    UiResources* resources_;
    std::shared_ptr<const model::ScriptUiView> view_;
    std::vector<Node> nodes_;
    std::vector<int> panels_;
    std::vector<int> all_labels_; // world labels, in creation order
    std::vector<int> labels_;     // the ones on screen this frame
    int fullscreen_ = -1;         // the topmost full-screen menu
    Projector projector_;
    render::UiRect command_bar_, info_bar_; // screen pixels
    bool rects_changed_ = false;
    std::unordered_map<std::uint32_t, int> scroll_;   // first row shown, by list id
    std::unordered_map<std::uint32_t, int> selected_; // the selection scrolled to last
    float layout_width_ = 0, layout_height_ = 0, scale_ = 1;
    Hit hover_, held_;
    std::uint32_t held_widget_ = 0; // the element held, as ids survive a new layout
    std::uint32_t focus_ = 0;       // the text field being typed into
    std::string focus_start_;       // its text when the typing began
    TextEdit edit_;
    bool captures_ = false;
    std::string tooltip_;
    float mouse_x_ = -1, mouse_y_ = -1;
};

} // namespace oe::ui
