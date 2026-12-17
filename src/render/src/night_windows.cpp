#include "oe/render/night_windows.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <utility>

namespace oe::render {
namespace {

constexpr double kDay = 86400.0;
constexpr std::uint64_t kGolden = 0x9e3779b97f4a7c15ull;

// SplitMix64 (public domain): integer-only, so every machine draws the same numbers.
std::uint64_t mix64(std::uint64_t z) {
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

struct Rng {
    std::uint64_t state;
    // 0 <= value < 1, 24 bits (exact in a float).
    float unit() {
        state += kGolden;
        return static_cast<float>(mix64(state) >> 40) * (1.0f / 16777216.0f);
    }
};

// Seconds since noon: 0 at 12:00, 43200 at midnight, 86400 at the next noon.
double since_noon(double seconds) {
    double t = std::fmod(seconds - kDay / 2, kDay);
    return t < 0 ? t + kDay : t;
}

float smooth01(float x) {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3 - 2 * x);
}

// How lit a span is: faded in over kFadeIn and out over kFadeOut seconds.
constexpr float kFadeIn = 150, kFadeOut = 240;
float span_level(float t, float from, float to) {
    if (!(from < to)) {
        return 0;
    }
    return smooth01((t - from) / kFadeIn) * smooth01((to - t) / kFadeOut);
}

constexpr float kHour = 3600;
constexpr float kMidnightHours = 12; // since noon

// The colour temperatures of the lamps behind the glass, linear: tungsten, warm white, soft white
// and a cool one (a screen, a fluorescent tube).
struct Temperature {
    float share; // cumulative
    Vec3 color;
};
constexpr std::array<Temperature, 4> kTemperatures = {{
    {0.40f, {1.00f, 0.52f, 0.20f}},
    {0.72f, {1.00f, 0.70f, 0.40f}},
    {0.90f, {1.00f, 0.84f, 0.62f}},
    {1.01f, {0.74f, 0.86f, 1.00f}},
}};

std::uint32_t pack(Vec3 rgb, std::uint8_t alpha) {
    const auto byte = [](float v) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
    };
    return byte(rgb.x) | (byte(rgb.y) << 8) | (byte(rgb.z) << 16) | (std::uint32_t{alpha} << 24);
}

// What a vertex's colour carries: half the design colour times the setting's brightness (the
// material scales it up again, so that a window can be brighter than the display's white).
Vec3 vertex_rgb(Vec3 color, float brightness) {
    return {color.x * brightness * 0.5f, color.y * brightness * 0.5f, color.z * brightness * 0.5f};
}

} // namespace

bool window_is_door(float sill, float full_height) {
    return sill < kDoorSill && full_height > kDoorHeight;
}

std::uint64_t window_map_seed(std::string_view map_name) {
    const std::size_t slash = map_name.find_last_of("/\\:");
    if (slash != std::string_view::npos) {
        map_name.remove_prefix(slash + 1);
    }
    const std::size_t dot = map_name.find_last_of('.');
    if (dot != std::string_view::npos && dot > 0) {
        map_name = map_name.substr(0, dot);
    }
    std::uint64_t h = 14695981039346656037ull; // FNV-1a
    for (const char c : map_name) {
        const char lower = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
        h = (h ^ static_cast<unsigned char>(lower)) * 1099511628211ull;
    }
    return h;
}

model::DayCycle window_cycle(const model::DayCycle& cycle) {
    const model::DayCycle plain; // 18:00 to 07:00
    const double dusk = since_noon(cycle.night_from), dawn = since_noon(cycle.night_to);
    if (!(dusk < dawn) || dawn - dusk < 4 * kHour || cycle.night_from < 0 || cycle.night_to < 0) {
        return plain;
    }
    return cycle;
}

