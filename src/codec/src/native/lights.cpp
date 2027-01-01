#include "oe/codec/native/lights.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace oe::codec::native {
namespace {

using model::kUnitsPerMetre;

constexpr float kMaxCoordinate = 1e6f;
constexpr float kMaxRangeMetres = 200;
constexpr float kMaxIntensity = 20;
constexpr float kMaxCorona = 4096;
constexpr std::size_t kMaxIds = 256;      // legacy ids of one light or beacon
constexpr std::size_t kMaxWarnings = 100; // of one file

struct Reader {
    std::vector<std::string> warnings;
    bool has_blue_switch = false; // the file says what the blue switch does, even if nothing

    void warn(std::string text) {
        if (warnings.size() < kMaxWarnings) {
            warnings.push_back(std::move(text));
        }
    }

    static const Table* table(const Value& v) { return std::get_if<Table>(&v.data); }

    std::optional<double> number(const Table& t, std::string_view key, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return std::nullopt;
        }
        double out = 0;
        if (const auto* f = std::get_if<double>(&v->data)) {
            out = *f;
        } else if (const auto* i = std::get_if<std::int64_t>(&v->data)) {
            out = static_cast<double>(*i);
        } else {
            warn(where + ": " + std::string(key) + " must be a number");
            return std::nullopt;
        }
        if (!std::isfinite(out)) {
            warn(where + ": " + std::string(key) + " is not finite");
            return std::nullopt;
        }
        return out;
    }

    // A number within [lo, hi]; clamped with a warning.
    std::optional<float> ranged(const Table& t, std::string_view key, double lo, double hi,
                                const std::string& where) {
        auto v = number(t, key, where);
        if (!v) {
            return std::nullopt;
        }
        if (*v < lo || *v > hi) {
            warn(where + ": " + std::string(key) + " is out of range, clamped");
        }
        return static_cast<float>(std::clamp(*v, lo, hi));
    }

