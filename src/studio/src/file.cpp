#include "oe/studio/file.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <variant>

namespace oe::studio {
namespace {

using codec::native::Array;
using codec::native::Table;
using TomlValue = codec::native::Value;

constexpr std::size_t kMaxClips = 500, kMaxCameras = 64, kMaxTracks = 200, kMaxKeys = 10000;
constexpr std::size_t kMaxItems = 500, kMaxString = 1024, kMaxWarnings = 64;
constexpr double kMaxNumber = 1e9;

constexpr std::array<std::string_view, 6> kEases{"hold", "linear", "in", "out", "smooth", "bezier"};
constexpr std::array<std::string_view, kCameraKinds> kKinds{"path",    "follow", "orbit",    "look_at",
                                                            "mounted", "helmet", "cinematic"};
constexpr std::array<std::string_view, 3> kBlues{"recorded", "on", "off"};
constexpr std::array<std::string_view, 3> kTransitions{"cut", "fade_black", "crossfade"};

// --- Writing ------------------------------------------------------------------------------------

TomlValue num(double v) { return TomlValue(std::isfinite(v) ? v : 0.0); }
TomlValue id_value(std::uint32_t v) { return TomlValue(static_cast<std::int64_t>(v)); }

Array numbers(std::initializer_list<float> values) {
    Array a;
    for (float v : values) a.push_back(num(v));
    return a;
}
Array vec(Vec3 v) { return numbers({v.x, v.y, v.z}); }

template <class T, class Write> void list(Table& table, const char* key, const std::vector<T>& items, Write write) {
    Array a;
    for (const T& item : items) a.emplace_back(write(item));
    if (!a.empty()) table.set(key, std::move(a));
}

Table write_track(const Track& track) {
    Table t;
    t.set("id", track.id);
    const auto info = value_info(track.id);
    const int components = info ? info->components : 4;
    list(t, "key", track.keys, [components](const Key& k) {
        Table out;
        out.set("t", num(k.time));
        Array value;
        for (int c = 0; c < components; ++c) value.push_back(num(k.value[static_cast<std::size_t>(c)]));
        out.set("v", std::move(value));
        out.set("ease", std::string(kEases[static_cast<std::size_t>(k.ease)]));
        const Key standard;
        if (k.out != standard.out) out.set("out", numbers({k.out.x, k.out.y}));
        if (k.in != standard.in) out.set("in", numbers({k.in.x, k.in.y}));
        return out;
    });
    return t;
}

void write_tracks(Table& table, const std::vector<Track>& tracks) {
    std::vector<Track> used;
    for (const Track& t : tracks) {
        if (!t.keys.empty()) used.push_back(t);
    }
    list(table, "track", used, write_track);
}

Table write_camera(const CameraRig& c) {
    Table t;
    t.set("id", id_value(c.id));
    t.set("name", c.name);
    t.set("kind", std::string(kKinds[static_cast<std::size_t>(c.kind)]));
    t.set("unit", id_value(c.unit));
    t.set("focus_unit", id_value(c.focus_unit));
    t.set("seed", id_value(c.seed));
    t.set("handheld", num(c.handheld));
    list(t, "impact", c.impacts, [](const Impact& i) {
        Table out;
        out.set("t", num(i.time));
        out.set("strength", num(i.strength));
        return out;
    });
    write_tracks(t, c.tracks);
    return t;
}

Table write_clip(const Clip& c) {
    Table t;
    t.set("id", id_value(c.id));
    t.set("name", c.name);
    t.set("replay", c.replay);
    t.set("in", num(c.in));
    t.set("out", num(c.out));
    t.set("tail", num(c.tail));
    t.set("transition", std::string(kTransitions[static_cast<std::size_t>(c.transition.kind)]));
    t.set("transition_seconds", num(c.transition.seconds));
    if (!c.speed.keys.empty()) t.set("speed", write_track(c.speed));
    list(t, "camera", c.cameras, write_camera);
    list(t, "cut", c.cuts, [](const CameraCut& x) {
        Table out;
        out.set("t", num(x.time));
        out.set("camera", id_value(x.camera));
        return out;
    });
    write_tracks(t, c.tracks);
    list(t, "light", c.lights, [](const LightData& l) {
        Table out;
        out.set("id", id_value(l.id));
        out.set("spot", l.spot);
        out.set("on", l.on);
        out.set("position", vec(l.position));
        out.set("direction", vec(l.direction));
        out.set("color", vec(l.color));
        out.set("range", num(l.range));
        out.set("cone_cos", num(l.cone_cos));
        return out;
    });
    list(t, "bolt", c.bolts, [](const Bolt& b) {
        Table out;
        out.set("t", num(b.time));
        out.set("position", vec(b.position));
        out.set("seed", id_value(b.seed));
        return out;
    });
    list(t, "unit", c.units, [](const UnitLook& u) {
        Table out;
        out.set("id", id_value(u.unit));
        out.set("hidden", u.hidden);
        out.set("blue", std::string(kBlues[static_cast<std::size_t>(u.blue)]));
        return out;
    });
    return t;
}

// --- Reading ------------------------------------------------------------------------------------

struct Reader {
    std::vector<std::string>& warnings;

