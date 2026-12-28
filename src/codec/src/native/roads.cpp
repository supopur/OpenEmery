#include "oe/codec/native/roads.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <set>

namespace oe::codec::native {
namespace {

using namespace model;

constexpr const char* kLanes[] = {"car",      "bus",    "emergency", "bike",    "parking", "angled_parking",
                                  "shoulder", "median", "verge",     "sidewalk"};
constexpr const char* kLines[] = {"auto", "none", "dashed", "solid", "double_solid", "solid_dashed", "dashed_solid"};
constexpr const char* kSurfaces[] = {"asphalt", "dark_asphalt", "concrete", "cobble", "gravel", "dirt", "hidden"};
constexpr const char* kChoices[] = {"auto", "on", "off"};
constexpr const char* kControls[] = {"auto", "none", "right_hand", "priority", "all_way_stop", "signals"};
constexpr const char* kRules[] = {"auto", "priority", "yield", "stop"};
constexpr const char* kSigns[] = {"speed", "speed_end", "no_overtaking", "overtaking_end", "no_entry"};
static_assert(std::size(kLanes) == static_cast<std::size_t>(LaneKind::Count));
static_assert(std::size(kLines) == static_cast<std::size_t>(LaneLine::Count));
static_assert(std::size(kSurfaces) == static_cast<std::size_t>(RoadSurface::Count));
static_assert(std::size(kChoices) == static_cast<std::size_t>(Choice::Count));
static_assert(std::size(kControls) == static_cast<std::size_t>(JunctionControl::Count));
static_assert(std::size(kRules) == static_cast<std::size_t>(ApproachRule::Count));
static_assert(std::size(kSigns) == static_cast<std::size_t>(RoadSignKind::Count));

// The shortest text that gives the float back, not the double it is nearest to.
Value number(float v) {
    char text[64];
    const auto r = std::to_chars(text, text + sizeof text, v);
    double d = 0;
    std::from_chars(text, r.ptr, d);
    return Value(static_cast<float>(d) == v ? d : static_cast<double>(v));
}
Value number(std::uint32_t v) { return Value(static_cast<std::int64_t>(v)); }
Value point(Vec2 p) { return Value(Array{number(p.x), number(p.y)}); }

void put(Table& t, const char* key, Value v) { t.entries.emplace_back(key, std::move(v)); }
template <class E, std::size_t N> void put_choice(Table& t, const char* key, E v, const char* const (&names)[N]) {
    if (v != E{}) {
        put(t, key, Value(names[std::min(static_cast<std::size_t>(v), N - 1)]));
    }
}
void put_list(Table& t, const char* key, Array list) {
    if (!list.empty()) {
        put(t, key, Value(std::move(list)));
    }
}

// Reads one table. The first thing wrong is kept.
class Reader {
  public:
    Reader(const Table& t, std::string where, std::string& problem) : t_(t), where_(std::move(where)), problem_(problem) {}

