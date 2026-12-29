// OpenEmery OEHose namespace (api/openemery/hose.json): shape, points, pressure, surge and
// collisions of fire hoses (docs/modding/openemery-api.md "OEHose"). Hoses go by their number. An
// unknown hose, a point or piece it does not have, an unknown name or a refused value give 0,
// NULL or false.
#include "api/bridge.hpp"

#include "legacy_api.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace oe::legacy_api::OEHose {
namespace {

using Op = sim::HoseOperation;

sim::ObjectId object_of(const GameObject* object) {
    if (!bridge::simulation() || !object || !bridge::valid_ptr(object)) {
        return {};
    }
    return bridge::as_object(*object);
}

const sim::Hose* find(int hose) {
    const sim::Simulation* s = bridge::simulation();
    return s && hose > 0 ? s->hose(static_cast<std::uint32_t>(hose)) : nullptr;
}

const sim::HoseSegment* piece(int hose, int segment) {
    const sim::Hose* h = find(hose);
    return h && segment >= 0 && static_cast<std::size_t>(segment) < h->segments.size()
               ? &h->segments[static_cast<std::size_t>(segment)]
               : nullptr;
}

sim::cmd::HoseOrder order(Op operation, int hose, int index = 0) {
    sim::cmd::HoseOrder c;
    c.operation = operation;
    c.hose = static_cast<std::uint32_t>(std::max(hose, 0));
    c.index = index;
    return c;
}

bool give(sim::cmd::HoseOrder c) {
    return find(static_cast<int>(c.hose)) && bridge::try_execute(std::move(c));
}

bool give_at(Op operation, int hose, int index, const Vector& at, bool on_ground) {
    auto c = order(operation, hose, index);
    c.point = bridge::vec_from_legacy(at);
    c.flag = on_ground;
    return give(std::move(c));
}

bool give_named(Op operation, int hose, int index, const char* name, float value) {
    auto c = order(operation, hose, index);
    c.name = name ? name : "";
    c.value = value;
    return give(std::move(c));
}

GameObject* object_or_null(sim::ObjectId id) {
    return id && bridge::simulation()->world().exists(id) ? bridge::borrow_game_object(id) : nullptr;
}

} // namespace

int Of(GameObject* holder) {
    const sim::ObjectId id = object_of(holder);
    const sim::Hose* h = id ? bridge::simulation()->hose_of(id) : nullptr;
    return h ? static_cast<int>(h->id) : 0;
}

int At(GameObject* source, int index) {
    const sim::ObjectId id = object_of(source);
    if (!id || index < 0) {
        return 0;
    }
    for (const sim::Hose& h : bridge::simulation()->hoses()) {
        if ((h.loose ? h.ends[0].object : h.source) == id && index-- == 0) {
            return static_cast<int>(h.id);
        }
    }
    return 0;
}

int Count() {
    const sim::Simulation* s = bridge::simulation();
    return s ? static_cast<int>(s->hoses().size()) : 0;
}

int Get(int index) {
    return index >= 0 && index < Count()
               ? static_cast<int>(bridge::simulation()->hoses()[static_cast<std::size_t>(index)].id)
               : 0;
}

bool Exists(int hose) {
    return find(hose) != nullptr;
}

GameObject* GetHolder(int hose) {
    const sim::Hose* h = find(hose);
    return h ? object_or_null(h->loose ? h->ends[1].object : h->holder) : nullptr;
}

GameObject* GetSource(int hose) {
    const sim::Hose* h = find(hose);
    return h ? object_or_null(h->loose ? h->ends[0].object : h->source) : nullptr;
}

int Create(const Vector& from, const Vector& to) {
    auto c = order(Op::Create, 0);
    c.point = bridge::vec_from_legacy(from);
    c.other = bridge::vec_from_legacy(to);
    if (!bridge::simulation() || !bridge::try_execute(std::move(c))) {
        return 0;
    }
    return static_cast<int>(bridge::simulation()->last_hose());
}

bool Attach(int hose, int end, GameObject* object, const Vector& offset) {
    const sim::ObjectId id = object_of(object);
    if (!id) {
        return false;
    }
    auto c = order(Op::Anchor, hose, end);
    c.object = id;
    c.point = bridge::vec_from_legacy(offset);
    return give(std::move(c));
}

int CreateBetween(GameObject* from, GameObject* to) {
    if (!object_of(from) || !object_of(to)) {
        return 0;
    }
    const Vector middle(0.0f, 0.0f, 0.0f);
    const int hose = Create(middle, middle);
    if (hose != 0) {
        Attach(hose, 0, from, middle);
        Attach(hose, 1, to, middle);
    }
    return hose;
}

bool MoveEnd(int hose, int end, const Vector& position) {
    return give_at(Op::Anchor, hose, end, position, false);
}

bool Remove(int hose) {
    return give(order(Op::Remove, hose));
}

int GetPointCount(int hose) {
    const sim::Hose* h = find(hose);
    return h ? static_cast<int>(h->path.size()) : 0;
}

Vector GetPoint(int hose, int index) {
    const sim::Hose* h = find(hose);
    return h && index >= 0 && static_cast<std::size_t>(index) < h->path.size()
               ? bridge::vec_to_legacy(h->path[static_cast<std::size_t>(index)])
               : Vector(0.0f, 0.0f, 0.0f);
}