    std::optional<bool> boolean(const Table& t, std::string_view key, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return std::nullopt;
        }
        if (const auto* b = std::get_if<bool>(&v->data)) {
            return *b;
        }
        warn(where + ": " + std::string(key) + " must be true or false");
        return std::nullopt;
    }

    std::optional<std::string> string(const Table& t, std::string_view key, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return std::nullopt;
        }
        if (const auto* s = std::get_if<std::string>(&v->data)) {
            return *s;
        }
        warn(where + ": " + std::string(key) + " must be a text");
        return std::nullopt;
    }

    const Array* array(const Table& t, std::string_view key, const std::string& where) {
        const Value* v = t.find(key);
        if (!v) {
            return nullptr;
        }
        if (const auto* a = std::get_if<Array>(&v->data)) {
            return a;
        }
        warn(where + ": " + std::string(key) + " must be a list");
        return nullptr;
    }

    // An id or group name: 1 .. kMaxLightName bytes.
    std::optional<std::string> name(const Table& t, std::string_view key, const std::string& where) {
        auto s = string(t, key, where);
        if (s && (s->empty() || s->size() > model::kMaxLightName)) {
            warn(where + ": " + std::string(key) + " must have 1 to 64 bytes");
            return std::nullopt;
        }
        return s;
    }

    std::vector<std::string> names(const Table& t, std::string_view key, const std::string& where) {
        std::vector<std::string> out;
        if (const Array* a = array(t, key, where)) {
            for (const Value& v : *a) {
                const auto* s = std::get_if<std::string>(&v.data);
                if (!s || s->empty() || s->size() > model::kMaxLightName) {
                    warn(where + ": " + std::string(key) + " has a bad name");
                } else if (out.size() < kMaxIds && std::find(out.begin(), out.end(), *s) == out.end()) {
                    out.push_back(*s);
                }
            }
        }
        return out;
    }

    std::vector<std::uint32_t> ids(const Table& t, std::string_view key, const std::string& where) {
        std::vector<std::uint32_t> out;
        if (const Array* a = array(t, key, where)) {
            for (const Value& v : *a) {
                const auto* i = std::get_if<std::int64_t>(&v.data);
                if (!i || *i < 0 || *i > 0x7fffffff) {
                    warn(where + ": " + std::string(key) + " must hold light ids");
                } else if (out.size() < kMaxIds) {
                    out.push_back(static_cast<std::uint32_t>(*i));
                }
            }
        }
        return out;
    }

    std::optional<std::vector<float>> numbers(const Table& t, std::string_view key, std::size_t n,
                                              const std::string& where) {
        const Array* a = array(t, key, where);
        if (!a) {
            return std::nullopt;
        }
        std::vector<float> out;
        for (const Value& v : *a) {
            double d = 0;
            if (const auto* f = std::get_if<double>(&v.data)) {
                d = *f;
            } else if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
                d = static_cast<double>(*i);
            } else {
                break;
            }
            if (!std::isfinite(d)) {
                break;
            }
            out.push_back(static_cast<float>(std::clamp(d, -double{kMaxCoordinate}, double{kMaxCoordinate})));
        }
        if (out.size() != n || a->size() != n) {
            warn(where + ": " + std::string(key) + " needs " + std::to_string(n) + " numbers");
            return std::nullopt;
        }
        return out;
    }

    std::optional<Vec3> vec3(const Table& t, std::string_view key, const std::string& where) {
        if (const auto v = numbers(t, key, 3, where)) {
            return Vec3{(*v)[0], (*v)[1], (*v)[2]};
        }
        return std::nullopt;
    }

    std::optional<model::Color8> color(const Table& t, const std::string& where) {
        const auto s = string(t, "color", where);
        if (!s) {
            return std::nullopt;
        }
        const auto hex = [](char c) {
            return c >= '0' && c <= '9'   ? c - '0'
                   : c >= 'a' && c <= 'f' ? c - 'a' + 10
                   : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                          : -1;
        };
        std::uint8_t rgb[4] = {0, 0, 0, 255};
        bool ok = (s->size() == 7 || s->size() == 9) && (*s)[0] == '#';
        for (std::size_t i = 0; ok && i < s->size() / 2; ++i) {
            const int a = hex((*s)[1 + 2 * i]), b = hex((*s)[2 + 2 * i]);
            ok = a >= 0 && b >= 0;
            rgb[i] = static_cast<std::uint8_t>(ok ? a * 16 + b : 0);
        }
        if (!ok) {
            warn(where + ": color must be \"#rrggbb\" or \"#rrggbbaa\"");
            return std::nullopt;
        }
        return model::Color8{rgb[0], rgb[1], rgb[2], rgb[3]};
    }

    std::optional<model::LightShape> shape(const Table& t, const std::string& where) {
        const auto s = string(t, "shape", where);
        if (!s) {
            return std::nullopt;
        }
        if (*s == "omni") {
            return model::LightShape::Omni;
        }
        if (*s == "round") {
            return model::LightShape::Round;
        }
        if (*s == "wide") {
            return model::LightShape::Wide;
        }
        if (*s == "linear") {
            return model::LightShape::Linear;
        }
        warn(where + ": shape must be omni, round, wide or linear");
        return std::nullopt;
    }

    std::optional<model::Corona> corona(const Table& t, const std::string& where) {
        const Value* v = t.find("corona");
        if (!v) {
            return std::nullopt;
        }
        const Table* c = table(*v);
        if (!c) {
            warn(where + ": corona must be a table { texture, size }");
            return std::nullopt;
        }
        model::Corona out;
        if (const auto texture = string(*c, "texture", where)) {
            // A file name in Textures/Coronas/, never a path.
            if (texture->find('/') != std::string::npos || texture->find('\\') != std::string::npos ||
                texture->size() > 128) {
                warn(where + ": corona texture must be a file name");
            } else {
                out.texture = *texture;
            }
        }
        out.size = ranged(*c, "size", 0, kMaxCorona, where).value_or(24);
        return out;
    }

    // Exactly `count` points, or `count` 0: 3 to kMaxPolygonPoints.
    std::optional<std::vector<Vec3>> points(const Table& t, std::string_view key, std::size_t count,
                                            const std::string& where) {
        const Array* a = array(t, key, where);
        std::vector<Vec3> out;
        const bool sized =
            a && (count ? a->size() == count : a->size() >= 3 && a->size() <= model::kMaxPolygonPoints);
        for (std::size_t i = 0; sized && i < a->size(); ++i) {
            const auto* p = std::get_if<Array>(&(*a)[i].data);
            float v[3] = {};
            std::size_t n = 0;
            for (; p && p->size() == 3 && n < 3; ++n) {
                double d = 0;
                if (const auto* f = std::get_if<double>(&(*p)[n].data)) {
                    d = *f;
                } else if (const auto* k = std::get_if<std::int64_t>(&(*p)[n].data)) {
                    d = static_cast<double>(*k);
                } else {
                    break;
                }
                if (!std::isfinite(d)) {
                    break;
                }
                v[n] = static_cast<float>(std::clamp(d, -double{kMaxCoordinate}, double{kMaxCoordinate}));
            }
            if (n != 3) {
                break;
            }
            out.push_back({v[0], v[1], v[2]});
        }
        if (!sized || out.size() != a->size()) {
            warn(where + ": " + std::string(key) + " needs " +
                 (count ? std::to_string(count) : std::string("3 to 16")) + " points [x, y, z]");
            return std::nullopt;
        }
        return out;
    }

    // A texture's file name in Textures/Lightmaps/, never a path.
    std::string lightmap(const Table& t, const std::string& where) {
        std::string name = string(t, "texture", where).value_or("");
        if (name.size() > 128 || name.find_first_of("/\\") != std::string::npos) {
            warn(where + ": texture must be a file name");
            name.clear();
        }
        return name;
    }

    void polygons(const Table& t, const std::string& where, model::SetupLight& light) {
        const Array* a = array(t, "polygon", where);
        for (std::size_t i = 0; a && i < a->size(); ++i) {
            const Table* p = table((*a)[i]);
            if (!p) {
                warn(where + ": a polygon must be a table");
                continue;
            }
            auto at = points(*p, "points", 0, where);
            if (!at) {
                continue;
            }
            model::LitPolygon polygon;
            polygon.points = std::move(*at);
            polygon.color = color(*p, where).value_or(model::Color8{});
            polygon.texture = lightmap(*p, where);
            if (const auto s = string(*p, "blend", where)) {
                if (*s == "glow") {
                    polygon.blend = model::PolygonBlend::Glow;
                } else if (*s == "darken") {
                    polygon.blend = model::PolygonBlend::Darken;
                } else if (*s != "brighten") {
                    warn(where + ": blend must be brighten, glow or darken");
                }
            }
            if (light.polygons.size() >= model::kMaxSetupPolygons) {
                warn(where + ": more than 16 polygons, left out");
                return;
            }
            light.polygons.push_back(std::move(polygon));
        }
    }

    void quad(const Table& t, const std::string& where, model::SetupLight& light) {
        const Value* v = t.find("quad");
        if (!v) {
            return;
        }
        const Table* q = table(*v);
        if (!q) {
            warn(where + ": quad must be a table { corners, texture, color }");
            return;
        }
        if (const auto corners = points(*q, "corners", 4, where)) {
            model::GroundGlow glow;
            std::copy(corners->begin(), corners->end(), glow.corners.begin());
            glow.texture = lightmap(*q, where);
            glow.color = color(*q, where).value_or(model::Color8{});
            light.glow = std::move(glow);
        }
    }

    void move(const Table& t, const std::string& where, model::LightSetup& setup) {
        const Value* id = t.find("legacy");
        const auto* legacy = id ? std::get_if<std::int64_t>(&id->data) : nullptr;
        const auto position = vec3(t, "position", where);
        if (!legacy || *legacy < 0 || *legacy > 0x7fffffff || !position) {
            warn(where + ": a move needs a legacy light id and a position, left out");
            return;
        }
        model::LightMove m{static_cast<std::uint32_t>(*legacy), std::nullopt, *position};
        if (const auto i = ranged(t, "index", 0, 255, where)) {
            m.index = static_cast<std::uint32_t>(*i);
        }
        if (setup.moves.size() >= model::kMaxLightMoves) {
            warn(where + ": more than 256 moves, left out");
            return;
        }
        setup.moves.push_back(m);
    }

    void hide(const Table& t, model::LightSetup& setup) {
        const Array* a = array(t, "hide", "lights");
        if (!a) {
            return;
        }
        for (const Value& v : *a) {
            const auto* id = std::get_if<std::int64_t>(&v.data);
            if (!id || *id < 0 || *id > 0x7fffffff) {
                warn("lights: 'hide' holds legacy light ids, one is left out");
                continue;
            }
            const auto lamp = static_cast<std::uint32_t>(*id);
            if (std::find(setup.hidden.begin(), setup.hidden.end(), lamp) != setup.hidden.end()) {
                continue;
            }
            if (setup.hidden.size() >= model::kMaxHiddenLamps) {
                warn("lights: more than 256 hidden lamps, the rest is left out");
                return;
            }
            setup.hidden.push_back(lamp);
        }
    }

    void light(const Table& t, const std::string& where, model::LightSetup& setup) {
        model::SetupLight l;
        const auto id = name(t, "id", where);
        if (!id) {
            warn(where + ": a light needs an id, left out");
            return;
        }
        l.id = *id;
        const std::string at = "light \"" + l.id + "\"";
        if (std::any_of(setup.lights.begin(), setup.lights.end(),
                        [&](const model::SetupLight& o) { return o.id == l.id; })) {
            warn(at + ": the id is used twice, left out");
            return;
        }
        l.legacy = ids(t, "legacy", at);
        l.position = vec3(t, "position", at);
        if (l.legacy.empty() && !l.position) {
            warn(at + ": needs legacy ids or a position, left out");
            return;
        }
        l.color = color(t, at);
        if (const auto r = ranged(t, "range", 0, kMaxRangeMetres, at)) {
            l.range = *r * kUnitsPerMetre;
        }
        l.intensity = ranged(t, "intensity", 0, kMaxIntensity, at);
        l.shape = shape(t, at);
        l.direction = vec3(t, "direction", at);
        l.cone = ranged(t, "cone", 1, 90, at);
        if (const auto s = string(t, "source", at)) {
            if (*s == "halogen") {
                l.source = model::LightSource::Halogen;
            } else if (*s != "led") {
                warn(at + ": source must be led or halogen");
            }
        }
        l.rise = ranged(t, "rise", 0, 2, at).value_or(l.rise);
        l.fall = ranged(t, "fall", 0, 2, at).value_or(l.fall);
        if (const Value* v = t.find("flash")) {
            if (const Table* f = table(*v)) {
                model::Flash flash;
                flash.rate_hz = ranged(*f, "hz", 0, 1000, at).value_or(0);
                const float offset = ranged(*f, "offset", -1000, 1000, at).value_or(0);
                flash.phase = offset - std::floor(offset);
                flash.threshold = ranged(*f, "cutoff", 0, 1, at).value_or(0);
                flash.full = boolean(*f, "full", at).value_or(true);
                l.flash = flash;
            } else {
                warn(at + ": flash must be a table { hz, offset, cutoff, full }");
            }
        }
        l.corona = corona(t, at);
        polygons(t, at, l);
        quad(t, at, l);
        setup.lights.push_back(std::move(l));
    }

    void beacon(const Table& t, const std::string& where, model::LightSetup& setup) {
        model::Beacon b;
        const auto id = name(t, "id", where);
        if (!id) {
            warn(where + ": a beacon needs an id, left out");
            return;
        }
        b.id = *id;
        const std::string at = "beacon \"" + b.id + "\"";
        if (std::any_of(setup.beacons.begin(), setup.beacons.end(),
                        [&](const model::Beacon& o) { return o.id == b.id; })) {
            warn(at + ": the id is used twice, left out");
            return;
        }
        const auto position = vec3(t, "position", at);
        if (!position) {
            warn(at + ": needs a position, left out");
            return;
        }
        b.position = *position;
        b.color = color(t, at).value_or(b.color);
        b.rpm = ranged(t, "rpm", -1200, 1200, at).value_or(b.rpm);
        b.beams = static_cast<int>(ranged(t, "beams", 1, model::kMaxBeams, at).value_or(1));
        b.cone = ranged(t, "cone", 2, 80, at).value_or(b.cone);
        if (const auto r = ranged(t, "range", 0, kMaxRangeMetres, at)) {
            b.range = *r * kUnitsPerMetre;
        }
        b.intensity = ranged(t, "intensity", 0, kMaxIntensity, at).value_or(b.intensity);
        b.shape = shape(t, at).value_or(b.shape);
        b.groups = names(t, "groups", at);
        if (const auto g = string(t, "group", at)) {
            if (!g->empty() && g->size() <= model::kMaxLightName &&
                std::find(b.groups.begin(), b.groups.end(), *g) == b.groups.end()) {
                b.groups.push_back(*g);
            }
        }
        b.corona = corona(t, at);
        if (const auto s = numbers(t, "sweep", 2, at)) {
            b.sweep = std::array<float, 2>{std::clamp(std::min((*s)[0], (*s)[1]), -360.0f, 360.0f),
                                           std::clamp(std::max((*s)[0], (*s)[1]), -360.0f, 360.0f)};
        }
        b.angle = ranged(t, "angle", -360, 360, at);
        b.start = ranged(t, "start", -360, 360, at).value_or(0);
        b.replaces = ids(t, "replaces", at);
        if (setup.beacons.size() >= model::kMaxSetupBeacons) {
            warn(at + ": more than 8 beacons, left out");
            return;
        }
        setup.beacons.push_back(std::move(b));
    }

    // "x..x" or "1001"; spaces and '|' are for the reader.
    std::optional<std::uint64_t> steps_on(const std::string& text, std::uint32_t steps,
                                          const std::string& where) {
        std::uint64_t mask = 0;
        std::uint32_t n = 0;
        for (const char c : text) {
            if (c == ' ' || c == '|') {
                continue;
            }
            const bool on = c == 'x' || c == 'X' || c == '1';
            if (!on && c != '.' && c != '-' && c != '_' && c != '0') {
                warn(where + ": on takes x and . only");
                return std::nullopt;
            }
            if (n >= model::kMaxPatternSteps) {
                break;
            }
            mask |= on ? std::uint64_t{1} << n : 0;
            ++n;
        }
        if (n != steps) {
            warn(where + ": on has " + std::to_string(n) + " steps, the pattern " + std::to_string(steps));
        }
        return steps >= 64 ? mask : mask & ((std::uint64_t{1} << steps) - 1);
    }

    void pattern(const Table& t, const std::string& where, model::LightSetup& setup) {
        model::StepPattern p;
        const auto id = name(t, "id", where);
        if (!id) {
            warn(where + ": a pattern needs an id, left out");
            return;
        }
        p.id = *id;
        const std::string at = "pattern \"" + p.id + "\"";
        if (std::any_of(setup.patterns.begin(), setup.patterns.end(),
                        [&](const model::StepPattern& o) { return o.id == p.id; })) {
            warn(at + ": the id is used twice, left out");
            return;
        }
        p.bpm = ranged(t, "bpm", 1, 60000, at).value_or(600);
        p.steps = static_cast<std::uint32_t>(ranged(t, "steps", 1, model::kMaxPatternSteps, at).value_or(8));
        if (const Array* rows = array(t, "row", at)) {
            for (const Value& v : *rows) {
                const Table* r = table(v);
                if (!r) {
                    warn(at + ": a row must be a table");
                    continue;
                }
                model::PatternRow row;
                row.lights = names(*r, "lights", at);
                if (const auto side = string(*r, "wigwag", at)) {
                    row.wigwag = *side == "head_left"    ? model::WigWag::HeadLeft
                                 : *side == "head_right" ? model::WigWag::HeadRight
                                 : *side == "tail_left"  ? model::WigWag::TailLeft
                                 : *side == "tail_right" ? model::WigWag::TailRight
                                                         : model::WigWag::None;
                    if (row.wigwag == model::WigWag::None) {
                        warn(at + ": wigwag must be head_left, head_right, tail_left or tail_right");
                    }
                }
                const auto on = string(*r, "on", at);
                const auto mask = on ? steps_on(*on, p.steps, at) : std::nullopt;
                if (!mask || row.lights.empty()) {
                    warn(at + ": a row needs lights and on, left out");
                    continue;
                }
                row.on = *mask;
                if (p.rows.size() < model::kMaxPatternRows) {
                    p.rows.push_back(std::move(row));
                } else {
                    warn(at + ": more than 64 rows, left out");
                }
            }
        }
        if (setup.patterns.size() >= model::kMaxSetupPatterns) {
            warn(at + ": more than 32 patterns, left out");
            return;
        }
        setup.patterns.push_back(std::move(p));
    }

    void surface(const Table& t, const std::string& where, model::LightSetup& setup) {
        model::GlowSurface s;
        const auto light = name(t, "light", where);
        if (!light) {
            warn(where + ": a surface needs the light it follows, left out");
            return;
        }
        s.light = *light;
        s.mesh = string(t, "mesh", where).value_or("");
        if (s.mesh.size() > 1024) {
            warn(where + ": mesh name too long, left out");
            return;
        }
        s.material = name(t, "material", where).value_or("");
        s.model = string(t, "model", where).value_or("");
        // A file beside the prototype, never a path out of its folder.
        if (s.model.size() > 128 || s.model.find("..") != std::string::npos ||
            s.model.find(':') != std::string::npos || s.model.starts_with("/") || s.model.starts_with("\\")) {
            warn(where + ": model must be a file beside the prototype");
            s.model.clear();
        }
        if (s.mesh.empty() && s.material.empty() && s.model.empty()) {
            warn(where + ": a surface needs a mesh, a material or a model, left out");
            return;
        }
        s.position = vec3(t, "position", where).value_or(Vec3{});
        s.intensity = ranged(t, "intensity", 0, kMaxIntensity, where).value_or(1);
        if (setup.surfaces.size() >= model::kMaxGlowSurfaces) {
            warn(where + ": more than 64 surfaces, left out");
            return;
        }
        setup.surfaces.push_back(std::move(s));
    }

    static int default_priority(const std::string& name) {
        if (name == "stage1") {
            return 1;
        }
        if (name == "stage2") {
            return 2;
        }
        if (name == "stage3") {
            return 3;
        }
        return name.starts_with("ta_") ? 10 : 0; // a traffic advisor takes its lamps from the stages
    }

    void group(const Table& t, const std::string& where, model::LightSetup& setup) {
        model::LightGroupDef g;
        const auto n = name(t, "name", where);
        if (!n) {
            warn(where + ": a group needs a name, left out");
            return;
        }
        g.name = *n;
        const std::string at = "group \"" + g.name + "\"";
        if (std::any_of(setup.groups.begin(), setup.groups.end(),
                        [&](const model::LightGroupDef& o) { return o.name == g.name; })) {
            warn(at + ": the name is used twice, left out");
            return;
        }
        const auto priority = ranged(t, "priority", -1000, 1000, at);
        g.priority = priority ? static_cast<int>(*priority) : default_priority(g.name);
        g.lights = names(t, "lights", at);
        g.patterns = names(t, "patterns", at);
        if (setup.groups.size() >= model::kMaxSetupGroups) {
            warn(at + ": more than 32 groups, left out");
            return;
        }
        setup.groups.push_back(std::move(g));
    }

    void list(const Table& lights, std::string_view key, model::LightSetup& setup,
              void (Reader::*read)(const Table&, const std::string&, model::LightSetup&)) {
        const Array* a = array(lights, key, "lights");
        if (!a) {
            return;
        }
        std::size_t n = 0;
        for (const Value& v : *a) {
            const std::string where = "lights." + std::string(key) + " " + std::to_string(++n);
            if (n > kMaxIds) {
                warn(where + ": too many, the rest is left out");
                break;
            }
            if (const Table* t = table(v)) {
                (this->*read)(*t, where, setup);
            } else {
                warn(where + ": must be a table");
            }
        }
    }

    // Names that lead nowhere are reported and dropped.
    void check(model::LightSetup& s) {
        const auto has_light = [&](const std::string& id) {
            return std::any_of(s.lights.begin(), s.lights.end(),
                               [&](const model::SetupLight& l) { return l.id == id; });
        };
        const auto has_group = [&](const std::string& name) {
            return std::any_of(s.groups.begin(), s.groups.end(),
                               [&](const model::LightGroupDef& g) { return g.name == name; });
        };
        const auto keep = [&](std::vector<std::string>& list, const auto& known, const std::string& what) {
            std::erase_if(list, [&](const std::string& name) {
                if (known(name)) {
                    return false;
                }
                warn(what + " names \"" + name + "\", which there is none of");
                return true;
            });
        };
        for (model::StepPattern& p : s.patterns) {
            for (model::PatternRow& r : p.rows) {
                keep(r.lights, has_light, "pattern \"" + p.id + "\"");
            }
        }
        for (model::LightGroupDef& g : s.groups) {
            keep(g.lights, has_light, "group \"" + g.name + "\"");
            keep(
                g.patterns,
                [&](const std::string& id) {
                    return std::any_of(s.patterns.begin(), s.patterns.end(),
                                       [&](const model::StepPattern& p) { return p.id == id; });
                },
                "group \"" + g.name + "\"");
        }
        // A beacon may name a group that only holds beacons: it then exists with priority 0.
        for (const model::Beacon& b : s.beacons) {
            for (const std::string& name : b.groups) {
                if (!has_group(name) && s.groups.size() < model::kMaxSetupGroups) {
                    s.groups.push_back({name, default_priority(name), {}, {}});
                }
            }
            if (b.groups.empty()) {
                warn("beacon \"" + b.id + "\" is in no group: nothing switches it on");
            }
        }
        std::erase_if(s.surfaces, [&](const model::GlowSurface& g) {
            const bool known =
                has_light(g.light) || std::any_of(s.beacons.begin(), s.beacons.end(),
                                                  [&](const model::Beacon& b) { return b.id == g.light; });
            if (!known) {
                warn("a surface follows \"" + g.light + "\", which there is none of");
            }
            return !known;
        });
        keep(s.blue_switch, has_group, "blue_switch");
        // A light without legacy lamps and in no group never shows.
        for (const model::SetupLight& l : s.lights) {
            bool used = !l.legacy.empty();
            for (const model::LightGroupDef& g : s.groups) {
                used = used || std::find(g.lights.begin(), g.lights.end(), l.id) != g.lights.end();
                for (const std::string& pid : g.patterns) {
                    for (const model::StepPattern& p : s.patterns) {
                        if (p.id != pid) {
                            continue;
                        }
                        for (const model::PatternRow& r : p.rows) {
                            used =
                                used || std::find(r.lights.begin(), r.lights.end(), l.id) != r.lights.end();
                        }
                    }
                }
            }
            if (!used) {
                warn("light \"" + l.id + "\" is in no group: it never shows");
            }
        }
        // Without a say in the file, the legacy blue switch turns on the highest stage there is.
        if (!has_blue_switch) {
            for (const char* name : {"stage3", "stage2", "stage1"}) {
                if (has_group(name)) {
                    s.blue_switch.push_back(name);
                    break;
                }
            }
        }
    }
};

