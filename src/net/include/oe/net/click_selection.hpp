#pragma once
// Client selection rules. The view supplies eligible units in snapshot order.
// The server checks the resulting SetSelected commands (docs/legacy/behaviour.md).

#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace oe::net {

enum class SelectClick : std::uint8_t { Plain, SameType, Toggle };

struct SelectionRect {
    Vec2 min, max;

    static SelectionRect between(Vec2 a, Vec2 b) {
        return {{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
    }

    // The complement of a click: the pointer moved farther than `slop` from where it went down
    // (InputFrame::click_slop, in the rectangle's units).
    bool is_drag(float slop) const {
        const float w = max.x - min.x, h = max.y - min.y;
        return w * w + h * h > slop * slop;
    }

    bool contains(Vec2 p) const {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y;
    }

    bool overlaps(SelectionRect b) const {
        return min.x <= b.max.x && max.x >= b.min.x && min.y <= b.max.y && max.y >= b.min.y;
    }

    // Clip a projected edge to the rectangle, including parallel and zero-length edges.
    bool intersects(Vec2 a, Vec2 b) const {
        float first = 0, last = 1;
        const auto clip = [&](float p, float q, float lo, float hi) {
            if (p == q) return p >= lo && p <= hi;
            float t0 = (lo - p) / (q - p), t1 = (hi - p) / (q - p);
            if (t0 > t1) std::swap(t0, t1);
            first = std::max(first, t0);
            last = std::min(last, t1);
            return first <= last;
        };
        return clip(a.x, b.x, min.x, max.x) && clip(a.y, b.y, min.y, max.y);
    }

    // Corner indices differ by one bit along each of the box's twelve edges.
    bool touches_box(const std::array<Vec2, 8>& corners) const {
        for (unsigned i = 0; i < 8; ++i) {
            for (unsigned bit : {1u, 2u, 4u}) {
                if (!(i & bit) && intersects(corners[i], corners[i | bit])) return true;
            }
        }
        return false;
    }
};

// A single person's screen rectangle wins even over a nearer vehicle. Ambiguous
// rectangles or none leave the decision to the regular 3D hit test.
struct PersonHit {
    sim::ObjectId first;
    bool multiple = false;

    void add(sim::ObjectId id) {
        if (first) multiple = true;
        else first = id;
    }

    sim::ObjectId resolve(sim::ObjectId traced) const { return first && !multiple ? first : traced; }
};

// The local selection and the command accepted by the server can point at
// different objects. Prefer what a normal click selects over a right-click order.
struct PointerHits {
    sim::ObjectId selection, order;

    sim::ObjectId highlight(bool left_activates_order) const {
        if (selection && !left_activates_order) return selection;
        return order ? order : selection;
    }
};

struct SelectableUnit {
    sim::ObjectId id;
    std::string_view prototype;
    bool in_area = false; // camera picture for Shift, selection rectangle for a drag
    bool vehicle = false;
    std::int32_t vehicle_type = 0;
    std::uint32_t equipment = 0;
    bool downed = false;
};

inline bool same_selection_type(const SelectableUnit& a, const SelectableUnit& b) {
    if (a.vehicle != b.vehicle) return false;
    if (a.vehicle) return a.vehicle_type == b.vehicle_type;
    if (a.equipment != b.equipment || a.prototype.empty() || b.prototype.empty()) return false;
    const auto fold = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c == '\\' ? '/' : c;
    };
    // The original also compares the prefixes without the final five characters.
    const auto x = a.prototype, y = b.prototype;
    if (x.size() != y.size()) return false;
    const auto count = x.size() > 5 ? x.size() - 5 : x.size();
    return std::equal(x.begin(), x.begin() + count, y.begin(), [&](char l, char r) {
        return fold(l) == fold(r);
    });
}

inline std::vector<sim::ObjectId> click_selection(std::span<const sim::ObjectId> current,
                                                  sim::ObjectId clicked, SelectClick mode,
                                                  std::span<const SelectableUnit> units) {
    const auto hit = std::find_if(units.begin(), units.end(),
                                  [&](const SelectableUnit& u) { return u.id == clicked; });
    if (!clicked || hit == units.end()) return {};
    if (mode == SelectClick::Toggle) {
        std::vector<sim::ObjectId> out(current.begin(), current.end());
        if (!std::erase(out, clicked)) out.push_back(clicked);
        return out;
    }
    std::vector<sim::ObjectId> out{clicked};
    if (mode == SelectClick::SameType) {
        for (const auto& u : units) {
            if (u.id != clicked && u.in_area && same_selection_type(*hit, u)) out.push_back(u.id);
        }
    }
    return out;
}

inline std::vector<sim::ObjectId> drag_selection(std::span<const sim::ObjectId> current, bool additive,
                                                 std::span<const SelectableUnit> units) {
    std::vector<sim::ObjectId> out;
    if (additive) out.assign(current.begin(), current.end());
    const bool standing = std::any_of(units.begin(), units.end(), [](const SelectableUnit& u) {
        return u.in_area && !u.downed && !u.vehicle;
    });
    for (const auto& u : units) {
        if (!u.in_area || (standing && u.downed)) continue;
        if (!additive || std::find(current.begin(), current.end(), u.id) == current.end()) {
            out.push_back(u.id);
        }
    }
    return out;
}

} // namespace oe::net