bool AddPoint(int hose, const Vector& position, bool on_ground) {
    return give_at(Op::AddPoint, hose, 0, position, on_ground);
}

bool InsertPoint(int hose, int index, const Vector& position, bool on_ground) {
    return give_at(Op::InsertPoint, hose, index, position, on_ground);
}

bool MovePoint(int hose, int index, const Vector& position, bool on_ground) {
    return give_at(Op::MovePoint, hose, index, position, on_ground);
}

bool RemovePoint(int hose, int index) {
    return give(order(Op::RemovePoint, hose, index));
}

bool ClearPoints(int hose) {
    return give(order(Op::ClearPoints, hose));
}

bool SetPinned(int hose, int index, bool pinned) {
    auto c = order(Op::Pin, hose, index);
    c.flag = pinned;
    return give(std::move(c));
}

bool IsPinned(int hose, int index) {
    const sim::HoseSegment* s = index < GetPointCount(hose) ? piece(hose, index) : nullptr;
    return s && s->pinned;
}

bool SetManual(int hose, bool manual) {
    auto c = order(Op::Manual, hose);
    c.flag = manual;
    return give(std::move(c));
}

bool IsManual(int hose) {
    const sim::Hose* h = find(hose);
    return h && h->manual;
}

bool Smooth(int hose, float amount, int passes) {
    auto c = order(Op::Smooth, hose, passes);
    c.value = amount;
    return give(std::move(c));
}

bool Resample(int hose, float spacing) {
    auto c = order(Op::Resample, hose);
    c.value = spacing;
    return give(std::move(c));
}

bool RouteTo(int hose, const Vector& position) {
    return give_at(Op::Route, hose, 0, position, true);
}

bool Avoid(int hose) {
    return give(order(Op::Avoid, hose));
}

float GetLength(int hose) {
    const sim::Hose* h = find(hose);
    return h ? bridge::simulation()->hose_laid(*h) : 0;
}

float GetMaxLength(int hose) {
    const sim::Hose* h = find(hose);
    return h && !h->loose ? bridge::simulation()->hose_reach(*h) : 0;
}

bool SetMaxLength(int hose, float length) {
    auto c = order(Op::Length, hose);
    c.value = length;
    return give(std::move(c));
}

bool Set(int hose, const char* name, float value) {
    return give_named(Op::Set, hose, 0, name, value);
}

float GetSetting(int hose, const char* name) {
    const sim::Hose* h = find(hose);
    const auto setting = h && name ? sim::find_hose_setting(name) : std::nullopt;
    return setting ? sim::hose_setting(h->tuning, *setting) : 0;
}

bool Has(const char* name) {
    return name && sim::find_hose_setting(name).has_value();
}

bool Reset(int hose, const char* name) {
    return give_named(Op::Reset, hose, 0, name, 0);
}

int GetSegmentCount(int hose) {
    const sim::Hose* h = find(hose);
    return h ? static_cast<int>(h->path.size()) + 1 : 0;
}

int SegmentAt(int hose, const Vector& position) {
    const sim::Hose* h = find(hose);
    const sim::Simulation* s = bridge::simulation();
    const auto start = h ? s->hose_start(*h) : std::nullopt;
    const auto end = h ? s->hose_end(*h) : std::nullopt;
    if (!start || !end) {
        return -1;
    }
    const oe::Vec3 p = bridge::vec_from_legacy(position);
    int best = 0;
    float nearest = -1;
    oe::Vec3 a = *start;
    for (std::size_t i = 0; i <= h->path.size(); ++i) {
        const oe::Vec3 b = i < h->path.size() ? h->path[i] : *end;
        const float dx = b.x - a.x, dy = b.y - a.y, all = dx * dx + dy * dy;
        const float t = all > 0 ? std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / all, 0.0f, 1.0f) : 0;
        const float away = sim::distance_xy({a.x + dx * t, a.y + dy * t, 0}, p);
        if (nearest < 0 || away < nearest) {
            nearest = away;
            best = static_cast<int>(i);
        }
        a = b;
    }
    return best;
}

bool SetSegment(int hose, int segment, const char* name, float value) {
    return give_named(Op::SetSegment, hose, segment, name, value);
}

float GetSegment(int hose, int segment, const char* name) {
    const sim::HoseSegment* s = piece(hose, segment);
    return s && name ? sim::segment_value(*s, name).value_or(0) : 0;
}

bool ResetSegment(int hose, int segment) {
    return give(order(Op::ResetSegment, hose, segment));
}

float GetPressure(int hose, int segment) {
    const sim::HoseSegment* s = piece(hose, segment);
    return s ? s->bar : 0;
}

float GetNozzlePressure(int hose) {
    return GetPressure(hose, GetSegmentCount(hose) - 1);
}

float GetFill(int hose) {
    const sim::Hose* h = find(hose);
    float all = 0, wet = 0;
    if (h) {
        for (const sim::HoseSegment& s : h->segments) {
            all += s.length;
            wet += s.length * s.fill;
        }
    }
    return all > 0 ? wet / all : 0;
}

bool IsCharged(int hose) {
    const sim::Hose* h = find(hose);
    return h && h->charged;
}

float GetFlow(int hose) {
    const sim::Hose* h = find(hose);
    return h ? h->flow : 0;
}

} // namespace oe::legacy_api::OEHose
