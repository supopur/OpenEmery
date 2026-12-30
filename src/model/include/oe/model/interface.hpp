#pragma once
// What a mod or a script changes about the new in-game interface: `[interface]` of mod.toml
// (docs/formats/native-mod.md) and OEUI::ShowPart. The original's interface ignores all but `use`.

#include <array>
#include <cstdint>
#include <optional>

namespace oe::model {

inline constexpr int kMaxUnitGroups = 9;

// The parts that can be hidden; the others take their room.
enum class InterfacePart : std::uint8_t {
    Fire, // the service buttons, in the order of model::Service
    Police,
    Ambulance,
    Technical,
    Speed,
    Stats, // money, time, injured, score
    Commands,
    Unit, // the panel of what is selected
    Minimap,
    MinimapButtons,
    Messages,
    Count
};
inline constexpr std::size_t kInterfacePartCount = static_cast<std::size_t>(InterfacePart::Count);

struct InterfaceParts {
    std::uint16_t hidden = 0; // a bit for each InterfacePart
    std::uint8_t groups = kMaxUnitGroups; // how many show, 0 to kMaxUnitGroups

    bool shown(InterfacePart p) const { return (hidden >> static_cast<unsigned>(p) & 1u) == 0; }
    void show(InterfacePart p, bool on) {
        const auto bit = static_cast<std::uint16_t>(1u << static_cast<unsigned>(p));
        hidden = static_cast<std::uint16_t>(on ? hidden & ~bit : hidden | bit);
    }
    bool operator==(const InterfaceParts&) const = default;
};

enum class InterfaceKind : std::uint8_t { Unset, New, Legacy };
// Where the pictures of units come from: their models, or the original game's files.
enum class PictureSource : std::uint8_t { Unset, Rendered, Original };

enum class InterfaceColor : std::uint8_t { Panel, Well, Button, Text, Accent, Fire, Police, Ambulance, Technical, Count };
inline constexpr std::size_t kInterfaceColorCount = static_cast<std::size_t>(InterfaceColor::Count);

struct InterfaceOptions {
    InterfaceKind use = InterfaceKind::Unset;
    InterfaceParts parts;
    std::array<std::optional<std::uint32_t>, kInterfaceColorCount> colors{}; // 0xRRGGBB
    PictureSource vehicles = PictureSource::Unset, people = PictureSource::Unset, services = PictureSource::Unset;
    bool operator==(const InterfaceOptions&) const = default;
};

} // namespace oe::model