Value vec_value(Vec3 v) {
    return Value(Array{Value(double{v.x}), Value(double{v.y}), Value(double{v.z})});
}

// Shortest text of a float, not of its double: 0.1f as 0.1, not 0.10000000149.
double short_double(float v) {
    const double wide = v;
    for (double scale = 1; scale <= 1e6; scale *= 10) {
        const double r = std::round(wide * scale) / scale;
        if (static_cast<float>(r) == v) {
            return r;
        }
    }
    return wide;
}

Value number(float v) {
    return Value(short_double(v));
}

Value color_value(model::Color8 c) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string s = "#";
    for (const std::uint8_t v : {c.r, c.g, c.b, c.a}) {
        s += kHex[v >> 4];
        s += kHex[v & 15];
    }
    if (c.a == 255) {
        s.resize(7);
    }
    return Value(std::move(s));
}

const char* shape_name(model::LightShape s) {
    switch (s) {
    case model::LightShape::Omni:
        return "omni";
    case model::LightShape::Round:
        return "round";
    case model::LightShape::Wide:
        return "wide";
    case model::LightShape::Linear:
        return "linear";
    }
    return "omni";
}

Value strings_value(const std::vector<std::string>& list) {
    Array a;
    for (const std::string& s : list) {
        a.emplace_back(s);
    }
    return Value(std::move(a));
}

