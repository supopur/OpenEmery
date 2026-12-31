#include "oe/net/replication.hpp"

#include "fields.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::net {

namespace wire {
template <class A> void fields(A& a, WorldObject& o) {
    a(o.id, o.kind, o.moves, o.owner, o.name, o.prototype, o.model);
    if (!o.moves) {
        a(o.flags, o.position, o.rotation);
    }
}
} // namespace wire

namespace {

using sim::ObjectState;
using sim::Snapshot;
using wire::Reader;
using wire::Writer;

// --- Lists keyed by an id ------------------------------------------------------------

enum : std::uint8_t { kUnchanged = 0, kAll = 1, kChanges = 2 };

template <class T, class Key> bool sorted_strictly(const std::vector<T>& v, Key key) {
    for (std::size_t i = 1; i < v.size(); ++i) {
        if (!(key(v[i - 1]) < key(v[i]))) {
            return false;
        }
    }
    return true;
}

// `same(a, b)`: two entries with one key need not be sent again. `put(item, old)` writes a changed
// entry; `old` is the base's with its key, or nullptr.
template <class T, class Key, class Same, class Put>
void write_keyed(Writer& w, const std::vector<T>* base, const std::vector<T>& next, Key key, Same same, Put put) {
    if (base && base->size() == next.size() && std::equal(next.begin(), next.end(), base->begin(), same)) {
        w.u8(kUnchanged);
        return;
    }
    if (!base || !sorted_strictly(*base, key) || !sorted_strictly(next, key)) {
        w.u8(kAll);
        w(next);
        return;
    }
    using K = std::remove_cvref_t<decltype(key(next.front()))>;
    std::vector<K> removed;
    std::vector<std::pair<const T*, const T*>> changed;
    std::size_t b = 0;
    for (const T& item : next) {
        while (b < base->size() && key((*base)[b]) < key(item)) {
            removed.push_back(key((*base)[b++]));
        }
        if (b < base->size() && !(key(item) < key((*base)[b]))) {
            if (!same(item, (*base)[b])) {
                changed.push_back({&item, &(*base)[b]});
            }
            ++b;
        } else {
            changed.push_back({&item, nullptr});
        }
    }
    for (; b < base->size(); ++b) {
        removed.push_back(key((*base)[b]));
    }
    w.u8(kChanges);
    w(removed);
    w.varint(changed.size());
    for (const auto& [item, old] : changed) {
        put(*item, old);
    }
}
template <class T, class Key, class Same>
void write_keyed(Writer& w, const std::vector<T>* base, const std::vector<T>& next, Key key, Same same) {
    write_keyed(w, base, next, key, same, [&](const T& item, const T*) { w(item); });
}

// Applies what write_keyed wrote to `list`, which holds the base. `touched` gets the
// keys that are new, different or gone. `get(changed)` reads the changed entries.
template <class T, class Key, class Touched, class Get>
void read_keyed_mode(Reader& r, std::vector<T>& list, Key key, Touched touched, std::uint8_t mode, Get get) {
    switch (mode) {
    case kUnchanged:
        return;
    case kAll:
        for (const T& item : list) {
            touched(key(item));
        }
        r(list);
        for (const T& item : list) {
            touched(key(item));
        }
        return;
    case kChanges: {
        using K = std::remove_cvref_t<decltype(key(std::declval<const T&>()))>;
        std::vector<K> removed;
        std::vector<T> changed;
        r(removed);
        get(changed);
        if (!r.ok()) {
            return;
        }
        if (!std::is_sorted(removed.begin(), removed.end()) || !sorted_strictly(changed, key)) {
            r.fail("changes out of order");
            return;
        }
        std::vector<T> out;
        out.reserve(list.size() + changed.size());
        std::size_t c = 0;
        for (T& old : list) {
            while (c < changed.size() && key(changed[c]) < key(old)) {
                touched(key(changed[c]));
                out.push_back(std::move(changed[c++]));
            }
            if (c < changed.size() && !(key(old) < key(changed[c]))) {
                touched(key(changed[c]));
                out.push_back(std::move(changed[c++]));
            } else if (std::binary_search(removed.begin(), removed.end(), key(old))) {
                touched(key(old));
            } else {
                out.push_back(std::move(old));
            }
        }
        for (; c < changed.size(); ++c) {
            touched(key(changed[c]));
            out.push_back(std::move(changed[c]));
        }
        list = std::move(out);
        return;
    }
    default:
        r.fail("unknown list mode");
    }
}

template <class T, class Key, class Touched>
void read_keyed_mode(Reader& r, std::vector<T>& list, Key key, Touched touched, std::uint8_t mode) {
    read_keyed_mode(r, list, key, touched, mode, [&](std::vector<T>& changed) { r(changed); });
}

template <class T, class Key, class Touched>
void read_keyed(Reader& r, std::vector<T>& list, Key key, Touched touched) {
    read_keyed_mode(r, list, key, touched, r.u8());
}

// Unchanged lists keep their previous backing storage, including all strings and paths.
template <class T, class Key> void read_shared_list(Reader& r, sim::SnapshotList<T>& list, Key key) {
    const auto mode = r.u8();
    if (mode == kUnchanged) return;
    auto& entries = mode == kAll ? list.refill() : list.write();
    read_keyed_mode(r, entries, key, [](const auto&) {}, mode);
}

// --- Hoses ---------------------------------------------------------------------------

// A hose may have hundreds of points of which only the last ones move: what stands between the
// beginning and the end that are as in the base.
template <class T> void write_middle(Writer& w, const std::vector<T>& base, const std::vector<T>& next) {
    const std::size_t most = std::min(base.size(), next.size());
    std::size_t head = 0, tail = 0;
    while (head < most && base[head] == next[head]) ++head;
    while (tail < most - head && base[base.size() - 1 - tail] == next[next.size() - 1 - tail]) ++tail;
    w.varint(head);
    w.varint(tail);
    w(std::vector<T>(next.begin() + static_cast<std::ptrdiff_t>(head),
                     next.end() - static_cast<std::ptrdiff_t>(tail)));
}
template <class T> void read_middle(Reader& r, const std::vector<T>& base, std::vector<T>& out) {
    const std::uint64_t head = r.varint(), tail = r.varint();
    std::vector<T> middle;
    r(middle);
    if (!r.ok()) return;
    if (head > base.size() || tail > base.size() - head) {
        r.fail("hose without its base");
        return;
    }
    out.assign(base.begin(), base.begin() + static_cast<std::ptrdiff_t>(head));
    out.insert(out.end(), middle.begin(), middle.end());
    out.insert(out.end(), base.end() - static_cast<std::ptrdiff_t>(tail), base.end());
}
template <class A> void hose_head(A& a, Snapshot::HoseLine& h) {
    a(h.holder, h.source, h.connector, h.from, h.to, h.in_hand, h.size, h.color, h.version);
}

void write_hoses(Writer& w, const std::vector<Snapshot::HoseLine>* base,
                 const std::vector<Snapshot::HoseLine>& next) {
    using Line = Snapshot::HoseLine;
    write_keyed(
        w, base, next, [](const Line& v) { return v.id; }, [](const Line& a, const Line& b) { return a.same(b); },
        [&](const Line& item, const Line* old) {
            static const Line nothing;
            const Line& was = old ? *old : nothing;
            w(item.id);
            hose_head(w, const_cast<Line&>(item)); // lists members for writing and reading alike
            const bool laid = !old || item.version != old->version;
            w(laid);
            if (laid) {
                w(item.look);
                write_middle(w, was.path, item.path);
                write_middle(w, was.segments, item.segments);
            }
        });
}

void read_hoses(Reader& r, sim::SnapshotList<Snapshot::HoseLine>& list) {
    using Line = Snapshot::HoseLine;
    const auto mode = r.u8();
    if (mode == kUnchanged) return;
    auto& entries = mode == kAll ? list.refill() : list.write();
    read_keyed_mode(
        r, entries, [](const Line& v) { return v.id; }, [](const auto&) {}, mode, [&](std::vector<Line>& changed) {
            static const Line nothing;
            const std::size_t n = r.count();
            for (std::size_t i = 0; i < n && r.ok(); ++i) {
                Line line;
                r(line.id);
                const auto at = std::ranges::lower_bound(entries, line.id, {}, &Line::id);
                const Line& was = at != entries.end() && at->id == line.id ? *at : nothing;
                hose_head(r, line);
                bool laid = false;
                r(laid);
                if (laid) {
                    r(line.look);
                    read_middle(r, was.path, line.path);
                    read_middle(r, was.segments, line.segments);
                } else {
                    line.look = was.look;
                    line.path = was.path;
                    line.segments = was.segments;
                }
                changed.push_back(std::move(line));
            }
        });
}

// A list sent whole whenever anything in it changed.
template <class T> void write_if_changed(Writer& w, const T* base, const T& next) {
    const bool changed = !base || !(*base == next);
    w(changed);
    if (changed) {
        w(next);
    }
}
template <class T> void read_if_changed(Reader& r, T& value) {
    bool changed = false;
    r(changed);
    if (changed) {
        r(value);
    }
}

// --- Script data -------------------------------------------------------------------

using DataKey = std::pair<std::pair<std::uint8_t, std::uint32_t>, std::uint32_t>; // scope, id, key
DataKey data_key(const sim::DataEntry& e) {
    return {{static_cast<std::uint8_t>(e.owner.scope), e.owner.id}, e.key};
}

// The key names (whole when changed) and the values, by owner and key. The server's view is
// the same object while nothing changed (DataStore::view), so this costs nothing then.
void write_data(Writer& w, const sim::DataView* base, const sim::DataView* next) {
    static const sim::DataView kNone;
    const sim::DataView& was = base ? *base : kNone;
    const sim::DataView& now = next ? *next : kNone;
    const bool changed = base != next && !(was == now);
    w(changed);
    if (!changed) {
        return;
    }
    write_if_changed(w, &was.keys, now.keys);
    write_keyed(w, &was.entries, now.entries, data_key,
                [](const sim::DataEntry& a, const sim::DataEntry& b) { return a == b; });
}

void read_data(Reader& r, std::shared_ptr<const sim::DataView>& data) {
    bool changed = false;
    r(changed);
    if (!changed || !r.ok()) {
        return;
    }
    auto made = std::make_shared<sim::DataView>(data ? *data : sim::DataView{});
    read_if_changed(r, made->keys);
    read_keyed(r, made->entries, data_key, [](const auto&) {});
    for (const sim::DataEntry& e : made->entries) {
        if (e.key == 0 || e.key > made->keys.size()) {
            r.fail("unknown data key");
            return;
        }
    }
    data = std::move(made);
}

// --- Tags ----------------------------------------------------------------------------

using TagKey = std::pair<std::uint32_t, std::uint32_t>; // object, tag
TagKey tag_key(const sim::TagEntry& e) {
    return {e.object.value, e.tag};
}

// The (object, tag) pairs; the names are the script data's, sent with it.
void write_tags(Writer& w, const sim::TagView* base, const sim::TagView* next) {
    static const sim::TagView kNone;
    const sim::TagView& was = base ? *base : kNone;
    const sim::TagView& now = next ? *next : kNone;
    const bool changed = base != next && !(was == now);
    w(changed);
    if (!changed) {
        return;
    }
    write_keyed(w, &was.entries, now.entries, tag_key,
                [](const sim::TagEntry& a, const sim::TagEntry& b) { return a == b; });
}

// After read_data: every tag must have a name.
void read_tags(Reader& r, const sim::DataView* data, std::shared_ptr<const sim::TagView>& tags) {
    bool changed = false;
    r(changed);
    if (!changed || !r.ok()) {
        return;
    }
    auto made = std::make_shared<sim::TagView>(tags ? *tags : sim::TagView{});
    read_keyed(r, made->entries, tag_key, [](const auto&) {});
    const std::size_t names = data ? data->keys.size() : 0;
    for (const sim::TagEntry& e : made->entries) {
        if (e.tag == 0 || e.tag > names) {
            r.fail("unknown tag");
            return;
        }
    }
    tags = std::move(made);
}

// The first script timers, for the debug HUD (clients run none).
std::uint32_t timer_key(const sim::TimerEntry& e) {
    return e.id;
}

void write_timers(Writer& w, const sim::TimerView* base, const sim::TimerView* next) {
    static const sim::TimerView kNone;
    const sim::TimerView& was = base ? *base : kNone;
    const sim::TimerView& now = next ? *next : kNone;
    const bool changed = base != next && !(was == now);
    w(changed);
    if (!changed) {
        return;
    }
    w(now.total, now.tick_seconds);
    write_keyed(w, &was.entries, now.entries, timer_key,
                [](const sim::TimerEntry& a, const sim::TimerEntry& b) { return a == b; });
}

void read_timers(Reader& r, std::shared_ptr<const sim::TimerView>& timers) {
    bool changed = false;
    r(changed);
    if (!changed || !r.ok()) {
        return;
    }
    auto made = std::make_shared<sim::TimerView>(timers ? *timers : sim::TimerView{});
    r(made->total, made->tick_seconds);
    read_keyed(r, made->entries, timer_key, [](const auto&) {});
    if (r.ok()) {
        timers = std::move(made);
    }
}

// Script event subscriptions and recent events, for the debug HUD (clients run none).
std::uint32_t event_sub_key(const sim::EventSubEntry& e) {
    return e.id;
}

void write_script_events(Writer& w, const sim::EventView* base, const sim::EventView* next) {
    static const sim::EventView kNone;
    const sim::EventView& was = base ? *base : kNone;
    const sim::EventView& now = next ? *next : kNone;
    const bool changed = base != next && !(was == now);
    w(changed);
    if (!changed) {
        return;
    }
    w(now.total_subscriptions, now.recent);
    write_keyed(w, &was.subscriptions, now.subscriptions, event_sub_key,
                [](const sim::EventSubEntry& a, const sim::EventSubEntry& b) { return a == b; });
}

void read_script_events(Reader& r, std::shared_ptr<const sim::EventView>& events) {
    bool changed = false;
    r(changed);
    if (!changed || !r.ok()) {
        return;
    }
    auto made = std::make_shared<sim::EventView>(events ? *events : sim::EventView{});
    r(made->total_subscriptions, made->recent);
    read_keyed(r, made->subscriptions, event_sub_key, [](const auto&) {});
    if (r.ok()) {
        events = std::move(made);
    }
}

// --- Weather -------------------------------------------------------------------------

// The ground's wetness and snow (sim::WeatherGrids): one byte per cell. They change slowly and over
// the whole map at once while it rains, so a grid goes as the difference from the one the client has
// (cell by cell, modulo 256), written as runs of equal differences: rain building up everywhere is a
// few runs, a splash of hose water a few more. Another shape than the client's: from zeros.
constexpr std::uint32_t kMaxWeatherSide = 4096;
constexpr std::uint64_t kMaxWeatherCells = 1u << 20;

void write_grid_delta(Writer& w, const std::vector<std::uint8_t>& base, const std::vector<std::uint8_t>& next) {
    const bool same = base.size() == next.size();
    const auto diff = [&](std::size_t i) {
        return static_cast<std::uint8_t>(next[i] - (same ? base[i] : std::uint8_t{0}));
    };
    std::size_t i = 0;
    while (i < next.size()) {
        const std::uint8_t d = diff(i);
        std::size_t j = i + 1;
        while (j < next.size() && diff(j) == d) {
            ++j;
        }
        w.u8(d);
        w.varint(j - i);
        i = j;
    }
}

void read_grid_delta(Reader& r, const std::vector<std::uint8_t>& base, std::size_t cells,
                     std::vector<std::uint8_t>& out) {
    const bool same = base.size() == cells;
    out.assign(cells, 0);
    std::size_t i = 0;
    while (i < cells && r.ok()) {
        const std::uint8_t d = r.u8();
        const std::uint64_t run = r.varint();
        if (!r.ok()) {
            return;
        }
        if (run == 0 || run > cells - i) {
            r.fail("weather grid run");
            return;
        }
        for (std::size_t k = i; k < i + run; ++k) {
            out[k] = static_cast<std::uint8_t>((same ? base[k] : std::uint8_t{0}) + d);
        }
        i += static_cast<std::size_t>(run);
    }
}

void write_weather_grids(Writer& w, const sim::WeatherGrids* base, const sim::WeatherGrids* next) {
    static const sim::WeatherGrids kNone;
    const sim::WeatherGrids& was = base ? *base : kNone;
    const sim::WeatherGrids& now = next ? *next : kNone;
    const bool changed = base != next && !(was == now);
    w(changed);
    if (!changed) {
        return;
    }
    w(now.width, now.height, now.cell, now.origin_x, now.origin_y);
    write_grid_delta(w, was.wet, now.wet);
    write_grid_delta(w, was.snow, now.snow);
}

void read_weather_grids(Reader& r, std::shared_ptr<const sim::WeatherGrids>& grids) {
    bool changed = false;
    r(changed);
    if (!changed || !r.ok()) {
        return;
    }
    static const sim::WeatherGrids kNone;
    const sim::WeatherGrids& was = grids ? *grids : kNone;
    auto made = std::make_shared<sim::WeatherGrids>();
    r(made->width, made->height, made->cell, made->origin_x, made->origin_y);
    if (!r.ok()) {
        return;
    }
    const std::uint64_t cells = std::uint64_t{made->width} * made->height;
    if (made->width > kMaxWeatherSide || made->height > kMaxWeatherSide || cells > kMaxWeatherCells ||
        (cells > 0 && !(made->cell > 0.0f && std::isfinite(made->cell) && std::isfinite(made->origin_x) &&
                        std::isfinite(made->origin_y)))) {
        r.fail("weather grid shape");
        return;
    }
    read_grid_delta(r, was.wet, static_cast<std::size_t>(cells), made->wet);
    read_grid_delta(r, was.snow, static_cast<std::size_t>(cells), made->snow);
    if (r.ok()) {
        grids = std::move(made);
    }
}

// --- Script interface ----------------------------------------------------------------

std::uint32_t widget_key(const model::Widget& w) {
    return w.id;
}

// The elements the player sees, by id (they change seldom; the server keeps the same view
// object while they do not).
void write_script_ui(Writer& w, const model::ScriptUiView* base, const model::ScriptUiView* next) {
    static const model::ScriptUiView kNone;
    const model::ScriptUiView& was = base ? *base : kNone;
    const model::ScriptUiView& now = next ? *next : kNone;
    write_keyed(w, &was.widgets, now.widgets, widget_key,
                [](const model::Widget& a, const model::Widget& b) { return a == b; });
    w(now.keys); // few, and they change seldom
    const auto same = [](const auto& a, const auto& b) { return a == b; };
    const auto id = [](const auto& x) { return x.id; };
    write_keyed(w, &was.rows, now.rows, id, same); // only the changed rows
    write_keyed(w, &was.notes, now.notes, id, same);
}

void read_script_ui(Reader& r, std::shared_ptr<const model::ScriptUiView>& ui) {
    auto made = std::make_shared<model::ScriptUiView>(ui ? *ui : model::ScriptUiView{});
    read_keyed(r, made->widgets, widget_key, [](const auto&) {});
    r(made->keys);
    const auto id = [](const auto& x) { return x.id; };
    read_keyed(r, made->rows, id, [](const auto&) {});
    read_keyed(r, made->notes, id, [](const auto&) {});
    if (made->keys.size() > model::kMaxKeyBindings) {
        r.fail("too many key bindings");
    }
    // Parents come before their children (their ids are smaller); nothing else is drawn.
    for (std::size_t i = 0; i < made->widgets.size() && r.ok(); ++i) {
        const model::Widget& w = made->widgets[i];
        if (w.id == 0 || w.parent >= w.id) {
            r.fail("interface elements out of order");
        }
    }
    if (r.ok()) {
        ui = std::move(made);
    }
}

// --- Movers ------------------------------------------------------------------------

enum : std::uint16_t {
    kFlags = 1u << 0,
    kPosition = 1u << 1,
    kHeading = 1u << 2,
    kSpeed = 1u << 3,
    kHealth = 1u << 4,
    kPatient = 1u << 5,
    kEquipment = 1u << 6,
    kAnimation = 1u << 7,
    kHandModel = 1u << 8,
    kAction = 1u << 9,
    kRotation = 1u << 10,
    kRotationFromHeading = 1u << 11, // upright: nothing to send but the heading
    kStruggle = 1u << 12,            // struggle and partner (arrests, fist fights)
    kSustained = 1u << 13,
    kPose = 1u << 14, // 12 and 13: kStruggle, kSustained (police arrest and fight work)
    kVehicleType = 1u << 15,
};

// An object nothing is known about yet.
ObjectState unknown_state(sim::ObjectId id) {
    ObjectState s;
    s.id = id;
    return s;
}

std::uint16_t changes(const ObjectState& was, const ObjectState& now) {
    std::uint16_t mask = 0;
    if (was.flags != now.flags)
        mask |= kFlags;
    if (!(was.position == now.position))
        mask |= kPosition;
    if (was.heading != now.heading)
        mask |= kHeading;
    if (was.speed != now.speed)
        mask |= kSpeed;
    if (was.health != now.health)
        mask |= kHealth;
    if (was.patient != now.patient)
        mask |= kPatient;
    if (was.equipment != now.equipment)
        mask |= kEquipment;
    if (was.animation != now.animation)
        mask |= kAnimation;
    if (was.hand_model != now.hand_model)
        mask |= kHandModel;
    if (was.action != now.action)
        mask |= kAction;
    if (was.struggle != now.struggle || was.partner != now.partner)
        mask |= kStruggle;
    if (was.sustained != now.sustained)
        mask |= kSustained;
    if (!(was.pose == now.pose))
        mask |= kPose;
    if (was.vehicle_type != now.vehicle_type)
        mask |= kVehicleType;
    if (!(was.rotation == now.rotation)) {
        const bool upright = (now.flags & sim::kUpright) != 0 && now.rotation == sim::rotation_z(now.heading);
        mask |= upright ? kRotationFromHeading : kRotation;
    }
    return mask;
}

template <class A> void movers_fields(A& a, std::uint16_t mask, ObjectState& s) {
    if (mask & kFlags)
        a(s.flags);
    if (mask & kPosition)
        a(s.position);
    if (mask & kHeading)
        a(s.heading);
    if (mask & kSpeed)
        a(s.speed);
    if (mask & kHealth)
        a(s.health);
    if (mask & kPatient)
        a(s.patient);
    if (mask & kEquipment)
        a(s.equipment);
    if (mask & kAnimation)
        a(s.animation);
    if (mask & kHandModel)
        a(s.hand_model);
    if (mask & kAction)
        a(s.action);
    if (mask & kStruggle) {
        a(s.struggle);
        a(s.partner);
    }
    if (mask & kSustained)
        a(s.sustained);
    if (mask & kRotation)
        a(s.rotation);
    if (mask & kPose)
        a(s.pose);
    if (mask & kVehicleType)
        a(s.vehicle_type);
}

void write_movers(Writer& w, const std::vector<ObjectState>* base, const std::vector<ObjectState>& next) {
    static const std::vector<ObjectState> kNone;
    const std::vector<ObjectState>& was = base ? *base : kNone;
    std::vector<sim::ObjectId> removed;
    struct Change {
        const ObjectState* state;
        std::uint16_t mask;
    };
    std::vector<Change> changed;
    std::size_t b = 0;
    for (const ObjectState& s : next) {
        while (b < was.size() && was[b].id < s.id) {
            removed.push_back(was[b++].id);
        }
        const bool known = b < was.size() && was[b].id == s.id;
        const std::uint16_t mask = changes(known ? was[b] : unknown_state(s.id), s);
        if (!known || mask != 0) {
            changed.push_back({&s, mask});
        }
        b += known ? 1 : 0;
    }
    for (; b < was.size(); ++b) {
        removed.push_back(was[b].id);
    }
    w(removed);
    w.varint(changed.size());
    std::uint32_t last = 0;
    for (const Change& c : changed) {
        w.varint(c.state->id.value - last); // ascending: mostly one byte
        last = c.state->id.value;
        w.varint(c.mask);
        movers_fields(w, c.mask, const_cast<ObjectState&>(*c.state));
    }
}

void read_movers(Reader& r, const std::vector<ObjectState>& list, std::vector<ObjectState>& out) {
    std::vector<sim::ObjectId> removed;
    r(removed);
    const std::size_t count = r.count();
    if (!std::is_sorted(removed.begin(), removed.end())) {
        r.fail("removed objects out of order");
        return;
    }
    out.clear();
    out.reserve(list.size() + 8);
    std::size_t b = 0;
    // What stays of the base before `id`.
    const auto keep_until = [&](std::uint64_t id) {
        for (; b < list.size() && list[b].id.value < id; ++b) {
            if (!std::binary_search(removed.begin(), removed.end(), list[b].id)) {
                out.push_back(list[b]);
            }
        }
    };
    std::uint32_t id = 0;
    for (std::size_t i = 0; i < count && r.ok(); ++i) {
        const std::uint64_t step = r.varint();
        if (step == 0 || step > 0xffffffffu - id) {
            r.fail("object ids out of order");
            return;
        }
        id += static_cast<std::uint32_t>(step);
        const auto fields = r.varint();
        if (fields > 0xffffu) {
            r.fail("unknown object fields");
            return;
        }
        const auto mask = static_cast<std::uint16_t>(fields);
        keep_until(id);
        ObjectState s = unknown_state(sim::ObjectId{id});
        if (b < list.size() && list[b].id.value == id) {
            s = list[b++];
        }
        movers_fields(r, mask, s);
        if (mask & kRotationFromHeading) {
            s.rotation = sim::rotation_z(s.heading);
        }
        out.push_back(s);
    }
    keep_until(1ull << 32);
}

// --- What differs between players ----------------------------------------------------

enum : std::uint16_t {
    kGroups = 1u << 0,
    kSelected = 1u << 1,
    kCamera = 1u << 2,
    kMessages = 1u << 3,
    kWatchedObject = 1u << 4,
    kRoute = 1u << 5,
    kWatchedFires = 1u << 6,
    kDoses = 1u << 7,
    kNavigator = 1u << 8,
    kFireParams = 1u << 9, // present in this snapshot
    kScriptCamera = 1u << 10, // what scripts asked of this player's camera
    kScriptUi = 1u << 11,
    kInterfaceParts = 1u << 12, // what scripts show of the new interface
    kKnownPlayerFields = (1u << 13) - 1,
};

} // namespace

