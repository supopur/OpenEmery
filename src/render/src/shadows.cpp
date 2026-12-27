#include "oe/render/shadows.hpp"

#include "oe/render/culling.hpp"
#include "oe/render/math.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numbers>
#include <string>

namespace oe::render {
namespace {

constexpr float kDegrees = std::numbers::pi_v<float> / 180.0f;
constexpr std::uint32_t kRecentFrames = 30; // tiles rendered this recently are marked in the debug view
constexpr float kNormalOffsetTexels = 1.5f;
constexpr float kDepthBiasTexels = 1.0f;
constexpr float kBlendBand = 0.05f; // fraction of a window over which a level blends into the next

std::int32_t floor_div(float v) {
    return static_cast<std::int32_t>(std::floor(v));
}

std::int32_t wrap(std::int32_t v, std::int32_t n) {
    const std::int32_t m = v % n;
    return m < 0 ? m + n : m;
}

std::int64_t tile_key(std::int32_t x, std::int32_t y) {
    return static_cast<std::int64_t>((static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
                                     static_cast<std::uint32_t>(y));
}

void tile_of_key(std::int64_t key, std::int32_t& x, std::int32_t& y) {
    const auto u = static_cast<std::uint64_t>(key);
    x = static_cast<std::int32_t>(static_cast<std::uint32_t>(u >> 32));
    y = static_cast<std::int32_t>(static_cast<std::uint32_t>(u & 0xffffffffu));
}

// ceil(log2(x)) for x > 0 without a logarithm: x = m * 2^e with m in [0.5, 1).
int ceil_log2(float x) {
    int e = 0;
    const float m = std::frexp(x, &e);
    return m == 0.5f ? e - 1 : e;
}

// OE_SHADOW_TUNE="key=value,...": overrides of a quality's fields, to measure them one at a time.
void apply_tuning(ShadowConfig& c) {
    const char* env = std::getenv("OE_SHADOW_TUNE");
    if (!env || !*env) {
        return;
    }
    const std::string text = env;
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t end = text.find(',', pos);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string item = text.substr(pos, end - pos);
        pos = end + 1;
        const std::size_t eq = item.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = item.substr(0, eq);
        const float v = static_cast<float>(std::atof(item.c_str() + eq + 1));
        const auto u = static_cast<std::uint32_t>(std::max(v, 0.0f));
        if (key == "dyn_res") {
            c.dynamic_resolution = u;
        } else if (key == "dyn_taps") {
            c.dynamic_filter_taps = u;
        } else if (key == "dyn_interval") {
            c.dynamic_interval = std::max(u, 1u);
        } else if (key == "dyn_min_radius") {
            c.dynamic_min_radius = v;
        } else if (key == "dyn_min_px") {
            c.dynamic_min_pixels = v;
        } else if (key == "dyn_alpha") {
            c.dynamic_alpha_test = v > 0.5f;
        } else if (key == "budget") {
            c.tile_budget = std::max(u, 1u);
        } else if (key == "taps") {
            c.filter_taps = u;
        } else if (key == "tpp") {
            c.texels_per_pixel = std::max(v, 0.1f);
        }
    }
}

void put(float* dst, Vec3 v, float w) {
    dst[0] = v.x;
    dst[1] = v.y;
    dst[2] = v.z;
    dst[3] = w;
}

} // namespace

const char* to_string(ShadowQuality quality) {
    switch (quality) {
    case ShadowQuality::Off:
        return "off";
    case ShadowQuality::Low:
        return "low";
    case ShadowQuality::High:
        return "high";
    }
    return "?";
}

ShadowConfig ShadowConfig::for_quality(ShadowQuality quality) {
    ShadowConfig c;
    switch (quality) {
    case ShadowQuality::Off:
        c.levels = 0;
        break;
    case ShadowQuality::Low:
        c.resolution = 1024;
        c.levels = 5;
        c.level0_extent = 4096;
        c.min_caster_texels = 1.5f;
        c.tile_budget = 12;
        c.sun_step_degrees = 1.0f;
        c.filter_taps = 4;
        c.texels_per_pixel = 2;
        // The dynamic layer at Low: half the cache's size (512²), redrawn every second frame, no
        // people-sized casters (a bounding radius under 1.5 m), alpha-tested parts as solid.
        c.dynamic_resolution = 512;
        c.dynamic_filter_taps = 4;
        c.dynamic_interval = 2;
        c.dynamic_min_radius = 100;
        c.dynamic_min_pixels = 2.5f;
        c.dynamic_alpha_test = false;
        break;
    case ShadowQuality::High:
        // The cache's defaults; the dynamic layer at half size (1024²: 3 cm texels at the finest
        // level), 4 taps, every frame (a car's shadow must not trail it), casters under 1.2 pixels
        // skipped.
        c.dynamic_resolution = 1024;
        c.dynamic_filter_taps = 4;
        c.dynamic_min_pixels = 1.2f;
        break;
    }
    apply_tuning(c);
    return c;
}

LightBasis light_basis(Vec3 direction) {
    LightBasis b;
    b.forward = normalize(direction);
    if (length(b.forward) < 0.5f) {
        b.forward = {0, 0, -1};
    }
    b.right = cross(b.forward, Vec3{0, 0, 1});
    if (length(b.right) < 1e-3f) { // straight down or up
        b.right = {1, 0, 0};
    }
    b.right = normalize(b.right);
    b.up = cross(b.right, b.forward);
    return b;
}

Vec3 quantize_direction(Vec3 direction, float step_degrees) {
    const Vec3 to_sun = normalize(direction) * -1.0f;
    const float step = std::max(step_degrees, 0.01f) * kDegrees;
    const float azimuth = std::round(std::atan2(to_sun.y, to_sun.x) / step) * step;
    const float elevation = std::round(std::asin(std::clamp(to_sun.z, -1.0f, 1.0f)) / step) * step;
    const float ce = std::cos(elevation);
    return Vec3{ce * std::cos(azimuth), ce * std::sin(azimuth), std::sin(elevation)} * -1.0f;
}

ShadowRender& ShadowFrame::add_render() {
    if (render_count == renders.size()) {
        renders.emplace_back();
    }
    ShadowRender& r = renders[render_count++];
    r.list.clear();
    return r;
}

void SunShadows::configure(ShadowQuality quality) {
    configure(ShadowConfig::for_quality(quality), quality);
}

void SunShadows::configure(const ShadowConfig& config, ShadowQuality quality) {
    config_ = config;
    config_.levels = std::min(config_.levels, kMaxShadowLevels);
    config_.tiles = std::clamp(config_.tiles, 1u, kMaxShadowTiles);
    config_.resolution = std::max(config_.resolution / config_.tiles, 1u) * config_.tiles;
    quality_ = config_.levels == 0 ? ShadowQuality::Off : quality;
    for (auto& s : sets_) {
        s.live = false;
    }
    current_ = 0;
    rebaking_ = false;
    fade_ = 0;
    first_level_ = 0;
    for (auto& d : dynamic_state_) {
        d.valid = false;
    }
}

void SunShadows::set_world_bounds(const Aabb& bounds) {
    if (bounds == world_) {
        return;
    }
    world_ = bounds;
    for (auto& s : sets_) {
        s.live = false; // the depth range changes: bake again
    }
    rebaking_ = false;
    fade_ = 0;
}

void SunShadows::start_set(std::uint32_t set, Vec3 sun) {
    Set& s = sets_[set];
    s.live = true;
    s.sun = sun;
    s.basis = light_basis(sun);
    float lo = 1e30f, hi = -1e30f;
    for (int i = 0; i < 8; ++i) {
        const Vec3 c{i & 1 ? world_.max.x : world_.min.x, i & 2 ? world_.max.y : world_.min.y,
                     i & 4 ? world_.max.z : world_.min.z};
        const float d = dot(s.basis.forward, c);
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }
    const float pad = (hi - lo) * 0.02f + 256;
    s.depth_min = lo - pad;
    s.depth_scale = 1 / std::max(hi - lo + 2 * pad, 1.0f);
    for (auto& l : s.levels) {
        l.placed = false;
        l.held.fill(kNoTile);
        l.rendered.fill(0);
        l.outdated = 0;
    }
}

void SunShadows::place_windows(Set& s, Vec3 focus) {
    const auto t = static_cast<std::int32_t>(config_.tiles);
    const float half = static_cast<float>(t) * 0.5f;
    for (std::uint32_t k = 0; k < config_.levels; ++k) {
        Level& l = s.levels[k];
        const float ts = config_.tile_size(k);
        const float cx = dot(s.basis.right, focus) / ts;
        const float cy = dot(s.basis.up, focus) / ts;
        // Re-centered only when the focus is more than 3/4 tile off the center, so
        // that a focus moving back and forth over a tile edge does not re-render.
        if (!l.placed || std::abs(cx - (static_cast<float>(l.window.x) + half)) > 0.75f) {
            l.window.x = static_cast<std::int32_t>(std::lround(cx)) - t / 2;
        }
        if (!l.placed || std::abs(cy - (static_cast<float>(l.window.y) + half)) > 0.75f) {
            l.window.y = static_cast<std::int32_t>(std::lround(cy)) - t / 2;
        }
        l.placed = true;
    }
}

SunShadows::Window SunShadows::window(std::uint32_t set, std::uint32_t level) const {
    return sets_[set & 1].levels[std::min(level, kMaxShadowLevels - 1)].window;
}

bool SunShadows::tile_valid(std::uint32_t set, std::uint32_t level, std::int32_t wx, std::int32_t wy) const {
    if (set > 1 || level >= config_.levels || !sets_[set].live) {
        return false;
    }
    const auto t = static_cast<std::int32_t>(config_.tiles);
    const Level& l = sets_[set].levels[level];
    if (!l.placed || wx < l.window.x || wy < l.window.y || wx >= l.window.x + t || wy >= l.window.y + t) {
        return false;
    }
    return l.held[static_cast<std::size_t>(wrap(wy, t) * t + wrap(wx, t))] == tile_key(wx, wy);
}

Vec3 SunShadows::to_light(std::uint32_t set, Vec3 p) const {
    const Set& s = sets_[set & 1];
    return {dot(s.basis.right, p), dot(s.basis.up, p), dot(s.basis.forward, p)};
}

void SunShadows::invalidate_in(Set& s, const Vec4& sphere, bool keep_showing) {
    const Vec3 c{sphere.x, sphere.y, sphere.z};
    const float lx = dot(s.basis.right, c), ly = dot(s.basis.up, c), r = sphere.w;
    for (std::uint32_t k = 0; k < config_.levels; ++k) {
        if (r < config_.texel(k) * config_.min_caster_texels) {
            continue; // too small to be drawn in this level (schedule())
        }
        const float ts = config_.tile_size(k);
        const std::int32_t x0 = floor_div((lx - r) / ts), x1 = floor_div((lx + r) / ts);
        const std::int32_t y0 = floor_div((ly - r) / ts), y1 = floor_div((ly + r) / ts);
        for (std::size_t tile = 0; tile < s.levels[k].held.size(); ++tile) {
            TileKey& key = s.levels[k].held[tile];
            if (key == kNoTile) {
                continue;
            }
            std::int32_t wx = 0, wy = 0;
            tile_of_key(key, wx, wy);
            if (wx >= x0 && wx <= x1 && wy >= y0 && wy <= y1) {
                if (keep_showing) {
                    s.levels[k].outdated |= std::uint64_t{1} << tile;
                } else {
                    key = kNoTile;
                }
            }
        }
    }
}

void SunShadows::invalidate(const Vec4& sphere) {
    for (auto& s : sets_) {
        if (s.live) {
            invalidate_in(s, sphere, false);
        }
    }
}

void SunShadows::outdate(const Vec4& sphere) {
    for (auto& s : sets_) {
        if (s.live) {
            invalidate_in(s, sphere, true);
        }
    }
}

void SunShadows::outdate_all() {
    for (auto& s : sets_) {
        for (auto& l : s.levels) {
            l.outdated = ~std::uint64_t{0};
        }
    }
}

void SunShadows::renew_outdated(Set& s, std::uint32_t budget) {
    constexpr std::uint32_t kPerFrame = 2;
    std::array<std::uint8_t, 64> dirty{};
    std::uint32_t missing = 0;
    for (std::uint32_t k = first_level_; k < config_.levels; ++k) {
        missing += dirty_tiles(s, k, dirty);
    }
    for (std::uint32_t n = 0; n < kPerFrame && missing + n < budget; ++n) {
        Level* level = nullptr;
        std::size_t oldest = 0;
        for (std::uint32_t k = first_level_; k < config_.levels; ++k) {
            Level& l = s.levels[k];
            for (std::uint64_t left = l.outdated; left != 0; left &= left - 1) {
                const auto tile = static_cast<std::size_t>(std::countr_zero(left));
                if (l.held[tile] != kNoTile && (!level || l.rendered[tile] < level->rendered[oldest])) {
                    level = &l;
                    oldest = tile;
                }
            }
        }
        if (!level) {
            return;
        }
        level->held[oldest] = kNoTile; // schedule() draws it in this frame
        level->outdated &= ~(std::uint64_t{1} << oldest);
    }
}

void SunShadows::invalidate_all() {
    for (auto& s : sets_) {
        for (auto& l : s.levels) {
            l.held.fill(kNoTile);
        }
    }
}

std::uint32_t SunShadows::dirty_tiles(const Set& s, std::uint32_t level,
                                      std::array<std::uint8_t, 64>& dirty) const {
    const auto t = static_cast<std::int32_t>(config_.tiles);
    const Level& l = s.levels[level];
    std::uint32_t n = 0;
    for (std::int32_t j = 0; j < t; ++j) {
        for (std::int32_t i = 0; i < t; ++i) {
            const std::int32_t wx = l.window.x + i, wy = l.window.y + j;
            const bool d =
                l.held[static_cast<std::size_t>(wrap(wy, t) * t + wrap(wx, t))] != tile_key(wx, wy);
            dirty[static_cast<std::size_t>(j * t + i)] = d ? 1 : 0;
            n += d ? 1 : 0;
        }
    }
    return n;
}

std::uint32_t SunShadows::missing_tiles(std::uint32_t set) const {
    if (set > 1 || !sets_[set].live) {
        return 0;
    }
    std::array<std::uint8_t, 64> dirty{};
    std::uint32_t n = 0;
    for (std::uint32_t k = first_level_; k < config_.levels; ++k) {
        n += dirty_tiles(sets_[set], k, dirty);
    }
    return n;
}

Mat4 SunShadows::rect_projection(const Set& s, float x0, float y0, float x1, float y1, float depth_min,
                                 float depth_scale) const {
    // x: x0..x1 to -1..1; y: y0..y1 to 1..-1, so that texture rows grow with light-space y;
    // depth: (forward . p - depth_min) * depth_scale.
    const float a = 2 / (x1 - x0), b = -2 / (y1 - y0);
    const LightBasis& L = s.basis;
    Mat4 m;
    m.m[0] = {a * L.right.x, a * L.right.y, a * L.right.z, -a * x0 - 1};
    m.m[1] = {b * L.up.x, b * L.up.y, b * L.up.z, -b * y0 + 1};
    m.m[2] = {depth_scale * L.forward.x, depth_scale * L.forward.y, depth_scale * L.forward.z,
              -depth_min * depth_scale};
    m.m[3] = {0, 0, 0, 1};
    return m;
}

std::uint32_t SunShadows::schedule(std::uint32_t set, std::uint32_t budget, InstanceSet& instances,
                                   ShadowFrame& out) {
    Set& s = sets_[set];
    const auto t = static_cast<std::int32_t>(config_.tiles);
    const std::uint32_t tile_px = config_.resolution / config_.tiles;
    std::uint32_t used = 0;
    std::array<std::uint8_t, 64> dirty{};
    // Coarsest level first: coarse levels are the fallback of the finer ones and
    // cover everything quickly; finer ones refine it.
    for (std::uint32_t k = config_.levels; k-- > first_level_ && used < budget;) {
        if (dirty_tiles(s, k, dirty) == 0) {
            continue;
        }
        Level& l = s.levels[k];
        const float ts = config_.tile_size(k);
        // Rectangles of dirty tiles that do not cross the texture's edges (where
        // the toroidal addressing wraps), greedily: extend right, then down.
        for (std::int32_t j = 0; j < t && used < budget; ++j) {
            for (std::int32_t i = 0; i < t && used < budget; ++i) {
                if (!dirty[static_cast<std::size_t>(j * t + i)]) {
                    continue;
                }
                const std::int32_t tx0 = wrap(l.window.x + i, t), ty0 = wrap(l.window.y + j, t);
                std::int32_t w = 1;
                while (i + w < t && tx0 + w < t && dirty[static_cast<std::size_t>(j * t + i + w)]) {
                    ++w;
                }
                std::int32_t h = 1;
                auto row_dirty = [&](std::int32_t row) {
                    for (std::int32_t c = i; c < i + w; ++c) {
                        if (!dirty[static_cast<std::size_t>(row * t + c)]) {
                            return false;
                        }
                    }
                    return true;
                };
                while (j + h < t && ty0 + h < t && row_dirty(j + h)) {
                    ++h;
                }
                const auto remaining = static_cast<std::int32_t>(budget - used);
                w = std::min(w, remaining);
                h = std::max(1, std::min(h, remaining / w));
                for (std::int32_t y = j; y < j + h; ++y) {
                    for (std::int32_t x = i; x < i + w; ++x) {
                        dirty[static_cast<std::size_t>(y * t + x)] = 0;
                        const auto texture_tile =
                            static_cast<std::size_t>(wrap(l.window.y + y, t) * t + wrap(l.window.x + x, t));
                        l.held[texture_tile] = tile_key(l.window.x + x, l.window.y + y);
                        l.rendered[texture_tile] = frame_;
                        l.outdated &= ~(std::uint64_t{1} << texture_tile);
                    }
                }
                used += static_cast<std::uint32_t>(w * h);

                const float x0 = static_cast<float>(l.window.x + i) * ts;
                const float y0 = static_cast<float>(l.window.y + j) * ts;
                ShadowRender& r = out.add_render();
                r.target = ShadowRender::Target::Cache;
                r.set = set;
                r.level = k;
                r.x = static_cast<std::uint32_t>(tx0) * tile_px;
                r.y = static_cast<std::uint32_t>(ty0) * tile_px;
                r.width = static_cast<std::uint32_t>(w) * tile_px;
                r.height = static_cast<std::uint32_t>(h) * tile_px;
                r.view_projection =
                    rect_projection(s, x0, y0, x0 + static_cast<float>(w) * ts,
                                    y0 + static_cast<float>(h) * ts, s.depth_min, s.depth_scale);
                CullFilter filter;
                filter.dynamics = false;
                filter.shadow_casters = true;
                filter.min_radius = config_.texel(k) * config_.min_caster_texels;
                instances.cull(frustum_from(r.view_projection), r.list, filter);
                ++out.stats.cache_renders;
                out.stats.cache_tiles += static_cast<std::uint32_t>(w * h);
                out.stats.cache_casters += static_cast<std::uint32_t>(r.list.instances.size());
            }
        }
    }
    return used;
}

void SunShadows::prepare(const ShadowView& view, InstanceSet& instances, ShadowFrame& out) {
    out.render_count = 0;
    out.stats = {};
    out.quality = quality_;
    changes_.clear();
    const bool listed = instances.take_static_changes(changes_);
    if (quality_ == ShadowQuality::Off) {
        out.levels = 0;
        out.uniforms = {};
        return;
    }
    out.resolution = config_.resolution;
    out.levels = config_.levels;
    ++frame_;

    if (!listed) {
        invalidate_all();
    } else {
        for (const Vec4& c : changes_) {
            invalidate(c);
        }
    }
    changes_.clear();
    if (!instances.take_waiting_changes(changes_)) {
        outdate_all();
    } else {
        for (const Vec4& c : changes_) {
            outdate(c);
        }
    }

    // Sun: start the cache, cross-fade, or bake a new direction into the other set.
    const std::uint32_t other = current_ ^ 1;
    const Vec3 sun = quantize_direction(view.sun_direction, config_.sun_step_degrees);
    if (!sets_[current_].live) {
        start_set(current_, sun);
    }
    if (fade_ > 0) {
        fade_ -= static_cast<float>(view.dt / std::max(config_.fade_seconds, 1e-3f));
        if (fade_ <= 0) {
            fade_ = 0;
            sets_[other].live = false;
        }
    }
    if (!rebaking_ && fade_ == 0 && !(sun == sets_[current_].sun)) {
        start_set(other, sun);
        rebaking_ = true;
    }

    // The finest level in use: as fine as the nearest ground needs, with some
    // hysteresis so that zooming back and forth does not flip it.
    const float needed = view.near_distance * view.pixel_angle / std::max(config_.texels_per_pixel, 0.1f);
    std::uint32_t want = 0;
    while (want + 1 < config_.levels && config_.texel(want) < needed) {
        ++want;
    }
    if (want < first_level_ || config_.texel(first_level_) < needed * 0.5f) {
        first_level_ = want;
    }

    place_windows(sets_[current_], view.focus);
    if (rebaking_) {
        place_windows(sets_[other], view.focus);
    }
    renew_outdated(sets_[current_], config_.tile_budget);
    const std::uint32_t used = schedule(current_, config_.tile_budget, instances, out);
    if (rebaking_) {
        const std::uint32_t budget = std::max(config_.tile_budget - std::min(used, config_.tile_budget),
                                              std::max(config_.tile_budget / 4, 1u));
        schedule(other, budget, instances, out);
        if (missing_tiles(other) == 0) {
            current_ = other;
            fade_ = 1;
            rebaking_ = false;
        }
    }
    out.stats.missing_tiles = missing_tiles(current_);
    out.stats.rebaking = rebaking_;
    out.stats.fading = fade_ > 0;

    prepare_dynamic(view, instances, out);

    out.current_set = current_;
    out.old_set = current_ ^ 1;
    fill_uniforms(view, out);
}

std::uint32_t SunShadows::footprint_level(const ShadowView& view, float distance) const {
    // As shadow_first_level() in shadows.glsl.
    const float ratio = distance * view.pixel_angle / (config_.texels_per_pixel * config_.texel(0));
    const int k = ceil_log2(std::max(ratio, 1e-6f));
    return std::max(first_level_, static_cast<std::uint32_t>(std::clamp(k, 0, 31)));
}

void SunShadows::prepare_dynamic(const ShadowView& view, InstanceSet& instances, ShadowFrame& out) {
    // Every level in use gets a render with the current set's window; casters go
    // only where the shader can sample their shadow:
    // - the shadow can fall into the view (the bounding sphere swept along the light);
    // - from the finest level the shader uses at the nearest point of the shadow,
    //   up to the first level whose window holds the whole shadow away from its
    //   edges, at a distance where that level is used everywhere in the shadow.
    // The shadow of a caster has its light-space x, y: that is what windows hold.
    //
    // With `dynamic_interval` > 1 a level is redrawn only every that many frames (staggered by level)
    // and shown unchanged in between, with the uniforms it was drawn with. A level is always redrawn
    // when its window or the sun changed or it was not drawn before.
    const Set& cur = sets_[current_];
    const std::uint32_t interval = std::max(config_.dynamic_interval, 1u);
    const std::uint32_t dyn_res = config_.dynamic_res();
    out.dynamic_resolution = dyn_res;
    out.dynamic_alpha_test = config_.dynamic_alpha_test;
    out.dynamic_retained = false;
    for (std::uint32_t k = 0; k < kMaxShadowLevels; ++k) {
        std::fill(std::begin(out.uniforms.dynamic[k]), std::end(out.uniforms.dynamic[k]), 0.0f);
        std::fill(std::begin(out.uniforms.occupancy[k]), std::end(out.uniforms.occupancy[k]), 0u);
        dynamic_range_[k] = AxisRange{cur.basis.forward};
        dynamic_render_[k] = SIZE_MAX;
    }
    std::array<bool, kMaxShadowLevels> update{};
    std::array<std::array<std::uint32_t, kOccupancyWords>, kMaxShadowLevels> occupancy{};
    for (std::uint32_t k = 0; k < config_.levels; ++k) {
        DynamicLevel& d = dynamic_state_[k];
        if (k < first_level_) {
            d.valid = false; // not in use: its contents will be stale when it is
            continue;
        }
        const Window w = cur.levels[k].window;
        const bool same = d.valid && d.window.x == w.x && d.window.y == w.y && d.sun == cur.sun;
        update[k] = interval <= 1 || !same || (frame_ + k) % interval == 0;
    }
    const std::size_t first_render = out.render_count;
    for (std::uint32_t k = first_level_; k < config_.levels; ++k) {
        if (!update[k]) {
            continue;
        }
        dynamic_render_[k] = out.render_count;
        ShadowRender& r = out.add_render();
        r.target = ShadowRender::Target::Dynamic;
        r.set = current_;
        r.level = k;
        r.x = r.y = 0;
        r.width = r.height = dyn_res;
    }
    // Sun height: how far a shadow reaches along the light from its caster.
    const float sin_elevation = std::max(-cur.basis.forward.z, 0.2f);
    const float inset = 3.0f / static_cast<float>(config_.resolution) + kBlendBand; // shader margin and band
    // Cells of the occupancy grid are padded by the filter's reach (a few texels of the dynamic layer).
    const auto cells = static_cast<float>(kOccupancyCells);
    const float pad = 4.0f / static_cast<float>(dyn_res) * cells; // in cells
    CullFilter filter;
    filter.statics = false;
    filter.shadow_casters = true;
    filter.min_radius = config_.dynamic_min_radius;
    const float min_pixels = config_.dynamic_min_pixels * view.pixel_angle;
    // Whether the shadow of a caster (or of everything in a sphere of casters) can fall into the view.
    const auto falls_into_view = [&](const Vec4& sphere) {
        if (view.use_view_frustum) {
            const Vec3 c{sphere.x, sphere.y, sphere.z};
            const Vec3 end = c + cur.basis.forward * (2 * sphere.w / sin_elevation);
            for (const Vec4& pl : view.view_frustum.planes) {
                const float d0 = pl.x * c.x + pl.y * c.y + pl.z * c.z + pl.w;
                const float d1 = pl.x * end.x + pl.y * end.y + pl.z * end.z + pl.w;
                if (std::max(d0, d1) < -sphere.w) {
                    return false;
                }
            }
        }
        return true;
    };
    instances.for_each_near(filter, falls_into_view, [&](std::uint32_t mesh, const GpuInstance& gpu,
                                                         const Vec4& sphere) {
        if (!falls_into_view(sphere)) {
            return;
        }
        const Vec3 c{sphere.x, sphere.y, sphere.z};
        const float reach =
            2 * sphere.w / sin_elevation; // the caster's height over the ground, along the light
        const float distance = length(c - view.eye);
        // Too small on the screen to show: the nearest point of the sphere decides.
        if (min_pixels > 0 && sphere.w < min_pixels * std::max(distance - sphere.w, 1.0f)) {
            return;
        }
        const std::uint32_t lo = footprint_level(view, std::max(distance - sphere.w - reach, 0.0f));
        const std::uint32_t far_start = footprint_level(view, distance + sphere.w + reach);
        const float lx = dot(cur.basis.right, c), ly = dot(cur.basis.up, c);
        const float depth = dot(cur.basis.forward, c);
        for (std::uint32_t k = lo; k < config_.levels; ++k) {
            const float ts = config_.tile_size(k), e = config_.extent(k);
            const float x0 = static_cast<float>(cur.levels[k].window.x) * ts;
            const float y0 = static_cast<float>(cur.levels[k].window.y) * ts;
            // Outside this window: not drawn here; a coarser level has it.
            if (lx + sphere.w < x0 || ly + sphere.w < y0 || lx - sphere.w > x0 + e ||
                ly - sphere.w > y0 + e) {
                continue;
            }
            if (update[k] && sphere.w >= config_.texel(k) * config_.min_caster_texels) {
                out.renders[dynamic_render_[k]].list.add(mesh, gpu);
                AxisRange& range = dynamic_range_[k];
                range.min = std::min(range.min, depth - sphere.w);
                range.max = std::max(range.max, depth + reach + sphere.w);
                // Cells of the window that the shadow's disc (the sphere's radius) can touch, padded.
                const float inv = cells / e;
                const auto cell = [&](float v) {
                    return static_cast<std::uint32_t>(std::clamp(std::floor(v), 0.0f, cells - 1));
                };
                const std::uint32_t cx0 = cell((lx - sphere.w - x0) * inv - pad);
                const std::uint32_t cx1 = cell((lx + sphere.w - x0) * inv + pad);
                const std::uint32_t cy0 = cell((ly - sphere.w - y0) * inv - pad);
                const std::uint32_t cy1 = cell((ly + sphere.w - y0) * inv + pad);
                for (std::uint32_t cy = cy0; cy <= cy1; ++cy) {
                    for (std::uint32_t cx = cx0; cx <= cx1; ++cx) {
                        const std::uint32_t bit = cy * kOccupancyCells + cx;
                        occupancy[k][bit >> 5] |= 1u << (bit & 31u);
                    }
                }
            }
            const float m = inset * e + sphere.w;
            const bool inside = lx - m >= x0 && ly - m >= y0 && lx + m <= x0 + e && ly + m <= y0 + e;
            if (inside && k >= far_start) {
                break; // every receiver of this shadow stops at this level
            }
        }
    });
    // Fit the depth ranges; drop levels without casters (keeping their memory in the pool); show the
    // levels that are not redrawn as they were.
    std::size_t kept = first_render;
    for (std::uint32_t k = first_level_; k < config_.levels; ++k) {
        DynamicLevel& d = dynamic_state_[k];
        if (!update[k]) {
            ++out.stats.dynamic_skipped;
            if (d.flag > 0.5f) {
                out.uniforms.dynamic[k][0] = d.scale;
                out.uniforms.dynamic[k][1] = d.offset;
                out.uniforms.dynamic[k][2] = 1;
                std::copy(d.occupancy.begin(), d.occupancy.end(), std::begin(out.uniforms.occupancy[k]));
                out.dynamic_retained = true;
            }
            continue;
        }
        d.valid = true;
        d.window = cur.levels[k].window;
        d.sun = cur.sun;
        d.flag = 0;
        ShadowRender& r = out.renders[dynamic_render_[k]];
        if (r.list.instances.empty()) {
            continue;
        }
        const AxisRange& range = dynamic_range_[k];
        const float range_pad = (range.max - range.min) * 0.01f + 1;
        const float lo = range.min - range_pad, scale = 1 / (range.max - range.min + 2 * range_pad);
        const float ts = config_.tile_size(k), e = config_.extent(k);
        const float x0 = static_cast<float>(cur.levels[k].window.x) * ts;
        const float y0 = static_cast<float>(cur.levels[k].window.y) * ts;
        r.view_projection = rect_projection(cur, x0, y0, x0 + e, y0 + e, lo, scale);
        out.uniforms.dynamic[k][0] = d.scale = scale;
        out.uniforms.dynamic[k][1] = d.offset = -lo * scale;
        out.uniforms.dynamic[k][2] = 1;
        d.flag = 1;
        d.occupancy = occupancy[k];
        std::copy(occupancy[k].begin(), occupancy[k].end(), std::begin(out.uniforms.occupancy[k]));
        ++out.stats.dynamic_levels;
        out.stats.dynamic_casters += static_cast<std::uint32_t>(r.list.instances.size());
        if (dynamic_render_[k] != kept) {
            std::swap(out.renders[dynamic_render_[k]], out.renders[kept]);
        }
        ++kept;
    }
    out.render_count = kept;
}

void SunShadows::fill_uniforms(const ShadowView& view, ShadowFrame& out) const {
    ShadowUniforms& u = out.uniforms;
    u.params[0] = static_cast<float>(config_.levels);
    u.params[1] = static_cast<float>(first_level_);
    u.params[2] = fade_;
    u.params[3] = static_cast<float>(view.debug_view);
    u.params2[0] = view.pixel_angle;
    u.params2[1] = static_cast<float>(config_.resolution);
    u.params2[2] = static_cast<float>(config_.tiles);
    u.params2[3] = static_cast<float>(view.light_index);
    u.params3[0] = static_cast<float>(config_.filter_taps);
    u.params3[1] = kNormalOffsetTexels;
    u.params3[2] = kBlendBand;
    u.params3[3] = kDepthBiasTexels;
    u.params4[0] = config_.texels_per_pixel;
    u.params4[1] = static_cast<float>(config_.dynamic_res());
    u.params4[2] = static_cast<float>(config_.dynamic_taps());
    u.params4[3] = static_cast<float>(config_.resolution) / static_cast<float>(config_.dynamic_res());
    const auto t = static_cast<std::int32_t>(config_.tiles);
    for (std::uint32_t i = 0; i < 2; ++i) {
        ShadowSetUniform& su = u.sets[i];
        su = {};
        const Set& s = sets_[i == 0 ? current_ : current_ ^ 1];
        if (!s.live || (i == 1 && fade_ <= 0)) {
            continue;
        }
        put(su.basis[0], s.basis.right, 0);
        put(su.basis[1], s.basis.up, 0);
        put(su.basis[2], s.basis.forward, 0);
        su.basis[3][0] = s.depth_scale;
        su.basis[3][1] = -s.depth_min * s.depth_scale;
        for (std::uint32_t k = 0; k < config_.levels; ++k) {
            const Level& l = s.levels[k];
            const float ts = config_.tile_size(k);
            su.window[k][0] = static_cast<float>(l.window.x) * ts;
            su.window[k][1] = static_cast<float>(l.window.y) * ts;
            su.window[k][2] = 1 / config_.extent(k);
            su.window[k][3] = config_.texel(k);
            std::uint64_t valid = 0, recent = 0;
            for (std::int32_t ty = 0; ty < t; ++ty) {
                for (std::int32_t tx = 0; tx < t; ++tx) {
                    // The world tile this texture tile should hold in the current window.
                    const std::int32_t wx = l.window.x + wrap(tx - l.window.x, t);
                    const std::int32_t wy = l.window.y + wrap(ty - l.window.y, t);
                    const auto idx = static_cast<std::size_t>(ty * t + tx);
                    if (l.placed && l.held[idx] == tile_key(wx, wy)) {
                        valid |= std::uint64_t{1} << idx;
                        if (l.rendered[idx] + kRecentFrames > frame_) {
                            recent |= std::uint64_t{1} << idx;
                        }
                    }
                }
            }
            su.tiles[k][0] = static_cast<std::uint32_t>(valid);
            su.tiles[k][1] = static_cast<std::uint32_t>(valid >> 32);
            su.tiles[k][2] = static_cast<std::uint32_t>(recent);
            su.tiles[k][3] = static_cast<std::uint32_t>(recent >> 32);
        }
    }
}

} // namespace oe::render
