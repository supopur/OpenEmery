#pragma once
// User interface descriptions: dialogs made of nested elements (boxes, pictures,
// texts, buttons), text tables and the catalogue of units that can be called in.
//
// These types say what an interface contains, not how a file spells it. The
// legacy codec (oe/codec/legacy/ui.hpp) fills them from the original game's UI
// files; the ui module lays them out and draws them.
//
// Units of length are pixels of the layout the dialog was designed for (the
// original's 1024 x 768 screen); the ui module scales them to the window.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::model {

// sRGB-encoded colour with alpha, as the art was made (not linear).
struct UiColor {
    std::uint8_t r = 255, g = 255, b = 255, a = 255;
    bool operator==(const UiColor&) const = default;
    // 0xAABBGGRR, the byte order R, G, B, A in memory.
    std::uint32_t packed() const {
        return static_cast<std::uint32_t>(r) | (static_cast<std::uint32_t>(g) << 8) |
               (static_cast<std::uint32_t>(b) << 16) | (static_cast<std::uint32_t>(a) << 24);
    }
};

enum class UiHAlign : std::uint8_t { Left, Center, Right };
enum class UiVAlign : std::uint8_t { Top, Center, Bottom };

// What an element shows. Every field is optional: a look for a state of a
// button only sets what differs, the rest comes from the element's own look,
// then from defaults (no picture, white text, left and top aligned).
struct UiLook {
    // Picture: a path in the virtual file system. It is drawn texel for pixel
    // from the element's top left and repeats over larger elements, cut at the
    // element's edges. `image_size`, if set, is the part of the picture (from its
    // top left, in texels) that is stretched over the whole element instead.
    std::optional<std::string> image;
    std::optional<UiColor> image_color; // multiplies the picture (a plain colour without one)
    std::optional<int> image_width, image_height;

    // Text: either literal or the id of an entry of the text table (StringTable).
    std::optional<std::string> text;
    std::optional<std::string> font; // a bitmap font, path without extension
    std::optional<UiColor> text_color;
    std::optional<UiColor> blink_color; // blinking texts alternate with this colour
    std::optional<float> text_scale;    // glyph size factor, 1 = the font's own size
    std::optional<UiHAlign> halign;
    std::optional<UiVAlign> valign;
    std::optional<int> margin_left, margin_top, margin_right, margin_bottom; // pixels
    std::optional<float> char_spacing, line_spacing; // pixels added after each glyph / line
    std::optional<bool> single_line;

    bool operator==(const UiLook&) const = default;
};

// Interaction states of buttons. Toggle buttons use Checked and Unchecked for
// their two positions on top of the others.
enum class UiState : std::uint8_t { Normal, Highlighted, Pressed, Disabled, Checked, Unchecked, Count };
inline constexpr std::size_t kUiStateCount = static_cast<std::size_t>(UiState::Count);

enum class UiKind : std::uint8_t {
    Dialog,       // a whole window
    Box,          // a group of elements
    Bitmap,       // a picture
    Text,         // a text
    BlinkText,    // a text that can blink
    Button,       // clicked
    ToggleButton, // switched on and off
    ScrollText,   // a scrolling text area (its children: window, template, slider)
    Slider,
    ItemList,     // a scrolling list of repeated items (its children: prev, next, item template)
    ListPrev,     // the list's scroll buttons
    ListNext,
    ItemTemplate, // what one item of a list looks like
    ModelPreview, // a rotating 3D model
    Style,        // a named look that is not drawn by itself (minimap symbols, templates)
};

struct UiElement {
    UiKind kind = UiKind::Box;
    std::string id;
    std::string type; // the kind as written in the source (lower case), for messages and styles
    // Position relative to the parent and size; unset: 0 for the position, the
    // picture's size (or the parent's) for the size.
    std::optional<int> x, y, width, height;
    UiLook look;
    std::array<std::optional<UiLook>, kUiStateCount> states;
    bool pickable = true;       // can be under the mouse (false: clicks go through)
    bool clip_children = true;  // children are cut at this element's edges
    std::string tooltip;        // text table id or literal
    // Attributes of the element that have no field above, in source order.
    std::vector<std::pair<std::string, std::string>> extra;
    // Front to back: the first child is drawn on top and picked first.
    std::vector<UiElement> children;

    const std::string* attribute(std::string_view key) const;
    // First child (not deeper) with this id, ASCII case ignored.
    const UiElement* child(std::string_view child_id) const;
    // A descendant by a path of ids separated by '/', e.g. "boxNavigator/btnSpeed0".
    const UiElement* find(std::string_view path) const;

    bool operator==(const UiElement&) const = default;
};

struct UiDialog {
    UiElement root; // kind Dialog
    // Problems that did not stop reading (unknown templates, missing style sheets).
    std::vector<std::string> warnings;
};

// Texts by id. Later additions replace earlier ones, as a mod's tables replace
// the game's.
struct StringTable {
    // Looked up by std::string_view without making a string.
    struct Hash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    std::unordered_map<std::string, std::string, Hash, std::equal_to<>> entries;

    const std::string* find(std::string_view id) const {
        const auto it = entries.find(id);
        return it == entries.end() ? nullptr : &it->second;
    }
    // The text for `id_or_text`, or `id_or_text` itself if there is no such id.
    const std::string& text(const std::string& id_or_text) const {
        const std::string* t = find(id_or_text);
        return t ? *t : id_or_text;
    }
};

