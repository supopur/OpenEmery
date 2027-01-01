#pragma once
// OpenEmery's own interface toolkit (D-186): the menus and the loading screen of oe-game.
//
// Immediate mode: every frame the program calls begin(), then the widgets it wants, then end(), and
// draws list(). A widget's answer is its return value. Rectangles are in layout units: the screen is
// at least 1600 x 900 of them, so a page looks the same on every display. No GPU, no platform code:
// input comes in as Input, pictures and fonts through Assets.

#include "oe/model/ui.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/modern/icon_names.hpp"
#include "oe/ui/panel.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace oe::ui::modern {

using render::UiRect;
using HAlign = model::UiHAlign;
using VAlign = model::UiVAlign;

constexpr std::uint32_t rgb(std::uint32_t hex, int alpha = 255) {
    return ((hex >> 16) & 255u) | (hex & 0xff00u) | ((hex & 255u) << 16) |
           (static_cast<std::uint32_t>(alpha) << 24);
}

// The palette. Yellow marks only what is selected, needs the player or is the page's main action.
namespace color {
inline constexpr std::uint32_t kPanel = rgb(0x252c30), kRaise = rgb(0x363f44), kRaise2 = rgb(0x465157),
                               kLine = rgb(0x4b565c), kWell = rgb(0x171c1f), kFront = rgb(0x1d2326),
                               kEmpty = rgb(0x2b3337), kOff = rgb(0x20272a), kInk = rgb(0xf3f1ea),
                               kInk2 = rgb(0xb3babb), kDim = rgb(0x7e898d), kSignal = rgb(0xf7c600),
                               kSignalOver = rgb(0xffd839), kDark = rgb(0x1d2326), kGood = rgb(0x58b077),
                               kBad = rgb(0xff7a66), kDanger = rgb(0xe2412d), kTip = rgb(0x12161a);
} // namespace color

enum class Face : std::uint8_t { Text, Strong, Title, Count };

class Assets {
  public:
    virtual ~Assets() = default;
    // The face with an em of `pixels`; null: it cannot be read, its text is left out.
    virtual const render::UiFont* font(Face face, int pixels) = 0;
    virtual std::uint32_t icons() = 0;                         // texture of the icon atlas (icon_names.hpp)
    virtual const UiImage* image(const std::string& path) = 0; // null: missing
};

struct Input {
    float mouse_x = -1, mouse_y = -1; // pixels
    bool left_down = false, left_pressed = false, left_released = false;
    bool right_down = false, right_pressed = false, right_released = false;
    bool double_click = false;
    float wheel = 0; // positive away from the player
    // Keys that went down, repeats included.
    enum Key : std::uint8_t {
        Next,
        Previous,
        Up,
        Down,
        Left,
        Right,
        Enter,
        Space,
        Escape,
        Backspace,
        Delete,
        Home,
        End,
        PageUp,
        PageDown,
        SelectAll,
        Copy,
        Cut,
        Paste,
        KeyCount
    };
    std::array<bool, KeyCount> keys{};
    std::string text;      // typed
    std::string clipboard; // when Paste was pressed
};

struct Text {
    float size = 18; // em, in layout units
    std::uint32_t color = color::kInk;
    Face face = Face::Text;
    HAlign h = HAlign::Left;
    VAlign v = VAlign::Center;
    bool wrap = false; // false: one line, cut with "..." where it does not fit
};

enum class Look : std::uint8_t { Plain, Main, Quiet };

class Kit {
  public:
    void begin(Assets& assets, const Input& input, float width, float height, double time, float scale = 1);
    void end();
    const render::UiDrawList& list() const { return list_; }
    render::UiDrawList& list() { return list_; }

    float width() const { return width_; }
    float height() const { return height_; }
    float scale() const { return scale_; } // pixels per unit
    double time() const { return time_; }
    const Input& input() const { return *input_; }
    UiRect screen() const { return {0, 0, width_, height_}; }
    UiRect pixels(const UiRect& r) const;
    float mouse_x() const { return input_->mouse_x / scale_; }
    float mouse_y() const { return input_->mouse_y / scale_; }
    // A held widget keeps the pointer, wherever it goes.
    bool holding() const { return active_ != 0; }
    bool typing() const { return typing_; } // a text field has the keyboard
    // What was copied this frame, for the system's clipboard; empty: nothing.
    const std::string& copied() const { return copied_; }

    // Drawing.
    void fill(const UiRect& r, std::uint32_t color, float radius = 3);
    // Colours at the left and right edge, or the top and bottom one.
    void gradient(const UiRect& r, std::uint32_t from, std::uint32_t to, bool down = false);
    void frame(const UiRect& r, std::uint32_t color, float thickness = 2);
    void icon(const UiRect& r, Icon icon, std::uint32_t color = color::kInk); // fitted
    // A picture whole inside `r`, or (`cover`) filling it with its edges cut. False: no such picture.
    bool picture(const UiRect& r, const std::string& path, bool cover = false,
                 std::uint32_t tint = 0xffffffffu);
    void picture(const UiRect& r, const UiImage& image, bool cover = false, std::uint32_t tint = 0xffffffffu);
    void texture(const UiRect& r, std::uint32_t texture, std::uint32_t tint = 0xffffffffu);
    float text(const UiRect& r, std::string_view utf8, const Text& style = {}); // the height used
    float text_width(std::string_view utf8, const Text& style = {});
    float text_height(std::string_view utf8, float width, const Text& style = {}); // wrapped

