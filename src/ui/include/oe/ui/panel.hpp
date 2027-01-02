#pragma once
// One dialog of the interface on screen: the element tree of a model::UiDialog
// laid out in its own pixels, with state the game changes (shown, enabled,
// checked, texts and pictures set at run time), drawn into a render::UiDrawList
// and asked what is under the mouse.
//
// Rules taken from the original's files (docs/formats/ui-xml.md):
// - Children are listed front to back: the first child is drawn last (on top)
//   and found first under the mouse.
// - A picture is drawn texel for pixel from the element's top left, cut at the
//   element's edges, and repeats over larger elements; with `imagewidth` and
//   `imageheight` that part of the picture is stretched over the element instead.
// - An element without a size takes its picture's size, or else its parent's.

#include "oe/model/ui.hpp"
#include "oe/render/ui.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::ui {

// A picture ready to draw, with its alpha for hit tests.
struct UiImage {
    std::uint32_t texture = 0; // renderer handle; 0 draws plain white
    int width = 0, height = 0;
    std::vector<std::uint8_t> alpha; // width * height, row by row; empty: fully opaque
    // The smallest rectangle (texels) holding every visible texel.
    int opaque_x0 = 0, opaque_y0 = 0, opaque_x1 = 0, opaque_y1 = 0;
    // Opaque, 256 x 256 and black outside the top left 210 x 150: a map picture whose margins were saved without
    // alpha, as the original editor's manual tells to.
    bool black_margins = false;
    // A solid rectangle within a translucent grid, if a legacy radar picture has one.
    render::UiRect map_inset{};

    bool opaque_at(int x, int y) const;
    // Fills alpha and the opaque rectangle from RGBA8 pixels.
    void set_alpha_from_rgba(const std::uint8_t* rgba, int w, int h);
};

// Pictures, fonts and texts by name. Implementations cache: the same path gives
// the same pointer for as long as the resources live.
class UiResources {
  public:
    virtual ~UiResources() = default;
    virtual const UiImage* image(const std::string& path) = 0;      // nullptr: missing
    virtual const render::UiFont* font(const std::string& path) = 0; // nullptr: missing
    virtual const model::StringTable& strings() = 0;
};

// Where a panel is on screen: screen = origin + layout pixel * scale.
struct UiPlacement {
    float x = 0, y = 0, scale = 1;
    float sx(float layout_x) const { return x + layout_x * scale; }
    float sy(float layout_y) const { return y + layout_y * scale; }
};

// One row of a list (em3vehiclelist): what its item template shows.
struct UiListItem {
    // Texts by element id of the template ("textPrice", "textCount", ...).
    std::vector<std::pair<std::string, std::string>> texts;
    // Pictures by element id, for the template's button: normal, highlighted, pressed, disabled.
    std::string button_id;
    std::array<std::string, 4> button_images;
    std::vector<std::string> hidden; // template elements not shown for this row
    bool enabled = true;
    bool blink = false; // the row's button blinks (a script highlights the unit)
};

class Panel {
  public:
    struct Node {
        const model::UiElement* element = nullptr;
        int parent = -1;
        std::vector<int> children; // front to back
        render::UiRect rect;       // layout pixels, relative to the panel

        // Run-time state.
        bool visible = true;
        bool enabled = true;
        bool checked = false;   // toggle buttons
        bool force_pressed = false; // drawn pressed (a layer that is switched on)
        bool blink = false;     // blinking texts and buttons
        std::optional<std::string> text;
        std::optional<std::string> image;
        std::uint32_t preview_texture = 0; // a live picture instead of the file, with the same button
        std::optional<model::UiColor> image_color, text_color;
        float image_rotation = 0; // clockwise radians about the image centre
        int image_x = 0, image_y = 0; // source offset in texels for a stretched picture
        std::optional<int> image_width, image_height; // part of the picture stretched over the element

        // Lists.
        std::vector<UiListItem> items;
        int first_item = 0;
    };

