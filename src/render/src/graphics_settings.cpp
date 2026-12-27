#include "oe/render/graphics_settings.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <system_error>

namespace oe::render {
namespace {

using codec::native::Table;
using codec::native::Value;

constexpr std::int64_t kSchema = 1;
constexpr std::string_view kKind = "graphics";
constexpr std::size_t kMaxFileBytes = 64 * 1024;
constexpr std::size_t kMaxWarnings = 32;

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// Four decimals are plenty for a setting, and 0.7f then reads and writes as 0.7.
double rounded(float value) {
    return std::round(static_cast<double>(value) * 10000.0) / 10000.0;
}

// The nearest allowed value (the smaller on a tie).
std::uint32_t nearest(std::uint32_t value, std::span<const std::uint32_t> allowed) {
    std::uint32_t best = allowed.front();
    for (const std::uint32_t a : allowed) {
        const auto distance = [&](std::uint32_t x) { return x > value ? x - value : value - x; };
        if (distance(a) < distance(best)) {
            best = a;
        }
    }
    return best;
}

// Fields as a TOML table: [group] key = value.
struct Writer {
    Table& root;

    Table& group(const char* name) {
        for (auto& [key, value] : root.entries) {
            if (key == name) {
                if (auto* table = std::get_if<Table>(&value.data)) {
                    return *table;
                }
            }
        }
        root.entries.emplace_back(name, Value(Table{}));
        return std::get<Table>(root.entries.back().second.data);
    }
    template <class T> void flag(const GraphicsField& f, const T& v) { group(f.group).set(f.key, Value(bool(v))); }
    template <class T> void real(const GraphicsField& f, const T& v, float, float) {
        group(f.group).set(f.key, Value(rounded(v)));
    }
    template <class T> void whole(const GraphicsField& f, const T& v, unsigned, unsigned) {
        group(f.group).set(f.key, Value(static_cast<std::int64_t>(v)));
    }
    template <class T> void one_of(const GraphicsField& f, const T& v, std::span<const std::uint32_t>) {
        group(f.group).set(f.key, Value(static_cast<std::int64_t>(v)));
    }
    template <class E> void choice(const GraphicsField& f, const E& v, std::span<const char* const> names) {
        const auto i = static_cast<std::size_t>(v);
        group(f.group).set(f.key, Value(i < names.size() ? names[i] : names.front()));
    }
};

Table fields_table(const GraphicsSettings& settings) {
    Table root;
    Writer writer{root};
    visit_graphics_fields(settings, writer);
    return root;
}

// Reads the fields the file has; what it lacks or gets wrong stays as it is.
struct Reader {
    const Table& root;
    std::vector<std::string>& warnings;

    void warn(const GraphicsField& f, const std::string& what) {
        if (warnings.size() < kMaxWarnings) {
            warnings.push_back(std::string("[") + f.group + "] " + f.key + ": " + what);
        }
    }
    const Value* find(const GraphicsField& f) const {
        const Value* group = root.find(f.group);
        const Table* table = group ? std::get_if<Table>(&group->data) : nullptr;
        return table ? table->find(f.key) : nullptr;
    }
    // A number of the file as a double; false (with a warning) for anything else.
    bool number(const GraphicsField& f, const Value& v, double& out) {
        if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
            out = static_cast<double>(*i);
            return true;
        }
        if (const auto* d = std::get_if<double>(&v.data); d && std::isfinite(*d)) {
            out = *d;
            return true;
        }
        warn(f, "expected a number, kept the tier's value");
        return false;
    }

    template <class T> void flag(const GraphicsField& f, T& out) {
        const Value* v = find(f);
        if (!v) {
            return;
        }
        if (const auto* b = std::get_if<bool>(&v->data)) {
            out = *b;
        } else {
            warn(f, "expected true or false, kept the tier's value");
        }
    }
    template <class T> void real(const GraphicsField& f, T& out, float lo, float hi) {
        double x = 0;
        const Value* v = find(f);
        if (v && number(f, *v, x)) {
            if (x < lo || x > hi) {
                warn(f, "out of range, clamped");
            }
            out = static_cast<T>(std::clamp(x, static_cast<double>(lo), static_cast<double>(hi)));
        }
    }
    template <class T> void whole(const GraphicsField& f, T& out, unsigned lo, unsigned hi) {
        double x = 0;
        const Value* v = find(f);
        if (v && number(f, *v, x)) {
            if (x < lo || x > hi) {
                warn(f, "out of range, clamped");
            }
            out = static_cast<T>(std::clamp(std::round(x), static_cast<double>(lo), static_cast<double>(hi)));
        }
    }
    template <class T> void one_of(const GraphicsField& f, T& out, std::span<const std::uint32_t> allowed) {
        double x = 0;
        const Value* v = find(f);
        if (v && number(f, *v, x)) {
            const auto wanted = static_cast<std::uint32_t>(std::clamp(std::round(x), 0.0, 1e6));
            const std::uint32_t chosen = nearest(wanted, allowed);
            if (chosen != wanted) {
                warn(f, "not an allowed value, took the nearest");
            }
            out = static_cast<T>(chosen);
        }
    }
    template <class E> void choice(const GraphicsField& f, E& out, std::span<const char* const> names) {
        const Value* v = find(f);
        if (!v) {
            return;
        }
        const auto* text = std::get_if<std::string>(&v->data);
        if (text) {
            const std::string wanted = lower(*text);
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (wanted == names[i]) {
                    out = static_cast<E>(i);
                    return;
                }
            }
        }
        warn(f, "unknown name, kept the tier's value");
    }
};

