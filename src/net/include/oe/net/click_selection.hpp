#pragma once
// What a left click does to a client's selection (docs/legacy/behaviour.md "Selecting with
// modifier keys"). Pure: the view gathers which units may be selected and which are on screen,
// this decides the new selection, and the view sends it to the server as before
// (sim::cmd::SetSelected, which the server checks with Simulation::selectable_by).
//
//   plain click:        the unit alone; on a selected unit: that one leaves the selection;
//                       on the ground (or what cannot be selected): nothing selected.
//   Shift + click:      every unit of the clicked one's type that is on screen (as in RTS
//                       games). It replaces the selection, unless the selection already holds a
//                       unit of another type: then that type's units are added to it.
//                       On the ground: the selection stays.
//   Ctrl / Cmd + click: the unit is added, or removed if it was selected. On the ground: the
//                       selection stays.

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace oe::net {

enum class SelectClick : std::uint8_t {
    Plain,
    SameType, // Shift
    Toggle,   // Ctrl, or Cmd on macOS
};

// A unit the player may select, as the view sees it.
struct SelectableUnit {
    sim::ObjectId id;
    // Its type: the prototype file it was made from. Empty: a type of its own (a downed
    // person, which is selectable to see its health but never gathered with others).
    std::string_view type;
    bool on_screen = false;
};

// Whether two prototype paths name the same file: ASCII case and the kind of slash ignored, as the
// game's file system does.
inline bool same_prototype(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto fold = [](char c) {
            return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '\\' ? '/' : c;
        };
        if (fold(a[i]) != fold(b[i])) {
            return false;
        }
    }
    return true;
}

// The selection after a left click on `clicked` (kNoObject: the ground, or something that cannot
// be selected) with the keys of `mode`. `units`: every unit that may be selected now; a clicked
// unit that is not among them counts as the ground. The order is kept, new units go at the end
// (the first one is the unit the view follows); a Shift click that replaces puts the clicked unit
// first, then the others in the order of `units`.
inline std::vector<sim::ObjectId> click_selection(std::span<const sim::ObjectId> current,
                                                  sim::ObjectId clicked, SelectClick mode,
                                                  std::span<const SelectableUnit> units) {
    std::vector<sim::ObjectId> out(current.begin(), current.end());
    const auto find_unit = [&](sim::ObjectId id) -> const SelectableUnit* {
        const auto it =
            std::find_if(units.begin(), units.end(), [&](const SelectableUnit& u) { return u.id == id; });
        return it == units.end() ? nullptr : &*it;
    };
    const SelectableUnit* hit = clicked ? find_unit(clicked) : nullptr;
    const auto selected = [&](sim::ObjectId id) {
        return std::find(out.begin(), out.end(), id) != out.end();
    };
    if (!hit) {
        if (mode == SelectClick::Plain) {
            out.clear(); // a click on empty ground
        }
        return out;
    }
    switch (mode) {
    case SelectClick::Plain:
        if (selected(clicked)) {
            std::erase(out, clicked); // a click on a selected unit
        } else {
            out = {clicked};
        }
        return out;
    case SelectClick::Toggle:
        if (selected(clicked)) {
            std::erase(out, clicked);
        } else {
            out.push_back(clicked);
        }
        return out;
    case SelectClick::SameType:
        break;
    }
    const auto of_type = [&](const SelectableUnit& u) {
        return u.id == clicked ||
               (!hit->type.empty() && !u.type.empty() && same_prototype(u.type, hit->type));
    };
    // Another type in the selection: add to it. Only this type (or nothing, or only units that
    // cannot be selected any more): replace.
    const bool add = std::any_of(out.begin(), out.end(), [&](sim::ObjectId id) {
        const SelectableUnit* u = find_unit(id);
        return u && !of_type(*u);
    });
    if (!add) {
        out = {clicked};
    } else if (!selected(clicked)) {
        out.push_back(clicked);
    }
    for (const SelectableUnit& u : units) {
        if (u.on_screen && of_type(u) && !selected(u.id)) {
            out.push_back(u.id);
        }
    }
    return out;
}

// Whether a point is inside the picture of a perspective camera at `eye` looking along `forward`
// (`right`, `up`: its unit axes; `tan_half_fov`: the tangent of half the vertical lens angle;
// `aspect`: width / height). Points behind the eye are not.
inline bool in_view(Vec3 eye, Vec3 forward, Vec3 right, Vec3 up, float tan_half_fov, float aspect,
                    Vec3 point) {
    const Vec3 rel{point.x - eye.x, point.y - eye.y, point.z - eye.z};
    const auto dot = [](Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
    const float depth = dot(rel, forward);
    if (depth <= 0 || tan_half_fov <= 0) {
        return false;
    }
    const float half_h = depth * tan_half_fov, half_w = half_h * aspect;
    const float x = dot(rel, right), y = dot(rel, up);
    return x >= -half_w && x <= half_w && y >= -half_h && y <= half_h;
}

} // namespace oe::net