    void warn(std::string message) {
        if (warnings.size() < kMaxWarnings) warnings.push_back(std::move(message));
    }

    void known(const Table& t, std::initializer_list<std::string_view> keys, std::string_view where) {
        for (const auto& [name, value] : t.entries) {
            if (std::find(keys.begin(), keys.end(), name) == keys.end()) {
                warn(std::string(where) + ": unknown key \"" + name.substr(0, 64) + "\"");
            }
        }
    }

    std::optional<double> finite(const TomlValue& v) {
        std::optional<double> out;
        if (const auto* i = std::get_if<std::int64_t>(&v.data)) out = static_cast<double>(*i);
        if (const auto* f = std::get_if<double>(&v.data)) out = *f;
        if (out && !(std::isfinite(*out) && std::abs(*out) <= kMaxNumber)) out.reset();
        return out;
    }

    double number(const Table& t, std::string_view key, double fallback, double low = -kMaxNumber,
                  double high = kMaxNumber) {
        const TomlValue* v = t.find(key);
        if (!v) return fallback;
        const auto n = finite(*v);
        if (!n) {
            warn(std::string(key) + " is no usable number");
            return fallback;
        }
        if (*n < low || *n > high) warn(std::string(key) + " is outside its range and was limited");
        return std::clamp(*n, low, high);
    }
    float real(const Table& t, std::string_view key, float fallback, double low = -kMaxNumber,
               double high = kMaxNumber) {
        return static_cast<float>(number(t, key, fallback, low, high));
    }
    std::uint32_t whole(const Table& t, std::string_view key, std::uint32_t fallback,
                        std::uint32_t high = 0xffffffffu) {
        return static_cast<std::uint32_t>(number(t, key, fallback, 0, high));
    }
    bool flag(const Table& t, std::string_view key, bool fallback) {
        const TomlValue* v = t.find(key);
        const auto* b = v ? std::get_if<bool>(&v->data) : nullptr;
        return b ? *b : fallback;
    }
    std::string text(const Table& t, std::string_view key) {
        std::string s = t.get_string(key);
        if (s.size() > kMaxString) {
            warn(std::string(key) + " is too long");
            s.clear();
        }
        return s;
    }
    template <std::size_t N>
    std::size_t choice(const Table& t, std::string_view key, const std::array<std::string_view, N>& names,
                       std::size_t fallback) {
        const std::string s = t.get_string(key);
        const auto found = std::find(names.begin(), names.end(), s);
        if (found != names.end()) return static_cast<std::size_t>(found - names.begin());
        if (t.find(key)) warn(std::string(key) + " has an unknown value");
        return fallback;
    }
    // Up to `out.size()` finite numbers of an array.
    template <std::size_t N> bool floats(const Table& t, std::string_view key, std::array<float, N>& out) {
        const TomlValue* v = t.find(key);
        if (!v) return false;
        const auto* a = std::get_if<Array>(&v->data);
        std::array<float, N> read = out;
        bool good = a && a->size() <= N;
        for (std::size_t i = 0; good && i < a->size(); ++i) {
            const auto n = finite((*a)[i]);
            good = n.has_value();
            read[i] = static_cast<float>(n.value_or(0));
        }
        if (!good) {
            warn(std::string(key) + " is no usable list of numbers");
            return false;
        }
        out = read;
        return true;
    }
    Vec3 vector(const Table& t, std::string_view key, Vec3 fallback) {
        std::array<float, 3> a{fallback.x, fallback.y, fallback.z};
        floats(t, key, a);
        return {a[0], a[1], a[2]};
    }
    // Calls `read` for every table of the list `key`, up to `most`.
    template <class Read> void list(const Table& t, std::string_view key, std::size_t most, Read read) {
        const TomlValue* v = t.find(key);
        if (!v) return;
        const auto* a = std::get_if<Array>(&v->data);
        if (!a) {
            warn(std::string(key) + " is no list");
            return;
        }
        if (a->size() > most) warn(std::string(key) + " has too many entries");
        for (std::size_t i = 0; i < a->size() && i < most; ++i) {
            if (const auto* item = std::get_if<Table>(&(*a)[i].data)) {
                read(*item);
            } else {
                warn(std::string(key) + " has an entry that is no table");
            }
        }
    }