namespace wire {
template <class A> void fields(A& a, sim::ScreenClip& clip) {
    a(clip.texture, clip.path, clip.loop, clip.request);
}
template <class A> void fields(A& a, sim::NavigatorState& n) {
    a(n.hidden, n.radar_hidden, n.infobar_hidden, n.disabled, n.open_requests, n.fire_enabled, n.ambulance_enabled, n.fire_blink,
      n.ambulance_blink, n.objectives_blink, n.open_close_blink, n.blinking_vehicles, n.window_open,
      n.fire_window_open, n.selected_vehicle, n.interface_hidden, n.cursor_hidden, n.ambulance_window_open,
      n.screens,
      n.notice, n.instruction, n.notice_id, n.notice_ok, n.instruction_id, n.action_hidden, n.objectives_locked,
      n.keep_open, n.send_blink, n.target_blink, n.blink_enabled, n.action_name, n.equipment_name,
      n.crew_name, n.mission_text, n.action_index, n.equipment_index, n.objectives_request, n.close_browsers,
      n.open_info, n.open_radar, n.show_objectives, n.objectives_open, n.equipment_open, n.targeting, n.crew_count,
      n.browser_hidden, n.browser_disabled, n.radar_disabled, n.info_disabled, n.show_after_order,
      n.browser_autohide, n.tutorial, n.ticker_open, n.ticker_speed, n.radar_texture, n.show_tips,
      n.exit_unlocked, n.mouse_requested, n.overlay, n.menu_requests, n.unlocked_buttons, n.popup_command);
}
} // namespace wire