Value ids_value(const std::vector<std::uint32_t>& list) {
    Array a;
    for (const std::uint32_t id : list) {
        a.emplace_back(static_cast<std::int64_t>(id));
    }
    return Value(std::move(a));
}

Value corona_value(const model::Corona& c) {
    Table t;
    if (!c.texture.empty()) {
        t.set("texture", c.texture);
    }
    t.set("size", number(c.size));
    return Value(std::move(t));
}

// Indices of `list` ordered by key(item).
template <typename T, typename Key> std::vector<std::size_t> sorted(const std::vector<T>& list, Key key) {
    std::vector<std::size_t> order(list.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return key(list[a]) < key(list[b]); });
    return order;
}

} // namespace

Result<LightSetupFile> read_light_setup(std::string_view text) {
    if (text.size() > 1u << 20) {
        return make_error("larger than 1 MiB");
    }
    auto parsed = parse_toml(text);
    if (!parsed) {
        return make_error(parsed.error().message);
    }
    return light_setup_from_table(*parsed);
}

Result<LightSetupFile> light_setup_from_table(const Table& root) {
    const Table* parsed = &root;
    if (parsed->get_string("kind") != "lights") {
        return make_error("kind must be \"lights\"");
    }
    const std::int64_t schema = parsed->get_int("schema", 0);
    if (schema < 1) {
        return make_error("schema = 1 is missing");
    }
    if (schema > kLightSchema) {
        return make_error("schema " + std::to_string(schema) + " is newer than this engine reads (" +
                          std::to_string(kLightSchema) + ")");
    }
    // Older schemas would be upgraded here (docs/editor-plan.md 3.3); 1 is the first.
    Reader r;
    LightSetupFile out;
    const Value* lights_value = parsed->find("lights");
    const Table* lights = lights_value ? Reader::table(*lights_value) : nullptr;
    if (!lights) {
        r.warn("there is no [lights] table");
    } else {
        model::LightSetup& s = out.setup;
        s.sync = r.boolean(*lights, "sync", "lights").value_or(false);
        r.has_blue_switch = r.array(*lights, "blue_switch", "lights") != nullptr;
        s.blue_switch = r.names(*lights, "blue_switch", "lights");
        r.list(*lights, "light", s, &Reader::light);
        r.list(*lights, "beacon", s, &Reader::beacon);
        r.list(*lights, "pattern", s, &Reader::pattern);
        r.list(*lights, "group", s, &Reader::group);
        r.list(*lights, "surface", s, &Reader::surface);
        r.list(*lights, "move", s, &Reader::move);
        r.hide(*lights, s);
        r.check(s);
    }
    out.warnings = std::move(r.warnings);
    return out;
}