    bool track(const Table& t, Track& out) {
        known(t, {"id", "key"}, "track");
        out.id = text(t, "id");
        const auto info = value_info(out.id);
        if (!info) {
            warn("unknown value \"" + out.id.substr(0, 64) + "\"");
            return false;
        }
        list(t, "key", kMaxKeys, [this, &out](const Table& k) {
            known(k, {"t", "v", "ease", "out", "in"}, "key");
            Key key;
            if (!k.find("t") || !floats(k, "v", key.value)) {
                warn("a key without time or value was left out");
                return;
            }
            key.time = number(k, "t", 0);
            key.ease = static_cast<Ease>(choice(k, "ease", kEases, static_cast<std::size_t>(Ease::Smooth)));
            std::array<float, 2> h{key.out.x, key.out.y};
            if (floats(k, "out", h)) key.out = {h[0], h[1]};
            h = {key.in.x, key.in.y};
            if (floats(k, "in", h)) key.in = {h[0], h[1]};
            insert_key(out, key);
        });
        return true;
    }
    void tracks(const Table& t, std::vector<Track>& out) {
        list(t, "track", kMaxTracks, [this, &out](const Table& item) {
            Track one;
            if (track(item, one) && !find_track(out, one.id)) out.push_back(std::move(one));
        });
    }

    CameraRig camera(const Table& t) {
        known(t, {"id", "name", "kind", "unit", "focus_unit", "seed", "handheld", "impact", "track"}, "camera");
        CameraRig c;
        c.id = whole(t, "id", 0);
        c.name = text(t, "name");
        c.kind = static_cast<CameraKind>(choice(t, "kind", kKinds, 0));
        c.unit = whole(t, "unit", 0);
        c.focus_unit = whole(t, "focus_unit", 0);
        c.seed = whole(t, "seed", 1);
        c.handheld = real(t, "handheld", 0, 0, 10);
        list(t, "impact", kMaxItems, [this, &c](const Table& i) {
            known(i, {"t", "strength"}, "impact");
            c.impacts.push_back({number(i, "t", 0), real(i, "strength", 1, 0, 10)});
        });
        tracks(t, c.tracks);
        return c;
    }