// Clamps what a caller may have set out of range.
struct Clamper {
    template <class T> void flag(const GraphicsField&, T&) {}
    template <class T> void real(const GraphicsField&, T& v, float lo, float hi) {
        v = std::isfinite(v) ? std::clamp(v, static_cast<T>(lo), static_cast<T>(hi)) : static_cast<T>(lo);
    }
    template <class T> void whole(const GraphicsField&, T& v, unsigned lo, unsigned hi) {
        v = static_cast<T>(std::clamp<std::uint64_t>(v, lo, hi));
    }
    template <class T> void one_of(const GraphicsField&, T& v, std::span<const std::uint32_t> allowed) {
        v = static_cast<T>(nearest(static_cast<std::uint32_t>(v), allowed));
    }
    template <class E> void choice(const GraphicsField&, E& v, std::span<const char* const> names) {
        if (static_cast<std::size_t>(v) >= names.size()) {
            v = static_cast<E>(0);
        }
    }
};

} // namespace

const char* to_string(GraphicsTier tier) {
    switch (tier) {
    case GraphicsTier::Low:
        return "low";
    case GraphicsTier::Medium:
        return "medium";
    case GraphicsTier::High:
        return "high";
    case GraphicsTier::Ultra:
        return "ultra";
    }
    return "?";
}

std::optional<GraphicsTier> parse_graphics_tier(std::string_view text) {
    const std::string name = lower(text);
    for (const GraphicsTier tier : kGraphicsTiers) {
        if (name == to_string(tier)) {
            return tier;
        }
    }
    return std::nullopt;
}

// What each tier costs, as planned (docs/graphics-plan.md section 2): Low is no more
// than the viewer's cost before the plan on the reference laptop (60 fps), with SMAA alone; Medium and
// up add MSAA to it; Ultra may spend about 4 ms more. High is what a default-built struct holds.
GraphicsSettings GraphicsSettings::for_tier(GraphicsTier tier) {
    GraphicsSettings g;
    g.tier = tier;
    g.mesh_detail = mesh_lod_thresholds(tier);
    switch (tier) {
    case GraphicsTier::Low:
        g.resolution.scale = 0.75f;
        g.anti_aliasing = {1, AntiAliasingSettings::Smaa::Low};
        g.shadows.sun = ShadowQuality::Low;
        g.shadows.light_shadows = false;
        g.shadows.emergency = ShadowSettings::Emergency::Off;
        g.lights.bloom_levels = 4;
        g.lights.fog_divide = 16;
        g.water.quality = WaterQuality::Low;
        g.fire.quality = FireQuality::Low;
        g.night_windows.density = 0.45f;
        g.night_windows.ground_light = false;
        g.precipitation.density = 0.9f;
        g.precipitation.max_particles = 24576; // a third of Ultra's flakes
        g.precipitation.splashes = false;
        g.precipitation.detailed_rain = false;
        g.precipitation.far_layers = 3;
        g.ground_weather.puddles = false;
        g.ground_weather.wet_quality = 1;
        g.ground_weather.slush = false;
        g.reflections.quality = ReflectionSettings::Quality::Off;
        g.sky.quality = SkyQuality::Low;
        g.combat.muzzle_lights = false;
        g.combat.max_pools = 12;
        g.combat.max_drops = 64;
        g.combat.max_holes = 32;
        g.combat.budget = 2048;
        break;
    case GraphicsTier::Medium:
        g.anti_aliasing = {2, AntiAliasingSettings::Smaa::Low};
        g.shadows.emergency = ShadowSettings::Emergency::Off;
        g.lights.bloom_levels = 5;
        g.lights.fog_divide = 12;
        g.fire.quality = FireQuality::Low;
        g.night_windows.density = 0.6f;
        g.night_windows.ground_light = false;
        g.precipitation.density = 0.9f;
        g.precipitation.max_particles = 40960;
        g.precipitation.detailed_rain = false;
        g.precipitation.far_layers = 4;
        g.reflections.quality = ReflectionSettings::Quality::Low;
        g.sky.quality = SkyQuality::Low;
        g.reflections.car_paint = false;
        g.combat.max_pools = 20;
        g.combat.max_drops = 128;
        g.combat.max_holes = 64;
        g.combat.budget = 4096;
        break;
    case GraphicsTier::High:
        break; // the defaults of the structs
    case GraphicsTier::Ultra:
        g.anti_aliasing = {8, AntiAliasingSettings::Smaa::High};
        g.shadows.emergency = ShadowSettings::Emergency::All;
        g.lights.fog_divide = 4;
        g.fire.budget_high = 49152;
        g.fire.lights_high = 16;
        g.night_windows.density = 0.9f;
        g.precipitation.max_particles = 65536;
        g.precipitation.far_layers = 6;
        g.reflections.quality = ReflectionSettings::Quality::High;
        g.sky.quality = SkyQuality::High;
        g.combat.max_pools = 64;
        g.combat.max_drops = 512;
        g.combat.max_holes = 192;
        g.combat.budget = 12288;
        break;
    }
    return g;
}