namespace {

WorldObject object_at(const sim::World& world, std::uint32_t slot) {
    WorldObject o;
    o.id = world.id(slot);
    o.kind = world.kind(slot);
    o.moves = world.mover_index(slot) != sim::World::kNoSlot;
    o.owner = world.owner(slot);
    if (!o.moves) {
        o.flags = world.flags(slot);
        o.position = world.position(slot);
        o.rotation = world.rotation(slot);
    }
    o.name = world.name(slot);
    o.prototype = world.prototype(slot);
    o.model = world.model(slot);
    return o;
}

} // namespace

std::shared_ptr<const ObjectList> ObjectTable::update(const sim::World& world) {
    const auto revision = world.static_revision();
    if (revision == current_.revision) {
        return current_.list;
    }
    if (!spare_.list || spare_.list.use_count() != 1) {
        spare_ = {std::make_shared<ObjectList>(), 0};
    }
    ObjectList& list = *spare_.list;
    bool changed = false;
    if (world.static_changes_since(spare_.revision, changes_)) {
        // This covers both the missed tick and the current one. Repeated edits to
        // the same id need just one lookup, including objects created then removed.
        std::sort(changes_.begin(), changes_.end());
        changes_.erase(std::unique(changes_.begin(), changes_.end()), changes_.end());
        for (const auto id : changes_) {
            const auto slot = world.slot(id);
            const auto at = std::ranges::lower_bound(list, id, {}, &WorldObject::id);
            const bool exists = at != list.end() && at->id == id;
            if (slot == sim::World::kNoSlot) {
                if (exists) {
                    list.erase(at);
                }
            } else if (exists) {
                *at = object_at(world, slot);
            } else {
                list.insert(at, object_at(world, slot));
            }
        }
        // Keep the published pointer on a net zero change, without comparing the
        // entire table. Only journaled ids can differ from either prior version.
        for (const auto id : changes_) {
            const auto old = std::ranges::lower_bound(*current_.list, id, {}, &WorldObject::id);
            const auto now = std::ranges::lower_bound(list, id, {}, &WorldObject::id);
            const bool had = old != current_.list->end() && old->id == id;
            const bool has = now != list.end() && now->id == id;
            if (had != has || (had && *old != *now)) {
                changed = true;
                break;
            }
        }
    } else {
        list.clear();
        list.reserve(world.size());
        for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
            list.push_back(object_at(world, slot));
        }
        std::ranges::sort(list, {}, &WorldObject::id);
        changed = !current_.list || list != *current_.list;
    }
    spare_.revision = revision;
    if (changed) {
        std::swap(current_, spare_);
    } else {
        current_.revision = revision;
    }
    return current_.list;
}