    void push_clip(const UiRect& r);
    void pop_clip();
    // Widgets named inside belong to `name`: rows of a list may repeat their names.
    void push_id(std::string_view name);
    void push_id(std::size_t index);
    void pop_id();
    // Until the matching call with false, widgets are drawn but take no input (behind a dialog).
    void block(bool on);

    struct Hit {
        bool over = false, held = false, clicked = false, right_clicked = false, focused = false;
        explicit operator bool() const { return clicked; }
    };
    // The bare behaviour of a button: a click is a press and a release on the same thing.
    Hit hit(std::string_view id, const UiRect& r, bool enabled = true, bool focusable = true);

    bool button(std::string_view label, const UiRect& r, Look look = Look::Plain, bool enabled = true);
    bool icon_button(std::string_view tip, const UiRect& r, Icon icon, bool enabled = true, bool on = false);
    // A pressed look for tiles: the colour under the pointer, held down, or at rest.
    std::uint32_t shade(const Hit& hit, std::uint32_t rest = color::kRaise) const;
    // One of several, side by side. True when it changed.
    bool segmented(std::string_view id, const UiRect& r, std::span<const char* const> names, int& picked,
                   bool enabled = true);
    bool toggle(std::string_view id, const UiRect& r, bool& on, bool enabled = true);
    bool slider(std::string_view id, const UiRect& r, float& value, float lo, float hi, float step = 0,
                bool enabled = true);
    // Arrows around a value: -1, 0 or +1.
    int stepper(std::string_view id, const UiRect& r, std::string_view value, bool enabled = true);
    // True when Enter was pressed in it.
    bool field(std::string_view id, const UiRect& r, std::string& value, std::string_view hint = {},
               std::size_t max_bytes = 256, bool secret = false, bool enabled = true);
    // Text of several lines, broken where the box ends. Enter starts a new one.
    void text_area(std::string_view id, const UiRect& r, std::string& value, std::string_view hint = {},
                   std::size_t max_bytes = 2000);
    void focus_field(std::string_view id); // the next field() of this name gets the keyboard
    // The keyboard goes on from this widget; `show`: with its mark, as if walked to.
    void focus(std::string_view id, bool show = false);
    // Whether the widget the keyboard is on lies in `r` (as it was in the last frame).
    bool focus_within(const UiRect& r) const;
    void focus_ring(const UiRect& r, const Hit& hit); // for widgets made of hit()

    // A scrolling area: what is drawn until end_scroll is cut at `r`. Add the returned offset to
    // every y; give end_scroll the content's bottom without it.
    float begin_scroll(std::string_view id, const UiRect& r);
    void end_scroll(float content_bottom);
    void scroll_to_end(std::string_view id);
    void scroll_into_view(std::string_view id, float top, float bottom); // content coordinates

    void tip(const UiRect& at, std::string_view text); // drawn over everything at end()
    bool escape();                                     // Escape, once: a second asker gets false

  private:
    struct Scroll {
        float at = 0, content = 0;
        UiRect view;
        bool to_end = false;
    };
    struct Edit {
        bool mine = false, over = false, entered = false; // mine: it has the keyboard
    };
    Edit edit(std::string_view id, const UiRect& r, std::string& value, std::size_t max_bytes, bool secret,
              bool enabled, bool lines);
    std::uint32_t name(std::string_view id) const;
    render::UiTextStyle style_of(const Text& style);
    void quad(const UiRect& pixels, float u0, float v0, float u1, float v1, std::uint32_t color);
    bool key(Input::Key k) const { return input_->keys[k]; }

    Assets* assets_ = nullptr;
    const Input* input_ = nullptr;
    Input none_;
    render::UiDrawList list_;
    float width_ = 1600, height_ = 900, scale_ = 1;
    double time_ = 0;
    std::vector<UiRect> clips_; // pixels
    std::vector<std::uint32_t> ids_;
    int blocked_ = 0;
    std::uint32_t active_ = 0; // the widget the left button went down on
    std::uint32_t right_active_ = 0;
    bool active_seen_ = false, right_seen_ = false;
    // Keyboard focus: the widgets of the last frame in their order. Tab walks the order, the arrows go to
    // the neighbour on that side.
    struct Stop {
        std::uint32_t id = 0, scroll = 0; // scroll: the list it is in, 0: none
        UiRect at;                        // pixels
        bool seen = true;                 // not scrolled out of its list
        bool sideways = false;            // it has a use of its own for left and right
    };
    const Stop* neighbour(const Stop& from, int dx, int dy) const;
    std::uint32_t focus_ = 0;
    bool focus_shown_ = false, focus_moved_ = false;
    std::vector<Stop> order_, last_order_;
    std::unordered_map<std::uint32_t, Scroll> scrolls_;
    std::vector<std::uint32_t> open_scrolls_;
    // The text field with the keyboard.
    std::uint32_t field_ = 0, field_wanted_ = 0;
    std::size_t caret_ = 0;
    bool selected_ = false, typing_ = false;
    bool field_lines_ = false; // it has several lines: up and down are its own
    std::string copied_;
    std::string tip_;
    UiRect tip_at_;
    bool escape_ = false;
    std::string scratch_;
};

} // namespace oe::ui::modern