    void wrong(std::string_view key, std::string_view must) {
        if (problem_.empty()) {
            problem_ = where_ + ": '" + std::string(key) + "' must be " + std::string(must);
        }
    }
    const Value* take(std::string_view key) {
        seen_.insert(std::string(key));
        return t_.find(key);
    }
    bool has(std::string_view key) const { return t_.find(key) != nullptr; }
    float real(std::string_view key, float fallback, float lo, float hi) {
        const Value* v = take(key);
        if (!v) {
            return fallback;
        }
        const auto f = as_real(*v);
        if (!f || *f < lo || *f > hi) {
            wrong(key, "a number within its range");
            return fallback;
        }
        return *f;
    }
    std::uint32_t whole(std::string_view key, std::uint32_t fallback = 0) {
        const Value* v = take(key);
        if (!v) {
            return fallback;
        }
        const auto* i = std::get_if<std::int64_t>(&v->data);
        if (!i || *i < 0 || *i > 0x7fffffff) {
            wrong(key, "a whole number");
            return fallback;
        }
        return static_cast<std::uint32_t>(*i);
    }
    bool flag(std::string_view key) {
        const Value* v = take(key);
        const auto* b = v ? std::get_if<bool>(&v->data) : nullptr;
        if (v && !b) {
            wrong(key, "true or false");
        }
        return b && *b;
    }
    std::string text(std::string_view key) {
        const Value* v = take(key);
        const auto* s = v ? std::get_if<std::string>(&v->data) : nullptr;
        if (v && !s) {
            wrong(key, "text");
        }
        return s ? *s : std::string();
    }
    Vec2 point(std::string_view key) {
        const Value* v = take(key);
        if (!v) {
            return {};
        }
        const auto* a = std::get_if<Array>(&v->data);
        const auto x = a && a->size() == 2 ? as_real((*a)[0]) : std::nullopt;
        const auto y = a && a->size() == 2 ? as_real((*a)[1]) : std::nullopt;
        if (!x || !y || std::abs(*x) > 1e7f || std::abs(*y) > 1e7f) {
            wrong(key, "two numbers");
            return {};
        }
        return {*x, *y};
    }
    template <class E, std::size_t N> E choice(std::string_view key, const char* const (&names)[N]) {
        const Value* v = take(key);
        if (!v) {
            return E{};
        }
        const auto* s = std::get_if<std::string>(&v->data);
        for (std::size_t i = 0; s && i < N; ++i) {
            if (*s == names[i]) {
                return static_cast<E>(i);
            }
        }
        std::string all;
        for (const char* n : names) {
            all += (all.empty() ? "" : ", ") + std::string(n);
        }
        wrong(key, "one of " + all);
        return E{};
    }
    template <class Each> void list(std::string_view key, Each&& each) {
        const Value* v = take(key);
        if (!v) {
            return;
        }
        const auto* a = std::get_if<Array>(&v->data);
        if (!a) {
            return wrong(key, "a list of tables");
        }
        for (const Value& one : *a) {
            const auto* t = std::get_if<Table>(&one.data);
            if (!t) {
                return wrong(key, "a list of tables");
            }
            Reader r(*t, where_ + ", " + std::string(key), problem_);
            each(r);
            r.done();
        }
    }
    void done() {
        for (const auto& [key, value] : t_.entries) {
            if (!seen_.contains(key) && problem_.empty()) {
                problem_ = where_ + ": unknown key '" + key + "'";
            }
        }
    }

  private:
    static std::optional<float> as_real(const Value& v) {
        if (const auto* d = std::get_if<double>(&v.data); d && std::isfinite(*d)) {
            return static_cast<float>(*d);
        }
        if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
            return static_cast<float>(*i);
        }
        return std::nullopt;
    }
    const Table& t_;
    std::string where_;
    std::string& problem_;
    std::set<std::string> seen_;
};

Array spawns(const std::vector<RoadSpawn>& list) {
    Array out;
    for (const RoadSpawn& s : list) {
        Table t;
        put(t, "prototype", Value(s.prototype));
        put(t, "weight", number(s.weight));
        out.push_back(Value(std::move(t)));
    }
    return out;
}

void read_spawns(Reader& r, const char* key, std::vector<RoadSpawn>& out) {
    r.list(key, [&](Reader& s) {
        RoadSpawn one;
        one.prototype = s.text("prototype");
        one.weight = s.real("weight", 1, 0, 1e6f);
        out.push_back(std::move(one));
    });
}

} // namespace