void write_shared(const SharedState* base, const SharedState& next, Bytes& out) {
    Writer w(out);
    const Snapshot& s = next.snapshot;
    const Snapshot* was = base ? &base->snapshot : nullptr;
    w(s.tick, s.time, s.time_of_day, s.night, s.game_speed, s.money, s.traffic_enabled, s.camera_min_z,
      s.camera_max_z, s.kind_counts, s.wind_direction, s.wind_speed, s.fire_stats,
      s.event_frequency_factor, s.freeplay, s.freeplay_score, s.freeplay_over);

    const bool objects_changed = !base || base->objects != next.objects;
    w(objects_changed);
    if (objects_changed) {
        write_keyed(
            w, base ? base->objects.get() : nullptr, *next.objects, [](const WorldObject& o) { return o.id; },
            [](const WorldObject& a, const WorldObject& b) { return a == b; });
    }
    write_movers(w, was ? &was->objects : nullptr, s.objects);
    w(s.events);

    static const std::vector<std::string> kNoNames;
    const std::vector<std::string>& names = s.animation_names ? *s.animation_names : kNoNames;
    write_if_changed(w, was && was->animation_names ? was->animation_names.get() : nullptr, names);
    write_data(w, was ? was->data.get() : nullptr, s.data.get());
    write_tags(w, was ? was->tags.get() : nullptr, s.tags.get());
    write_timers(w, was ? was->timers.get() : nullptr, s.timers.get());
    write_script_events(w, was ? was->script_events.get() : nullptr, s.script_events.get());

    const auto equal = [](const auto& a, const auto& b) { return a == b; };
    write_keyed(w, was ? &was->spawned.read() : nullptr, s.spawned.read(), [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->lights.read() : nullptr, s.lights.read(), [](const auto& v) { return v.id; }, equal);
    write_keyed(
        w, was ? &was->searchlights : nullptr, s.searchlights, [](const auto& v) { return v.id; }, equal);
    write_keyed(
        w, was ? &was->fire_emitters : nullptr, s.fire_emitters, [](const auto& v) { return v.fire; }, equal);
    write_keyed(
        w, was ? &was->burn_amounts : nullptr, s.burn_amounts, [](const auto& v) { return v.object; }, equal);
    write_keyed(
        w, was ? &was->ignition_progress : nullptr, s.ignition_progress, [](const auto& v) { return v.fire; },
        equal);
    write_keyed(w, was ? &was->water_tanks : nullptr, s.water_tanks, [](const auto& v) { return v.vehicle.value; }, equal);
    write_hoses(w, was ? &was->hoses.read() : nullptr, s.hoses.read());
    write_keyed(w, was ? &was->sounds : nullptr, s.sounds, [](const auto& v) { return v.id; }, equal);
    // An event with a number never changes.
    write_keyed(
        w, was ? &was->recent_fire_events : nullptr, s.recent_fire_events,
        [](const auto& v) { return v.seq; }, [](const auto& a, const auto& b) { return a.seq == b.seq; });
    write_if_changed(w, was ? &was->agent_jets : nullptr, s.agent_jets);
    write_keyed(w, was ? &was->freeplay_events : nullptr, s.freeplay_events,
                [](const auto& v) { return v.id; }, equal);
    write_if_changed(w, was ? &was->mission_objectives : nullptr, s.mission_objectives);
    w(s.mission_countdown);
    write_if_changed(w, was ? &was->mission : nullptr, s.mission);
    write_if_changed(w, was ? &was->weather : nullptr, s.weather);
    write_if_changed(w, was ? &was->weather_now : nullptr, s.weather_now);
    write_if_changed(w, was ? &was->weather_target : nullptr, s.weather_target);
    write_weather_grids(w, was ? was->weather_grids.get() : nullptr, s.weather_grids.get());
    write_keyed(w, was ? &was->vehicle_snow : nullptr, s.vehicle_snow, [](const auto& v) { return v.id; }, equal);
    write_if_changed(w, was ? &was->look_overrides : nullptr, s.look_overrides);
    write_keyed(w, was ? &was->effects : nullptr, s.effects, [](const auto& v) { return v.id; }, equal);
    write_keyed(
        w, was ? &was->recent_combat_events : nullptr, s.recent_combat_events,
        [](const auto& v) { return v.seq; }, [](const auto& a, const auto& b) { return a.seq == b.seq; });
    write_keyed(w, was ? &was->blood : nullptr, s.blood, [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->contaminated : nullptr, s.contaminated, [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->decontaminating : nullptr, s.decontaminating,
                [](const auto& v) { return v.vehicle; }, equal);
    write_keyed(w, was ? &was->particle_switches : nullptr, s.particle_switches,
                [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->vehicle_dents : nullptr, s.vehicle_dents, [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->vehicle_parts : nullptr, s.vehicle_parts, [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->scene_actors : nullptr, s.scene_actors, [](const auto& v) { return v.id; }, equal);
    write_keyed(w, was ? &was->child_states.read() : nullptr, s.child_states.read(), [](const auto& v) { return v.id; },
                equal);
    write_if_changed(w, was ? &was->inactive_liquids : nullptr, s.inactive_liquids);
    write_if_changed(w, was ? &was->script_audio : nullptr, s.script_audio);
    // Mod settings: whole when one changed (they change seldom).
    static const model::ConfigList kNoSettings;
    const model::ConfigList& config = s.config ? *s.config : kNoSettings;
    write_if_changed(w, was ? (was->config ? was->config.get() : &kNoSettings) : nullptr, config);
    // The callout list: whole when a call changed.
    static const sim::CalloutList kNoCalls;
    const sim::CalloutList& calls = s.callouts ? *s.callouts : kNoCalls;
    write_if_changed(w, was ? (was->callouts ? was->callouts.get() : &kNoCalls) : nullptr, calls);
    // The free play's tasks: whole when one changed (a task begins or ends).
    static const sim::FreeplayTaskList kNoTasks;
    const sim::FreeplayTaskList& tasks = s.freeplay_tasks ? *s.freeplay_tasks : kNoTasks;
    write_if_changed(w, was ? (was->freeplay_tasks ? was->freeplay_tasks.get() : &kNoTasks) : nullptr, tasks);
    // Free play's fleet: whole when it changed (a purchase, a vehicle sent in or gone).
    static const sim::Fleet kNoFleet;
    const sim::Fleet& fleet = s.fleet ? *s.fleet : kNoFleet;
    write_if_changed(w, was ? (was->fleet ? was->fleet.get() : &kNoFleet) : nullptr, fleet);
}

void write_player(const Snapshot* base, const sim::NavigatorState* base_navigator, const Snapshot& next,
                  const sim::NavigatorState& navigator, Bytes& out) {
    Writer w(out);
    std::uint16_t mask = 0;
    if (!base || base->groups != next.groups)
        mask |= kGroups;
    if (!base || base->selected != next.selected)
        mask |= kSelected;
    if (!base || base->camera_jump != next.camera_jump || !(base->camera_jump_eye == next.camera_jump_eye))
        mask |= kCamera;
    if (!base || base->messages != next.messages)
        mask |= kMessages;
    if (!base || base->watched != next.watched)
        mask |= kWatchedObject;
    if (!base || base->watched_route != next.watched_route)
        mask |= kRoute;
    if (!base || base->watched_fires != next.watched_fires)
        mask |= kWatchedFires;
    if (!base || base->watched_heat_dose != next.watched_heat_dose ||
        base->watched_smoke_fed != next.watched_smoke_fed)
        mask |= kDoses;
    if (!base_navigator || !(*base_navigator == navigator))
        mask |= kNavigator;
    if (next.fire_params)
        mask |= kFireParams;
    if (!base || !(base->script_camera == next.script_camera))
        mask |= kScriptCamera;
    const bool ui_changed = !base || (base->script_ui != next.script_ui &&
                                      !(base->script_ui && next.script_ui && *base->script_ui == *next.script_ui));
    if (ui_changed)
        mask |= kScriptUi;
    if (!base || !(base->interface_parts == next.interface_parts))
        mask |= kInterfaceParts;
    w.varint(mask);
    if (mask & kGroups)
        w(next.groups);
    if (mask & kSelected)
        w(next.selected);
    if (mask & kCamera)
        w(next.camera_jump, next.camera_jump_eye);
    if (mask & kMessages)
        w(next.messages);
    if (mask & kWatchedObject)
        w(next.watched);
    if (mask & kRoute)
        w(next.watched_route);
    if (mask & kWatchedFires)
        w(next.watched_fires);
    if (mask & kDoses)
        w(next.watched_heat_dose, next.watched_smoke_fed);
    if (mask & kNavigator)
        w(navigator);
    if (mask & kFireParams)
        w(next.fire_params->write_text());
    if (mask & kScriptCamera)
        w(next.script_camera);
    if (mask & kScriptUi)
        write_script_ui(w, base ? base->script_ui.get() : nullptr, next.script_ui.get());
    if (mask & kInterfaceParts)
        w(next.interface_parts);
}

Result<void> read_state(ByteView payload, bool full, SharedState& state, sim::NavigatorState& navigator,
                        std::vector<sim::ObjectId>* changed, const Snapshot* base) {
    ByteReader in(payload);
    Reader r(in);
    Snapshot& s = state.snapshot;
    const std::shared_ptr<const ObjectList> old_objects = state.objects;
    if (full) {
        s = Snapshot{};
        state.objects = std::make_shared<const ObjectList>();
        navigator = {};
        base = nullptr;
    } else if (base && base != &s) {
        static_cast<sim::SnapshotBase&>(s) = *base;
    }
    const auto touched = [changed](sim::ObjectId id) {
        if (changed) {
            changed->push_back(id);
        }
    };
    if (full) {
        for (const WorldObject& o : *old_objects) {
            touched(o.id);
        }
    }

    r(s.tick, s.time, s.time_of_day, s.night, s.game_speed, s.money, s.traffic_enabled, s.camera_min_z,
      s.camera_max_z, s.kind_counts, s.wind_direction, s.wind_speed, s.fire_stats,
      s.event_frequency_factor, s.freeplay, s.freeplay_score, s.freeplay_over);

    bool objects_changed = false;
    r(objects_changed);
    if (objects_changed && r.ok()) {
        ObjectList list = *state.objects;
        read_keyed(r, list, [](const WorldObject& o) { return o.id; }, touched);
        state.objects = std::make_shared<const ObjectList>(std::move(list));
    }
    if (base && base != &s) {
        read_movers(r, base->objects, s.objects);
    } else {
        const auto previous = std::move(s.objects);
        read_movers(r, previous, s.objects);
    }
    r(s.events);

    bool names_changed = false;
    r(names_changed);
    if (names_changed) {
        std::vector<std::string> names;
        r(names);
        s.animation_names = std::make_shared<const std::vector<std::string>>(std::move(names));
    }
    read_data(r, s.data);
    read_tags(r, s.data.get(), s.tags);
    read_timers(r, s.timers);
    read_script_events(r, s.script_events);

    const auto ignore = [](const auto&) {};
    read_shared_list(r, s.spawned, [](const auto& v) { return v.id; });
    read_shared_list(r, s.lights, [](const auto& v) { return v.id; });
    read_keyed(r, s.searchlights, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.fire_emitters, [](const auto& v) { return v.fire; }, ignore);
    read_keyed(r, s.burn_amounts, [](const auto& v) { return v.object; }, ignore);
    read_keyed(r, s.ignition_progress, [](const auto& v) { return v.fire; }, ignore);
    read_keyed(r, s.water_tanks, [](const auto& v) { return v.vehicle.value; }, ignore);
    read_hoses(r, s.hoses);
    read_keyed(r, s.sounds, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.recent_fire_events, [](const auto& v) { return v.seq; }, ignore);
    read_if_changed(r, s.agent_jets);
    read_keyed(r, s.freeplay_events, [](const auto& v) { return v.id; }, ignore);
    read_if_changed(r, s.mission_objectives);
    r(s.mission_countdown);
    read_if_changed(r, s.mission);
    read_if_changed(r, s.weather);
    read_if_changed(r, s.weather_now);
    read_if_changed(r, s.weather_target);
    read_weather_grids(r, s.weather_grids);
    read_keyed(r, s.vehicle_snow, [](const auto& v) { return v.id; }, ignore);
    read_if_changed(r, s.look_overrides);
    read_keyed(r, s.effects, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.recent_combat_events, [](const auto& v) { return v.seq; }, ignore);
    read_keyed(r, s.blood, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.contaminated, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.decontaminating, [](const auto& v) { return v.vehicle; }, ignore);
    read_keyed(r, s.particle_switches, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.vehicle_dents, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.vehicle_parts, [](const auto& v) { return v.id; }, ignore);
    read_keyed(r, s.scene_actors, [](const auto& v) { return v.id; }, ignore);
    read_shared_list(r, s.child_states, [](const auto& v) { return v.id; });
    read_if_changed(r, s.inactive_liquids);
    read_if_changed(r, s.script_audio);
    bool config_changed = false;
    r(config_changed);
    if (config_changed && r.ok()) {
        model::ConfigList config;
        r(config);
        if (r.ok() && config.settings.size() > model::kMaxConfigSettings) {
            r.fail("too many settings");
        }
        s.config = std::make_shared<const model::ConfigList>(std::move(config));
    } else if (!s.config) {
        s.config = std::make_shared<const model::ConfigList>();
    }
    bool calls_changed = false;
    r(calls_changed);
    if (calls_changed && r.ok()) {
        sim::CalloutList calls;
        r(calls);
        if (r.ok() && calls.size() > 4 * sim::kMaxCallouts) {
            r.fail("too many calls");
        }
        s.callouts = std::make_shared<const sim::CalloutList>(std::move(calls));
    } else if (!s.callouts) {
        s.callouts = std::make_shared<const sim::CalloutList>();
    }
    bool tasks_changed = false;
    r(tasks_changed);
    if (tasks_changed && r.ok()) {
        sim::FreeplayTaskList tasks;
        r(tasks);
        if (r.ok() && tasks.size() > 4 * sim::kKeptTasks) {
            r.fail("too many tasks");
        }
        s.freeplay_tasks = std::make_shared<const sim::FreeplayTaskList>(std::move(tasks));
    } else if (!s.freeplay_tasks) {
        s.freeplay_tasks = std::make_shared<const sim::FreeplayTaskList>();
    }
    bool fleet_changed = false;
    r(fleet_changed);
    if (fleet_changed && r.ok()) {
        sim::Fleet fleet;
        r(fleet);
        if (r.ok() && (fleet.units.size() > sim::kMaxFleetUnits || fleet.unavailable.size() > sim::kMaxFleetUnits)) {
            r.fail("fleet too long");
        }
        s.fleet = std::make_shared<const sim::Fleet>(std::move(fleet));
    } else if (!s.fleet) {
        s.fleet = std::make_shared<const sim::Fleet>();
    }

    const auto mask = static_cast<std::uint16_t>(r.varint());
    if ((mask & ~kKnownPlayerFields) != 0) {
        r.fail("unknown player fields");
    }
    if (mask & kGroups)
        r(s.groups);
    if (mask & kSelected)
        r(s.selected);
    if (mask & kCamera)
        r(s.camera_jump, s.camera_jump_eye);
    if (mask & kMessages)
        r(s.messages);
    if (mask & kWatchedObject)
        r(s.watched);
    if (mask & kRoute)
        r(s.watched_route);
    if (mask & kWatchedFires)
        r(s.watched_fires);
    if (mask & kDoses)
        r(s.watched_heat_dose, s.watched_smoke_fed);
    if (mask & kNavigator)
        r(navigator);
    if (mask & kScriptCamera)
        r(s.script_camera);
    s.fire_params.reset();
    if (mask & kFireParams) {
        std::string text;
        r(text);
        sim::FireParams params;
        if (r.ok() && params.read_text(text)) {
            s.fire_params = params;
        }
    }
    if (mask & kScriptUi)
        read_script_ui(r, s.script_ui);
    if (mask & kInterfaceParts)
        r(s.interface_parts);
    if (!r.ok()) {
        return make_error(std::string("state: ") + r.error());
    }
    if (!in.at_end()) {
        return make_error("state: bytes left over");
    }
    return {};
}

} // namespace oe::net