GraphicsSettings GraphicsSettings::with_tier(GraphicsTier chosen) const {
    GraphicsSettings g = for_tier(chosen);
    g.style = style;
    g.mod_shaders = mod_shaders;
    g.looks = looks;
    g.look_preset = look_preset;
    g.rays = rays;
    return g;
}

bool GraphicsSettings::is_custom() const {
    return fields_table(*this) != fields_table(with_tier(tier));
}

void GraphicsSettings::sanitize() {
    Clamper clamper;
    visit_graphics_fields(*this, clamper);
    mesh_detail.medium_px = std::max(mesh_detail.medium_px, mesh_detail.coarse_px);
}

std::string write_graphics_settings(const GraphicsSettings& settings) {
    Table root;
    root.set("schema", Value(kSchema));
    root.set("kind", Value(std::string(kKind)));
    root.set("tier", Value(to_string(settings.tier)));
    Table fields = fields_table(settings);
    for (auto& entry : fields.entries) {
        root.entries.push_back(std::move(entry));
    }
    return codec::native::write_toml(root);
}

Result<GraphicsSettingsFile> read_graphics_settings(std::string_view text) {
    if (text.size() > kMaxFileBytes) {
        return make_error("graphics settings: file too large");
    }
    auto parsed = codec::native::parse_toml(text);
    if (!parsed) {
        return make_error("graphics settings: " + parsed.error().message);
    }
    const Table& root = *parsed;
    if (const std::string kind = root.get_string("kind"); !kind.empty() && kind != kKind) {
        return make_error("graphics settings: this is a \"" + kind + "\" file");
    }
    if (root.get_int("schema", kSchema) > kSchema) {
        return make_error("graphics settings: written by a newer version");
    }

    GraphicsSettingsFile out;
    GraphicsTier tier = GraphicsTier::High;
    if (const std::string name = root.get_string("tier"); !name.empty()) {
        if (const auto known = parse_graphics_tier(name)) {
            tier = *known;
        } else {
            out.warnings.push_back("tier: unknown name " + name + ", took high");
        }
    }
    out.settings = GraphicsSettings::for_tier(tier);
    Reader reader{root, out.warnings};
    visit_graphics_fields(out.settings, reader);
    out.settings.sanitize();
    return out;
}

GraphicsSettingsLoad load_graphics_settings(const std::filesystem::path& file) {
    GraphicsSettingsLoad out;
    std::error_code error;
    if (file.empty() || !std::filesystem::is_regular_file(file, error)) {
        return out;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        out.warnings.push_back("cannot read " + utf8(file));
        return out;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto read = read_graphics_settings(text);
    if (!read) {
        out.warnings.push_back(read.error().message + ", using the defaults");
        return out;
    }
    out.settings = std::move(read->settings);
    out.warnings = std::move(read->warnings);
    out.found = true;
    return out;
}

Result<void> save_graphics_settings(const std::filesystem::path& file, const GraphicsSettings& settings) {
    std::error_code error;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), error);
    }
    std::filesystem::path temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        const std::string text = write_graphics_settings(settings);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.flush();
        if (!out) {
            return make_error("cannot write " + utf8(temporary));
        }
    }
    std::filesystem::rename(temporary, file, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return make_error("cannot replace " + utf8(file));
    }
    return {};
}

} // namespace oe::render