WindowPlan plan_window(std::uint64_t map_seed, std::uint32_t building, std::uint32_t index,
                       const model::DayCycle& cycle) {
    const model::DayCycle c = window_cycle(cycle);
    const auto dusk = static_cast<float>(since_noon(c.night_from));
    const auto dawn = static_cast<float>(since_noon(c.night_to));
    const std::uint64_t building_hash = mix64(map_seed ^ ((std::uint64_t{building} + 1) * kGolden));
    // A building tends to go to bed together: its windows share a shift of up to 25 minutes.
    const float shift = (Rng{building_hash}.unit() * 2 - 1) * 1500.0f;
    Rng r{mix64(building_hash ^ ((std::uint64_t{index} + 1) * 0xd1b54a32d192ed03ull))};

    WindowPlan p;
    p.rank = r.unit();
    // On from dusk, spread over about an hour (starting a little before the sky is dark).
    p.on_from = dusk - 900.0f + r.unit() * 4500.0f;
    const float category = r.unit();
    const float a = r.unit(), b = r.unit();
    const float midnight = kMidnightHours * kHour;
    // Most go dark between 23:00 and 01:00, in a triangle around midnight.
    const float main_off = midnight - kHour + (a + b) * 0.5f * 2 * kHour + shift;
    float off = main_off;
    if (category < 0.06f) { // a few stay on all night, into the morning
        off = dawn + 1500.0f;
    } else if (category < 0.12f) { // some are early to bed
        off = p.on_from + 2700.0f + a * 10800.0f;
    } else if (category < 0.82f) {
        off = main_off;
    } else if (category < 0.92f) { // some sit up late
        off = midnight + kHour + a * 9000.0f + shift;
    } else { // a few come on again before dawn
        off = main_off;
        p.on_again = dawn - 9000.0f + b * 5400.0f;
        p.off_again = dawn + 900.0f + a * 900.0f;
    }
    p.off_at = std::max(off, p.on_from + 1200.0f);
    if (p.off_again > p.on_again && p.on_again < p.off_at + 1800.0f) {
        p.on_again = p.off_again = 0; // not enough dark between: it never went off
    }
    const float kind = r.unit();
    p.color = kTemperatures.back().color;
    for (const Temperature& t : kTemperatures) {
        if (kind < t.share) {
            p.color = t.color;
            break;
        }
    }
    const float u = r.unit();
    const float bright = 0.55f + 0.45f * u * u; // a few much brighter than most
    p.color = {p.color.x * bright, p.color.y * bright, p.color.z * bright};
    return p;
}

float window_level(const WindowPlan& plan, double seconds) {
    const auto t = static_cast<float>(since_noon(seconds));
    return std::max(span_level(t, plan.on_from, plan.off_at), span_level(t, plan.on_again, plan.off_again));
}

bool windows_may_be_lit(const model::DayCycle& cycle, double seconds) {
    const model::DayCycle c = window_cycle(cycle);
    const double t = since_noon(seconds);
    return t >= since_noon(c.night_from) - 1800.0 && t <= since_noon(c.night_to) + 2400.0;
}

// ---- NightWindowSet -----------------------------------------------------------------------------

void NightWindowSet::reset(std::string_view map_name, const model::DayCycle& cycle) {
    *this = NightWindowSet{};
    seed_ = window_map_seed(map_name);
    cycle_ = window_cycle(cycle);
}

std::size_t NightWindowSet::add_building(std::uint32_t building, std::span<const WindowRect> windows) {
    std::size_t kept = 0;
    for (std::uint32_t i = 0; i < windows.size(); ++i) {
        const WindowRect& rect = windows[i];
        if (window_is_door(rect.above_base - rect.half_height, 2 * rect.half_height)) {
            ++doors_;
            continue;
        }
        Placed w;
        w.rect = rect;
        w.building = building;
        w.index = i;
        w.plan = plan_window(seed_, building, i, cycle_);
        windows_.push_back(w);
        ++kept;
    }
    built_ = false;
    return kept;
}