void put_roads(Table& out, const RoadNetwork& roads) {
    if (roads.left_hand) {
        put(out, "left_hand", Value(true));
    }
    Array nodes;
    for (const RoadNode& n : roads.nodes) {
        const RoadNode plain;
        Table t;
        put(t, "id", number(n.id));
        put(t, "position", point(n.position));
        if (n.lift != plain.lift) {
            put(t, "lift", number(n.lift));
        }
        if (n.corner != plain.corner) {
            put(t, "corner", number(n.corner));
        }
        put_choice(t, "control", n.control, kControls);
        put_choice(t, "walk_signals", n.walk_signals, kChoices);
        Array approaches;
        for (const RoadApproach& a : n.approaches) {
            Table at;
            put(at, "segment", number(a.segment));
            put_choice(at, "rule", a.rule, kRules);
            put_choice(at, "crossing", a.crossing, kChoices);
            if (a.green != 0) {
                put(at, "green", number(a.green));
            }
            if (a.phase >= 0) {
                put(at, "phase", Value(static_cast<int>(a.phase)));
            }
            approaches.push_back(Value(std::move(at)));
        }
        Array links;
        for (const RoadLink& l : n.links) {
            Table lt;
            put(lt, "from", number(l.from));
            put(lt, "from_lane", number(l.from_lane));
            put(lt, "to", number(l.to));
            put(lt, "to_lane", number(l.to_lane));
            links.push_back(Value(std::move(lt)));
        }
        if (!(n.gate == RoadGate{})) {
            Table g;
            put(g, "on", Value(n.gate.on));
            put(g, "interval", number(n.gate.interval));
            put(g, "limit", number(n.gate.limit));
            put(g, "people_interval", number(n.gate.people_interval));
            put_list(g, "car", spawns(n.gate.cars));
            put_list(g, "bus", spawns(n.gate.buses));
            put_list(g, "person", spawns(n.gate.people));
            put(t, "gate", Value(std::move(g)));
        }
        put_list(t, "approach", std::move(approaches));
        put_list(t, "link", std::move(links));
        nodes.push_back(Value(std::move(t)));
    }
    put_list(out, "node", std::move(nodes));
    Array segments;
    for (const RoadSegment& s : roads.segments) {
        Table t;
        put(t, "id", number(s.id));
        if (!s.name.empty()) {
            put(t, "name", Value(s.name));
        }
        put(t, "a", number(s.a));
        put(t, "b", number(s.b));
        put(t, "handle_a", point(s.handle_a));
        put(t, "handle_b", point(s.handle_b));
        if (s.end_a.on) {
            put(t, "lane_a", point(s.end_a.shift));
        }
        if (s.end_b.on) {
            put(t, "lane_b", point(s.end_b.shift));
        }
        put_choice(t, "surface", s.surface, kSurfaces);
        put(t, "speed", number(s.speed));
        put_choice(t, "overtaking", s.overtaking, kChoices);
        Array lanes;
        for (const RoadLane& l : s.lanes) {
            Table lt;
            put(lt, "kind", Value(kLanes[std::min(static_cast<std::size_t>(l.kind), std::size(kLanes) - 1)]));
            put(lt, "width", number(l.width));
            if (l.direction) {
                put(lt, "way", Value(l.direction > 0 ? "on" : "back"));
            }
            if (l.turns) {
                std::string turns;
                for (const auto& [bit, name] : {std::pair{kTurnLeft, "left"}, {kTurnStraight, "straight"}, {kTurnRight, "right"}}) {
                    if (l.turns & bit) {
                        turns += (turns.empty() ? "" : " ") + std::string(name);
                    }
                }
                put(lt, "turns", Value(turns));
            }
            put_choice(lt, "line", l.line, kLines);
            lanes.push_back(Value(std::move(lt)));
        }
        put_list(t, "lane", std::move(lanes));
        Array signs;
        for (const RoadSign& sign : s.signs) {
            Table st;
            put(st, "kind", Value(kSigns[std::min(static_cast<std::size_t>(sign.kind), std::size(kSigns) - 1)]));
            put(st, "at", number(sign.at));
            put(st, "way", Value(sign.direction > 0 ? "on" : "back"));
            if (sign.kind == RoadSignKind::Speed) {
                put(st, "value", number(sign.value));
            }
            signs.push_back(Value(std::move(st)));
        }
        put_list(t, "sign", std::move(signs));
        segments.push_back(Value(std::move(t)));
    }
    put_list(out, "segment", std::move(segments));
}