    // What is under a point: a node and, inside a list, the row.
    struct Hit {
        int node = -1;
        int item = -1;          // row of a list, -1 outside lists
        int item_node = -1;     // the template element hit inside the row
        explicit operator bool() const { return node >= 0; }
        bool operator==(const Hit&) const = default;
    };

    Panel() = default;
    Panel(model::UiDialog dialog, UiResources& resources);

    bool empty() const { return nodes_.empty(); }
    const model::UiDialog& dialog() const { return *dialog_; }

    // Node index by a path of ids from the root ("boxNavigator/btnSpeed0"), or by
    // a single id anywhere in the tree (the first in document order); -1 if none.
    int find(std::string_view path) const;
    Node& node(int i) { return nodes_[static_cast<std::size_t>(i)]; }
    const Node& node(int i) const { return nodes_[static_cast<std::size_t>(i)]; }
    std::size_t size() const { return nodes_.size(); }
    // Id of a node ("" for -1).
    const std::string& id(int i) const;

    // Convenience setters that ignore -1.
    void set_visible(int i, bool v);
    // Keep a full last page, even after the list shrinks. A zero delta only reclamps.
    void scroll_list(int list, int delta, bool pages = false);
    void set_text(int i, std::string text);
    // How element i draws its text at `scale` pixels per layout unit; false without a font.
    bool text_style(int i, float scale, render::UiTextStyle& out) const;

    // A node's rectangle relative to the panel, accounting for hidden parents not.
    render::UiRect rect(int i) const { return node(i).rect; }
    // Moves a node (and everything below it) to a new rectangle.
    void set_rect(int i, const render::UiRect& r);

    // The rectangle (layout pixels) that holds the visible texels of a bitmap
    // node's picture, or its whole rectangle.
    render::UiRect opaque_rect(int i) const;

    // Pointer state: which node is under the mouse and which is held down.
    void set_hover(Hit h) { hover_ = h; }
    void set_held(Hit h) { held_ = h; }
    Hit hover() const { return hover_; }

    void draw(render::UiDrawList& list, const UiPlacement& at, const render::UiRect& clip, double time) const;
    // What is under a screen point (topmost first): buttons and texts by their
    // rectangle, pictures where they are not transparent. Boxes are not hit.
    Hit pick(float x, float y, const UiPlacement& at) const;

  private:
    void move_children(int i, float dx, float dy);
    struct Look {
        const std::string* image = nullptr;
        model::UiColor image_color{};
        std::optional<int> image_width, image_height;
        const std::string* text = nullptr;
        const std::string* font = nullptr;
        model::UiColor text_color{};
        std::optional<model::UiColor> blink_color;
        float text_scale = 1;
        model::UiHAlign halign = model::UiHAlign::Left;
        model::UiVAlign valign = model::UiVAlign::Top;
        int margin_left = 0, margin_top = 0, margin_right = 0, margin_bottom = 0;
        float char_spacing = 0, line_spacing = 0;
        bool single_line = true;
    };

    int add(const model::UiElement& e, int parent, const render::UiRect& parent_rect);
    Look look(const Node& n, model::UiState state, const std::string* image_override) const;
    model::UiState state_of(int i, bool hovered, bool held) const;
    void draw_node(render::UiDrawList& list, int i, const UiPlacement& at, const render::UiRect& clip,
                   double time, float dx, float dy, const UiListItem* item, bool item_hovered,
                   bool item_held) const;
    void draw_list(render::UiDrawList& list, int i, const UiPlacement& at, const render::UiRect& clip,
                   double time) const;
    void pick_node(int i, float lx, float ly, float dx, float dy, const UiListItem* item, Hit& out) const;
    int list_template(int list) const;
    float list_row_height(int list) const;
    float list_top(int list) const;
    int list_rows(int list) const;

    // On the heap: nodes point into it, and a moved panel must keep those pointers valid.
    std::unique_ptr<model::UiDialog> dialog_;
    UiResources* resources_ = nullptr;
    std::vector<Node> nodes_;
    Hit hover_, held_;
};

} // namespace oe::ui