void NightWindowSet::build() {
    cells_.clear();
    reach_ = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
    // Cells in the order of their grid position, so the same map always builds the same cells.
    std::map<std::pair<std::int32_t, std::int32_t>, std::vector<std::uint32_t>> grid;
    for (std::uint32_t i = 0; i < windows_.size(); ++i) {
        const Vec3& c = windows_[i].rect.center;
        grid[{static_cast<std::int32_t>(std::floor(c.x / kCell)), static_cast<std::int32_t>(std::floor(c.y / kCell))}]
            .push_back(i);
        const WindowRect& r = windows_[i].rect;
        if (r.above_base <= kGroundHeight) {
            reach_.min = {std::min(reach_.min.x, c.x - kGroundRange), std::min(reach_.min.y, c.y - kGroundRange),
                          std::min(reach_.min.z, c.z)};
            reach_.max = {std::max(reach_.max.x, c.x + kGroundRange), std::max(reach_.max.y, c.y + kGroundRange),
                          std::max(reach_.max.z, c.z)};
        }
    }
    for (auto& [key, members] : grid) {
        Cell cell;
        cell.bounds = {{1e30f, 1e30f, 1e30f}, {-1e30f, -1e30f, -1e30f}};
        cell.windows = std::move(members);
        cell.vertices.resize(cell.windows.size() * 4);
        cell.indices.reserve(cell.windows.size() * 6);
        const auto cell_index = static_cast<std::uint32_t>(cells_.size());
        for (std::uint32_t slot = 0; slot < cell.windows.size(); ++slot) {
            Placed& w = windows_[cell.windows[slot]];
            w.cell = cell_index;
            w.slot = slot;
            window_quad(w.rect, vertex_rgb(w.plan.color, 1.0f), 0, &cell.vertices[std::size_t{slot} * 4]);
            for (std::uint32_t k : kWindowQuadIndices) {
                cell.indices.push_back(slot * 4 + k);
            }
            for (std::uint32_t k = 0; k < 4; ++k) {
                const Vec3& p = cell.vertices[std::size_t{slot} * 4 + k].position;
                cell.bounds.min = {std::min(cell.bounds.min.x, p.x), std::min(cell.bounds.min.y, p.y),
                                   std::min(cell.bounds.min.z, p.z)};
                cell.bounds.max = {std::max(cell.bounds.max.x, p.x), std::max(cell.bounds.max.y, p.y),
                                   std::max(cell.bounds.max.z, p.z)};
            }
        }
        cell.changed = true; // never taken yet
        cells_.push_back(std::move(cell));
    }
    levels_.assign(windows_.size(), 0);
    lit_count_ = 0;
    last_brightness_ = -1;
    dirty_ = true;
    built_ = true;
}

void NightWindowSet::set_dark_buildings(std::vector<std::uint32_t> sorted) {
    if (sorted != dark_) {
        dark_ = std::move(sorted);
        dirty_ = true;
    }
}

void NightWindowSet::mark_taken() {
    for (Cell& c : cells_) {
        c.changed = false;
    }
}

bool NightWindowSet::update(double seconds, const NightWindowSettings& s) {
    if (!built_) {
        return false;
    }
    const bool same = s.on == last_on_ && s.density == last_density_ && s.brightness == last_brightness_ &&
                      s.ground_light == last_ground_;
    if (!dirty_ && same && std::fabs(seconds - last_seconds_) < 10.0) {
        return false;
    }
    const bool active = s.on && windows_may_be_lit(cycle_, seconds);
    const bool force = dirty_ || !same;
    const bool recolour = s.brightness != last_brightness_;
    last_seconds_ = seconds;
    last_on_ = s.on;
    last_density_ = s.density;
    last_brightness_ = s.brightness;
    last_ground_ = s.ground_light;
    dirty_ = false;
    if (!active && lit_count_ == 0 && !recolour) {
        update_ground(seconds, s, active, force); // clears the lamps if there were any
        return false;                              // daytime: nothing lit and nothing to draw
    }
    bool changed = false;
    lit_count_ = 0;
    for (std::uint32_t i = 0; i < windows_.size(); ++i) {
        Placed& w = windows_[i];
        std::uint8_t level = 0;
        if (active && w.plan.rank < s.density && !std::binary_search(dark_.begin(), dark_.end(), w.building)) {
            level = static_cast<std::uint8_t>(std::lround(std::clamp(window_level(w.plan, seconds), 0.0f, 1.0f) * 255.0f));
        }
        lit_count_ += level != 0;
        if (level == levels_[i] && !recolour) {
            continue;
        }
        levels_[i] = level;
        Cell& cell = cells_[w.cell];
        Vertex* v = &cell.vertices[std::size_t{w.slot} * 4];
        const std::uint32_t color = pack(vertex_rgb(w.plan.color, s.brightness), level);
        for (int k = 0; k < 4; ++k) {
            v[k].color = color;
        }
        cell.changed = true;
        changed = true;
    }
    update_ground(seconds, s, active, force);
    return changed;
}