// The four emergency services, in the order of the vehicle menu's tabs.
enum class Service : std::uint8_t { Fire, Police, Ambulance, Technical, Count };
inline constexpr std::size_t kServiceCount = static_cast<std::size_t>(Service::Count);

// A vehicle or a kind of personnel that can be bought or called in.
struct UnitEntry {
    std::string id;     // e.g. "RTW", "DOCTOR"
    std::string folder; // where its pictures are
    Service service = Service::Fire;
    bool vehicle = true;
    std::string prototype; // in free play; empty if not available there
    int price = 0;
    int count = 0;         // how many can be called in at once (0: no limit given)
    int space = 0;         // seats
    int load_space = 0;    // transport places, separate from crew seats
    int speed = 0;         // unit.xml <speed value="..." /> (0: unspecified)
    // Vehicles: the crew it comes with (<personnel> units with a <defaultcount>: unit id
    // and count) and the personnel it may take besides (units without one).
    struct Crew {
        std::string unit;
        int count = 0;
        bool operator==(const Crew&) const = default;
    };
    std::vector<Crew> crew;
    std::vector<std::string> optional_crew;
    // Vehicles: the equipment on board (<equipment> unit ids, Units/Equipment/<folder>/unit.xml).
    std::vector<std::string> equipment;
    // Left out of the vehicle list (<hidden value="1"/>: the base game's FMB).
    bool hidden = false;
    bool target_only = false; // dispatch requires a destination (water bomber)
    // Button pictures in the vehicle list: normal, highlighted, pressed, disabled.
    std::array<std::string, 4> button_images;
    // Its small icon (the crew of the purchase panel): normal, highlighted, pressed.
    std::array<std::string, 3> icon_images;
    std::string portrait; // the big picture of the selected unit (vehicles)
    // Persons: big pictures by variant ("male", "fem_up", ...), file paths.
    std::vector<std::pair<std::string, std::string>> portraits;
    // Persons: pictures for a vehicle's seat cells by the same variants (normal, highlighted,
    // pressed). The `portr_*` files leave room for the health bar; `icon_*` where a unit has none.
    std::vector<std::pair<std::string, std::array<std::string, 3>>> seat_images;
};

// Which unit and picture belong to a prototype (for the selected unit's portrait).
struct UnitPortrait {
    std::string unit;    // UnitEntry::id, ASCII case ignored
    std::string variant; // persons: the big picture variant
    std::string text;    // short name id
};

// The name to show for a portrait entry. `text` names an entry of the text table by its full id or
// without the `ID_PORTRAIT_` in front ("DLK_1"); failing that the unit's `ID_NAME_`, then `text` as
// written. Empty if there is nothing.
std::string portrait_name(const StringTable& strings, const UnitPortrait& portrait);

// A piece of equipment a vehicle carries (Units/Equipment/<folder>/unit.xml): the purchase
// panel shows its icon.
struct EquipmentEntry {
    std::string id;     // e.g. "FIRE HOSE"
    std::string folder; // where its pictures are
    std::array<std::string, 3> icon_images; // icon.dds, icon_active.dds, icon_down.dds
};

struct UnitCatalog {
    std::vector<UnitEntry> units; // vehicles then personnel, per service in list order
    std::vector<EquipmentEntry> equipment; // in folder order
    // Prototype path (ASCII lower case, '/' separators, no device) -> portrait.
    std::unordered_map<std::string, UnitPortrait> portraits;

    // The unit with this id (ASCII case ignored), or nullptr.
    const UnitEntry* find(std::string_view id) const;
    // The unit for a prototype, or nullptr; `variant` gets its picture variant.
    const UnitEntry* for_prototype(std::string_view prototype, std::string* variant = nullptr) const;
    // Its `portraits` entry, or null. A team member on foot (`..._single`, `..._tut`) that
    // the list does not name counts as the plain person.
    const UnitPortrait* portrait_of(std::string_view prototype) const;
    // The picture that shows a unit of this prototype, or an empty string.
    std::string portrait_image(std::string_view prototype) const;
    // The seat cell pictures of a person of this prototype; empty strings if there are none.
    std::array<std::string, 3> seat_images(std::string_view prototype) const;
    // The equipment with this id (ASCII case ignored), or nullptr.
    const EquipmentEntry* find_equipment(std::string_view id) const;

    // Free play (docs/sim.md "Purchase"). The person types a vehicle can seat, in its file's
    // order (<personnel>: the default crew's types first as listed, then the others).
    std::vector<const UnitEntry*> personnel_of(const UnitEntry& vehicle) const;
    // The crew a vehicle comes with: one unit id per seat (<defaultcount>), at most its seats.
    std::vector<std::string> default_crew(const UnitEntry& vehicle) const;
    // Whether `crew` (person unit ids) may ride in `vehicle`: known persons it can seat, no more
    // than its seats.
    bool crew_fits(const UnitEntry& vehicle, const std::vector<std::string>& crew) const;
    // What sending one vehicle with this crew costs (the panel's "Deployment costs"): its price
    // and its crew's (**confirmed**: 2,500 + 25 for a water tender with one firefighter).
    std::int64_t deployment_cost(const UnitEntry& vehicle, const std::vector<std::string>& crew) const;
};

// ASCII lower case, '\' as '/', without a "mod:" or "base:" device: the key of
// UnitCatalog::portraits.
std::string unit_prototype_key(std::string_view prototype);

} // namespace oe::model