Result<RoadNetwork> roads_from(const Table& table) {
    RoadNetwork out;
    std::string problem;
    Reader r(table, "roads", problem);
    out.left_hand = r.flag("left_hand");
    const auto way = [](Reader& from, bool needed) -> std::int8_t {
        const std::string text = from.text("way");
        if (text == "on") {
            return 1;
        }
        if (text == "back") {
            return -1;
        }
        if (needed || !text.empty()) {
            from.wrong("way", "on or back");
        }
        return 0;
    };
    std::set<std::uint32_t> ids;
    r.list("node", [&](Reader& t) {
        RoadNode n;
        n.id = t.whole("id");
        n.position = t.point("position");
        n.lift = t.real("lift", 0, 0, 200);
        n.corner = t.real("corner", 0, 0, 100);
        n.control = t.choice<JunctionControl>("control", kControls);
        n.walk_signals = t.choice<Choice>("walk_signals", kChoices);
        t.list("approach", [&](Reader& a) {
            RoadApproach one;
            one.segment = a.whole("segment");
            one.rule = a.choice<ApproachRule>("rule", kRules);
            one.crossing = a.choice<Choice>("crossing", kChoices);
            one.green = a.real("green", 0, 0, 600);
            one.phase = static_cast<std::int8_t>(a.real("phase", -1, -1, 7));
            n.approaches.push_back(one);
        });
        t.list("link", [&](Reader& l) {
            RoadLink one;
            one.from = l.whole("from");
            one.from_lane = l.whole("from_lane");
            one.to = l.whole("to");
            one.to_lane = l.whole("to_lane");
            n.links.push_back(one);
        });
        if (const Value* v = t.take("gate")) {
            if (const auto* g = std::get_if<Table>(&v->data)) {
                Reader gate(*g, "roads, gate", problem);
                n.gate.on = gate.flag("on");
                n.gate.interval = gate.real("interval", n.gate.interval, 0.5f, 86400);
                n.gate.limit = gate.real("limit", n.gate.limit, 1, 1000);
                n.gate.people_interval = gate.real("people_interval", n.gate.people_interval, 0.5f, 86400);
                read_spawns(gate, "car", n.gate.cars);
                read_spawns(gate, "bus", n.gate.buses);
                read_spawns(gate, "person", n.gate.people);
                gate.done();
            } else {
                t.wrong("gate", "a table");
            }
        }
        if (n.id == 0 || !ids.insert(n.id).second) {
            t.wrong("id", "a number of its own");
        }
        out.nodes.push_back(std::move(n));
    });
    r.list("segment", [&](Reader& t) {
        RoadSegment s;
        s.id = t.whole("id");
        s.name = t.text("name");
        s.a = t.whole("a");
        s.b = t.whole("b");
        s.handle_a = t.point("handle_a");
        s.handle_b = t.point("handle_b");
        s.end_a = {t.has("lane_a"), t.point("lane_a")};
        s.end_b = {t.has("lane_b"), t.point("lane_b")};
        s.surface = t.choice<RoadSurface>("surface", kSurfaces);
        s.speed = t.real("speed", s.speed, 1, 500);
        s.overtaking = t.choice<Choice>("overtaking", kChoices);
        t.list("lane", [&](Reader& l) {
            RoadLane lane;
            lane.kind = l.choice<LaneKind>("kind", kLanes);
            lane.width = l.real("width", lane.width, 0.1f, 100);
            lane.direction = way(l, false);
            const std::string turns = l.text("turns");
            for (std::size_t from = 0; from < turns.size();) {
                const std::size_t to = std::min(turns.find(' ', from), turns.size());
                const std::string_view one = std::string_view(turns).substr(from, to - from);
                const int bit = one == "left" ? kTurnLeft : one == "straight" ? kTurnStraight : one == "right" ? kTurnRight : 0;
                if (!bit) {
                    l.wrong("turns", "left, straight or right");
                }
                lane.turns = static_cast<std::uint8_t>(lane.turns | bit);
                from = to + 1;
            }
            lane.line = l.choice<LaneLine>("line", kLines);
            s.lanes.push_back(lane);
        });
        t.list("sign", [&](Reader& x) {
            RoadSign sign;
            sign.kind = x.choice<RoadSignKind>("kind", kSigns);
            sign.at = x.real("at", sign.at, 0, 1);
            sign.direction = way(x, true);
            sign.value = x.real("value", RoadSign{}.value, 1, 500);
            s.signs.push_back(sign);
        });
        if (s.id == 0 || !ids.insert(s.id).second) {
            t.wrong("id", "a number of its own");
        }
        if (s.a == s.b || !out.node(s.a) || !out.node(s.b)) {
            t.wrong("a", "one of the nodes, and so must 'b', another one");
        }
        if (s.lanes.empty() || s.lanes.size() > 64) {
            t.wrong("lane", "a list of 1 to 64 lanes");
        }
        out.segments.push_back(std::move(s));
    });
    if (!problem.empty()) {
        return make_error(std::move(problem));
    }
    return out;
}

} // namespace oe::codec::native