void NightWindowSet::update_ground(double seconds, const NightWindowSettings& s, bool active, bool force) {
    if (!s.ground_light || !active) {
        if (!lamps_.empty()) {
            lamps_.clear();
            ++lamps_revision_;
        }
        ground_step_ = -1;
        return;
    }
    const double step = std::floor(seconds / kGroundStep);
    if (step == ground_step_ && !force) {
        return;
    }
    ground_step_ = step;
    const double at = step * kGroundStep + 0.5 * kGroundStep;
    constexpr float kLampIntensity = kGroundStrength * 0.1025f * kGroundRange * kGroundRange; // as lights.cpp
    std::vector<LampGpu> next;
    for (const Placed& w : windows_) {
        if (w.rect.above_base > kGroundHeight || !(w.plan.rank < s.density) ||
            std::binary_search(dark_.begin(), dark_.end(), w.building) || window_level(w.plan, at) < 0.5f) {
            continue;
        }
        LampGpu l;
        l.position[0] = w.rect.center.x + w.rect.normal.x * 40;
        l.position[1] = w.rect.center.y + w.rect.normal.y * 40;
        l.position[2] = w.rect.center.z;
        l.range = kGroundRange;
        l.color[0] = w.plan.color.x * kLampIntensity;
        l.color[1] = w.plan.color.y * kLampIntensity;
        l.color[2] = w.plan.color.z * kLampIntensity;
        next.push_back(l);
    }
    const auto same = [](const LampGpu& a, const LampGpu& b) {
        return std::equal(a.position, a.position + 3, b.position) && a.range == b.range &&
               std::equal(a.color, a.color + 3, b.color);
    };
    if (next.size() != lamps_.size() || !std::equal(next.begin(), next.end(), lamps_.begin(), same)) {
        lamps_ = std::move(next);
        ++lamps_revision_;
    }
}

void window_quad(const WindowRect& rect, Vec3 color, std::uint8_t level, Vertex out[4]) {
    const Vec3 n = rect.normal;
    const Vec3 across{-n.y, n.x, 0}; // to the right, seen from outside
    const float hw = rect.half_width * NightWindowSet::kInsetWidth;
    const float hh = rect.half_height * NightWindowSet::kInsetHeight;
    const Vec3 c{rect.center.x + n.x * NightWindowSet::kLift, rect.center.y + n.y * NightWindowSet::kLift,
                 rect.center.z};
    const std::uint32_t packed = pack(color, level);
    const Vec2 uv[4] = {{0, 0}, {0, 1}, {1, 1}, {1, 0}};
    const float sx[4] = {-1, -1, 1, 1}, sz[4] = {1, -1, -1, 1}; // top left, bottom left, bottom right, top right
    for (int k = 0; k < 4; ++k) {
        out[k].position = {c.x + across.x * hw * sx[k], c.y + across.y * hw * sx[k], c.z + hh * sz[k]};
        out[k].normal = n;
        out[k].uv = uv[k];
        out[k].color = packed;
    }
}

std::vector<std::uint8_t> window_glow_image(std::uint32_t size) {
    size = std::max<std::uint32_t>(size, 4);
    std::vector<std::uint8_t> rgba(std::size_t{size} * size * 4);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(size);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(size);
            const float edge = std::min({u, 1 - u, v, 1 - v});
            const float alpha = smooth01((edge - 0.02f) / 0.10f);
            // Brighter towards the middle and a little below it, dimmer at the sides and top.
            const float du = (u - 0.5f) * 2, dv = (v - 0.62f) * 2;
            float shade = 1.0f - 0.28f * std::min(1.0f, du * du * 0.7f + dv * dv * 0.5f);
            if (std::fabs(u - 0.5f) < 0.018f) { // the bar between two panes
                shade *= 0.55f;
            }
            const auto byte = static_cast<std::uint8_t>(std::lround(std::clamp(shade, 0.0f, 1.0f) * 255.0f));
            std::uint8_t* p = &rgba[(std::size_t{y} * size + x) * 4];
            p[0] = p[1] = p[2] = byte;
            p[3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0f));
        }
    }
    return rgba;
}

} // namespace oe::render