    Clip clip(const Table& t) {
        known(t,
              {"id", "name", "replay", "in", "out", "tail", "transition", "transition_seconds", "speed", "camera",
               "cut", "track", "light", "bolt", "unit"},
              "clip");
        Clip c;
        c.id = whole(t, "id", 0);
        c.name = text(t, "name");
        c.replay = text(t, "replay");
        c.in = number(t, "in", 0, 0);
        c.out = number(t, "out", 10, 0);
        c.tail = number(t, "tail", 0, 0, kMaxClipSeconds);
        c.transition.kind = static_cast<TransitionKind>(choice(t, "transition", kTransitions, 0));
        c.transition.seconds = real(t, "transition_seconds", 1, 0, 60);
        if (const TomlValue* v = t.find("speed")) {
            if (const auto* s = std::get_if<Table>(&v->data)) {
                Track speed;
                if (track(*s, speed) && speed.id == "speed") c.speed = std::move(speed);
            }
        }
        list(t, "camera", kMaxCameras, [this, &c](const Table& item) { c.cameras.push_back(camera(item)); });
        list(t, "cut", kMaxItems, [this, &c](const Table& x) {
            known(x, {"t", "camera"}, "cut");
            c.cuts.push_back({number(x, "t", 0), whole(x, "camera", 0)});
        });
        std::stable_sort(c.cuts.begin(), c.cuts.end(),
                         [](const CameraCut& a, const CameraCut& b) { return a.time < b.time; });
        tracks(t, c.tracks);
        list(t, "light", kMaxCameras, [this, &c](const Table& x) {
            known(x, {"id", "spot", "on", "position", "direction", "color", "range", "cone_cos"}, "light");
            LightData l;
            l.id = whole(x, "id", 0);
            l.spot = flag(x, "spot", false);
            l.on = flag(x, "on", true);
            l.position = vector(x, "position", l.position);
            l.direction = vector(x, "direction", l.direction);
            l.color = vector(x, "color", l.color);
            l.range = real(x, "range", l.range, 0);
            l.cone_cos = real(x, "cone_cos", l.cone_cos, -1, 1);
            c.lights.push_back(l);
        });
        list(t, "bolt", kMaxItems, [this, &c](const Table& x) {
            known(x, {"t", "position", "seed"}, "bolt");
            c.bolts.push_back({number(x, "t", 0), vector(x, "position", {}), whole(x, "seed", 0)});
        });
        list(t, "unit", kMaxItems, [this, &c](const Table& x) {
            known(x, {"id", "hidden", "blue"}, "unit");
            c.units.push_back({whole(x, "id", 0), flag(x, "hidden", false),
                               static_cast<UnitBlue>(choice(x, "blue", kBlues, 0))});
        });
        return c;
    }
};

} // namespace

std::string write_project(const Project& project) {
    Table root;
    root.set("format", 1);
    root.set("name", project.name);
    root.set("map", project.map);
    Array mods;
    for (const std::string& mod : project.mods) mods.emplace_back(mod);
    root.set("mods", std::move(mods));
    root.set("width", id_value(project.width));
    root.set("height", id_value(project.height));
    root.set("fps", id_value(project.fps));
    root.set("next_id", id_value(project.next_id));
    list(root, "clip", project.clips, write_clip);
    list(root, "title", project.titles, [](const Title& x) {
        Table t;
        t.set("id", id_value(x.id));
        t.set("text", x.text);
        t.set("x", num(x.x));
        t.set("y", num(x.y));
        t.set("size", num(x.size));
        t.set("start", num(x.start));
        t.set("end", num(x.end));
        t.set("fade_in", num(x.fade_in));
        t.set("fade_out", num(x.fade_out));
        return t;
    });
    list(root, "sound", project.sounds, [](const Sound& x) {
        Table t;
        t.set("id", id_value(x.id));
        t.set("file", x.file);
        t.set("start", num(x.start));
        t.set("offset", num(x.offset));
        t.set("length", num(x.length));
        if (!x.volume.keys.empty()) t.set("volume", write_track(x.volume));
        return t;
    });
    return codec::native::write_toml(root);
}

Result<LoadedProject> read_project(std::string_view text) {
    if (text.size() > kMaxProjectBytes) return make_error("project file is too large");
    auto parsed = codec::native::parse_toml(text);
    if (!parsed) return parsed.error();
    const Table& root = parsed.value();
    if (root.get_int("format") != 1) return make_error("unknown project format");

    LoadedProject out;
    Project& p = out.project;
    Reader r{out.warnings};
    r.known(root, {"format", "name", "map", "mods", "width", "height", "fps", "next_id", "clip", "title", "sound"},
            "project");
    p.name = r.text(root, "name");
    p.map = r.text(root, "map");
    if (const TomlValue* v = root.find("mods")) {
        if (const auto* a = std::get_if<Array>(&v->data)) {
            for (const TomlValue& item : *a) {
                const auto* s = std::get_if<std::string>(&item.data);
                if (s && s->size() <= kMaxString && p.mods.size() < kMaxItems) p.mods.push_back(*s);
            }
        }
    }
    p.width = static_cast<std::uint32_t>(r.number(root, "width", p.width, 16, 16384));
    p.height = static_cast<std::uint32_t>(r.number(root, "height", p.height, 16, 16384));
    p.fps = static_cast<std::uint32_t>(r.number(root, "fps", p.fps, 1, 240));
    p.next_id = r.whole(root, "next_id", 1);
    r.list(root, "clip", kMaxClips, [&r, &p](const Table& t) { p.clips.push_back(r.clip(t)); });
    r.list(root, "title", kMaxItems, [&r, &p](const Table& t) {
        r.known(t, {"id", "text", "x", "y", "size", "start", "end", "fade_in", "fade_out"}, "title");
        Title x;
        x.id = r.whole(t, "id", 0);
        x.text = r.text(t, "text");
        x.x = r.real(t, "x", x.x, -1, 2);
        x.y = r.real(t, "y", x.y, -1, 2);
        x.size = r.real(t, "size", x.size, 0, 1);
        x.start = r.number(t, "start", x.start);
        x.end = r.number(t, "end", x.end);
        x.fade_in = r.real(t, "fade_in", x.fade_in, 0, 600);
        x.fade_out = r.real(t, "fade_out", x.fade_out, 0, 600);
        p.titles.push_back(std::move(x));
    });
    r.list(root, "sound", kMaxItems, [&r, &p](const Table& t) {
        r.known(t, {"id", "file", "start", "offset", "length", "volume"}, "sound");
        Sound x;
        x.id = r.whole(t, "id", 0);
        x.file = r.text(t, "file");
        x.start = r.number(t, "start", 0);
        x.offset = r.number(t, "offset", 0, 0);
        x.length = r.number(t, "length", 0, 0);
        if (const TomlValue* v = t.find("volume")) {
            if (const auto* s = std::get_if<Table>(&v->data)) {
                Track volume;
                if (r.track(*s, volume) && volume.id == "volume") x.volume = std::move(volume);
            }
        }
        p.sounds.push_back(std::move(x));
    });

    // New ids must not repeat one in the file.
    std::uint32_t highest = 0;
    for (const Clip& c : p.clips) {
        highest = std::max(highest, c.id);
        for (const CameraRig& x : c.cameras) highest = std::max(highest, x.id);
        for (const LightData& x : c.lights) highest = std::max(highest, x.id);
    }
    for (const Title& x : p.titles) highest = std::max(highest, x.id);
    for (const Sound& x : p.sounds) highest = std::max(highest, x.id);
    if (p.next_id <= highest && highest < 0xffffffffu) p.next_id = highest + 1;
    return out;
}

} // namespace oe::studio