std::string write_light_setup(const model::LightSetup& setup) {
    return write_toml(light_setup_table(setup));
}

Table light_setup_table(const model::LightSetup& setup) {
    Table root;
    root.set("schema", kLightSchema);
    root.set("kind", "lights");
    Table lights;
    if (setup.sync) {
        lights.set("sync", true);
    }
    lights.set("blue_switch", strings_value(setup.blue_switch)); // [] is a say too: nothing

    Array list;
    for (const std::size_t i : sorted(setup.lights, [](const model::SetupLight& l) { return l.id; })) {
        const model::SetupLight& l = setup.lights[i];
        Table t;
        t.set("id", l.id);
        if (!l.legacy.empty()) {
            t.set("legacy", ids_value(l.legacy));
        }
        if (l.position) {
            t.set("position", vec_value(*l.position));
        }
        if (l.color) {
            t.set("color", color_value(*l.color));
        }
        if (l.range) {
            t.set("range", number(*l.range / kUnitsPerMetre));
        }
        if (l.intensity) {
            t.set("intensity", number(*l.intensity));
        }
        if (l.shape) {
            t.set("shape", shape_name(*l.shape));
        }
        if (l.direction) {
            t.set("direction", vec_value(*l.direction));
        }
        if (l.cone) {
            t.set("cone", number(*l.cone));
        }
        if (l.source == model::LightSource::Halogen) {
            t.set("source", "halogen");
            t.set("rise", number(l.rise));
            t.set("fall", number(l.fall));
        }
        if (l.flash) {
            Table f;
            f.set("hz", number(l.flash->rate_hz));
            f.set("offset", number(l.flash->phase));
            f.set("cutoff", number(l.flash->threshold));
            f.set("full", l.flash->full);
            t.set("flash", Value(std::move(f)));
        }
        if (l.corona) {
            t.set("corona", corona_value(*l.corona));
        }
        Array polygons;
        for (const model::LitPolygon& p : l.polygons) {
            Table polygon;
            Array points;
            for (const Vec3& v : p.points) {
                points.push_back(vec_value(v));
            }
            polygon.set("points", Value(std::move(points)));
            polygon.set("color", color_value(p.color));
            if (p.blend != model::PolygonBlend::Brighten) {
                polygon.set("blend", p.blend == model::PolygonBlend::Glow ? "glow" : "darken");
            }
            if (!p.texture.empty()) {
                polygon.set("texture", p.texture);
            }
            polygons.emplace_back(std::move(polygon));
        }
        if (!polygons.empty()) {
            t.set("polygon", Value(std::move(polygons)));
        }
        if (l.glow) {
            Table quad;
            Array corners;
            for (const Vec3& v : l.glow->corners) {
                corners.push_back(vec_value(v));
            }
            quad.set("corners", Value(std::move(corners)));
            quad.set("color", color_value(l.glow->color));
            if (!l.glow->texture.empty()) {
                quad.set("texture", l.glow->texture);
            }
            t.set("quad", Value(std::move(quad)));
        }
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("light", Value(std::move(list)));
    }

    list = {};
    for (const std::size_t i : sorted(setup.beacons, [](const model::Beacon& b) { return b.id; })) {
        const model::Beacon& b = setup.beacons[i];
        Table t;
        t.set("id", b.id);
        t.set("position", vec_value(b.position));
        t.set("color", color_value(b.color));
        t.set("rpm", number(b.rpm));
        t.set("beams", b.beams);
        t.set("cone", number(b.cone));
        t.set("range", number(b.range / kUnitsPerMetre));
        t.set("intensity", number(b.intensity));
        t.set("shape", shape_name(b.shape));
        t.set("groups", strings_value(b.groups));
        if (b.sweep) {
            t.set("sweep", Value(Array{number((*b.sweep)[0]), number((*b.sweep)[1])}));
        }
        if (b.angle) {
            t.set("angle", number(*b.angle));
        }
        if (b.start != 0) {
            t.set("start", number(b.start));
        }
        if (!b.replaces.empty()) {
            t.set("replaces", ids_value(b.replaces));
        }
        if (b.corona) {
            t.set("corona", corona_value(*b.corona));
        }
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("beacon", Value(std::move(list)));
    }

    list = {};
    for (const std::size_t i : sorted(setup.patterns, [](const model::StepPattern& p) { return p.id; })) {
        const model::StepPattern& p = setup.patterns[i];
        Table t;
        t.set("id", p.id);
        t.set("bpm", number(p.bpm));
        t.set("steps", static_cast<std::int64_t>(p.steps));
        Array rows;
        for (const model::PatternRow& r : p.rows) {
            Table row;
            row.set("lights", strings_value(r.lights));
            if (r.wigwag != model::WigWag::None) {
                constexpr const char* kSides[] = {"", "head_left", "head_right", "tail_left", "tail_right"};
                row.set("wigwag", kSides[static_cast<int>(r.wigwag)]);
            }
            std::string on;
            for (std::uint32_t k = 0; k < p.steps; ++k) {
                on += (r.on >> k) & 1 ? 'x' : '.';
            }
            row.set("on", on);
            rows.emplace_back(std::move(row));
        }
        if (!rows.empty()) {
            t.set("row", Value(std::move(rows)));
        }
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("pattern", Value(std::move(list)));
    }

    list = {};
    for (const std::size_t i : sorted(setup.groups, [](const model::LightGroupDef& g) { return g.name; })) {
        const model::LightGroupDef& g = setup.groups[i];
        Table t;
        t.set("name", g.name);
        t.set("priority", g.priority);
        if (!g.lights.empty()) {
            t.set("lights", strings_value(g.lights));
        }
        if (!g.patterns.empty()) {
            t.set("patterns", strings_value(g.patterns));
        }
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("group", Value(std::move(list)));
    }

    list = {};
    for (const model::GlowSurface& s : setup.surfaces) { // in the file's order: they have no id
        Table t;
        t.set("light", s.light);
        if (!s.model.empty()) {
            t.set("model", s.model);
            t.set("position", vec_value(s.position));
        }
        if (!s.mesh.empty()) {
            t.set("mesh", s.mesh);
        }
        if (!s.material.empty()) {
            t.set("material", s.material);
        }
        if (s.intensity != 1) {
            t.set("intensity", number(s.intensity));
        }
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("surface", Value(std::move(list)));
    }

    list = {};
    for (const model::LightMove& m : setup.moves) {
        Table t;
        t.set("legacy", static_cast<std::int64_t>(m.legacy));
        if (m.index) {
            t.set("index", static_cast<std::int64_t>(*m.index));
        }
        t.set("position", vec_value(m.position));
        list.emplace_back(std::move(t));
    }
    if (!list.empty()) {
        lights.set("move", Value(std::move(list)));
    }
    if (!setup.hidden.empty()) {
        lights.set("hide", ids_value(setup.hidden));
    }
    root.set("lights", Value(std::move(lights)));
    return root;
}

std::string light_setup_path(std::string_view prototype_path) {
    const std::size_t dot = prototype_path.find_last_of('.');
    const std::size_t slash = prototype_path.find_last_of("/\\");
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) {
        prototype_path = prototype_path.substr(0, dot);
    }
    return std::string(prototype_path) + ".oelights.toml";
}

} // namespace oe::codec::native
