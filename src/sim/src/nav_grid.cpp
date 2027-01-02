#include "oe/sim/nav_grid.hpp"

#include "nav_polygon.hpp"
#include "street_height.hpp"
#include "oe/sim/road_graph.hpp"
#include "oe/sim/vec.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>

namespace oe::sim {
namespace {

using model::kMoverClassCount;

constexpr std::size_t idx(MoverClass c) {
    return static_cast<std::size_t>(c);
}

model::TerrainType builtin(const char* name, std::span<const MoverClass> allowed) {
    model::TerrainType t;
    t.name = name;
    for (auto c : allowed) {
        t.speed[idx(c)] = 1;
    }
    return t;
}

// Ground classes: every class that moves on land.
constexpr MoverClass kGround[] = {MoverClass::Anything,    MoverClass::Car,      MoverClass::Truck,
                                  MoverClass::Offroad,     MoverClass::TrackVehicle, MoverClass::Airplane,
                                  MoverClass::Civilian,    MoverClass::Squad,    MoverClass::SquadCar,
                                  MoverClass::HeliLanding, MoverClass::Animal,   MoverClass::Traffic};

// Classes that move on (or under) water.
constexpr MoverClass kWet[] = {MoverClass::Anything, MoverClass::Boat, MoverClass::Ship, MoverClass::Diver,
                               MoverClass::Airplane};

// A terrain type that restricts nobody (e.g. "Freely accessible", used for script
// areas) does not change the ground under it: it lets boats and cars in alike.
bool restricts_nobody(const model::TerrainType& t) {
    return t.speed_of(MoverClass::Car) > 0 && t.speed_of(MoverClass::Boat) > 0;
}

float segment_distance_sq(float px, float py, Vec3 a, Vec3 b) {
    const float dx = b.x - a.x, dy = b.y - a.y;
    const float len = dx * dx + dy * dy;
    float t = len > 0 ? ((px - a.x) * dx + (py - a.y) * dy) / len : 0;
    t = std::clamp(t, 0.0f, 1.0f);
    const float ex = a.x + t * dx - px, ey = a.y + t * dy - py;
    return ex * ex + ey * ey;
}

// A narrow panel can fall between cell centres. Cover at least the projection of
// one cell across it, without expanding small posts or changing road_share.
void cover_thin_barrier(float& half_length, float& half_width, float heading, float cell) {
    const auto [thin, span] = std::minmax(half_length, half_width);
    if (!(thin > 0 && span >= cell * 0.5f && span >= 4 * thin)) {
        return;
    }
    const float reach = cell * 0.5f * (std::abs(std::cos(heading)) + std::abs(std::sin(heading)));
    half_length = std::max(half_length, reach);
    half_width = std::max(half_width, reach);
}

// Values of the map's 256 x 256 area grid (docs/formats/e4m.md).
constexpr std::uint8_t kAreaOutside = 255;
constexpr std::uint8_t kAreaWater = 253;

} // namespace

NavGrid NavGrid::build(const model::Map& map, const Options& options) {
    NavGrid g;
    const auto& hf = map.terrain;
    const float extent_x = hf.width > 1 ? static_cast<float>(hf.width - 1) * hf.spacing : 32768.0f;
    const float extent_y = hf.height > 1 ? static_cast<float>(hf.height - 1) * hf.spacing : 32768.0f;
    g.origin_ = hf.width > 1 ? hf.origin : Vec2{-16384, -16384};
    g.cell_ = std::max(options.cell_size, 1.0f);
    g.width_ = std::max(1u, static_cast<std::uint32_t>(std::ceil(extent_x / g.cell_)));
    g.height_ = std::max(1u, static_cast<std::uint32_t>(std::ceil(extent_y / g.cell_)));

    // Terrain types: the built-in ones, replaced by the game's own if given, then all given types.
    g.table_ = {builtin("Outside", {}), builtin("Land", kGround), builtin("Water", kWet), builtin("Road", kGround)};
    const model::TerrainTypes* types = options.terrain_types;
    if (types) {
        if (const auto* land = types->find("Land")) {
            g.table_[kLand] = *land;
        }
        if (const auto* water = types->find("Deep Water")) {
            g.table_[kWater] = *water;
        }
        if (const auto* road = types->find("Road")) {
            g.table_[kRoad] = *road;
        }
        const auto* barrier = types->find("Barricade");
        for (const auto& type : types->types) {
            if (g.table_.size() < 255) {
                if (&type == barrier) g.barricade_ = static_cast<std::uint8_t>(g.table_.size());
                g.table_.push_back(type);
            }
        }
    }
    g.class_mask_.resize(g.table_.size());
    for (std::size_t i = 0; i < g.table_.size(); ++i) {
        for (std::size_t c = 0; c < kMoverClassCount; ++c) {
            if (g.table_[i].speed[c] > 0) {
                g.class_mask_[i] = static_cast<std::uint16_t>(g.class_mask_[i] | (1u << c));
            }
        }
    }

    // 1. The area grid. Its row 0 lies at -Y (unlike the heightmap's).
    g.types_.assign(std::size_t{g.width_} * g.height_, kLand);
    const model::GridSize area = model::cell_grid_size(map);
    const bool have_area = area.count() > 0;
    const float area_x = extent_x / static_cast<float>(std::max(area.x, 1u));
    const float area_y = extent_y / static_cast<float>(std::max(area.y, 1u));
    for (std::uint32_t r = 0; r < g.height_; ++r) {
        for (std::uint32_t c = 0; c < g.width_; ++c) {
            if (!have_area) {
                break;
            }
            const float x = (static_cast<float>(c) + 0.5f) * g.cell_, y = (static_cast<float>(r) + 0.5f) * g.cell_;
            const auto ac = std::min(area.x - 1, static_cast<std::uint32_t>(x / area_x));
            const auto ar = std::min(area.y - 1, static_cast<std::uint32_t>(y / area_y));
            const std::uint8_t v = map.cell_grid[std::size_t{ar} * area.x + ac];
            g.types_[std::size_t{r} * g.width_ + c] = v == kAreaOutside ? kOutside : v == kAreaWater ? kWater : kLand;
        }
    }

    g.deck_.assign(g.types_.size(), std::numeric_limits<float>::quiet_NaN());
    g.ground_ = g.types_;
    g.street_.assign(g.types_.size(), false);
    g.water_bridge_.assign(g.types_.size(), 0);
    g.water_clear_.assign(g.types_.size(), false);
    g.built_.assign(g.types_.size(), 0);
    g.closed_.assign(g.types_.size(), false);
    // 2. Areas with a terrain type that restricts someone (rivers drawn as "Deep Water"...).
    if (types) {
        const auto* dive = types->find("Diver");
        const auto* deep = types->find("Deep Water");
        const auto* shallow = types->find("Shallow Water");
        for (const auto& e : map.entities) {
            if (e.kind != model::MapEntityKind::VirtualObject || !e.area || e.area->points.size() < 3) {
                continue;
            }
            const auto* found = types->find(e.reference);
            if (!found) {
                continue;
            }
            const auto type = static_cast<std::size_t>(4 + (found - types->types.data()));
            if (type >= g.table_.size() || restricts_nobody(g.table_[type])) {
                continue;
            }
            // The maps can list a small dive site before the river around it.
            // Retain that site when applying a broader water polygon.
            const bool water = found == deep || found == shallow;
            const auto& poly = e.area->points;
            float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
            for (const auto& p : poly) {
                x0 = std::min(x0, p.x);
                y0 = std::min(y0, p.y);
                x1 = std::max(x1, p.x);
                y1 = std::max(y1, p.y);
            }
            const auto c0 = std::max<std::int64_t>(0, static_cast<std::int64_t>((x0 - g.origin_.x) / g.cell_));
            const auto c1 = std::min<std::int64_t>(g.width_ - 1, static_cast<std::int64_t>((x1 - g.origin_.x) / g.cell_));
            const auto r0 = std::max<std::int64_t>(0, static_cast<std::int64_t>((y0 - g.origin_.y) / g.cell_));
            const auto r1 = std::min<std::int64_t>(g.height_ - 1, static_cast<std::int64_t>((y1 - g.origin_.y) / g.cell_));
            for (auto r = r0; r <= r1; ++r) {
                for (auto c = c0; c <= c1; ++c) {
                    const auto cell = static_cast<std::size_t>(r) * g.width_ + static_cast<std::size_t>(c);
                    if (water && dive && g.types_[cell] >= 4 &&
                        &types->types[g.types_[cell] - 4] == dive) continue;
                    const Vec3 center = g.cell_center(static_cast<std::uint32_t>(cell));
                    if (point_in_polygon(poly, center.x, center.y)) {
                        g.types_[cell] = static_cast<std::uint8_t>(type);
                    }
                }
            }
        }
    }
    // 3. Streets on land become road, also where they cross water (bridges), but not
    //    where an area restricts the road.
    //    Their cells remember the street's height. Streets mostly over water are
    //    waterways and change nothing.
    for (const auto& e : map.entities) {
        if (e.kind != model::MapEntityKind::Street || e.points.size() < 2) {
            continue;
        }
        std::size_t wet = 0;
        for (const auto& p : e.points) {
            const auto cell = g.cell_at(p.x, p.y);
            wet += cell && g.water_cell(*cell);
        }
        if (wet * 2 > e.points.size()) {
            continue; // a waterway
        }
        const float offset = detail::street_height_offset(hf, g, e.points);
        for (std::size_t i = 0; i + 1 < e.points.size(); ++i) {
            Vec3 a = e.points[i], b = e.points[i + 1];
            a.z -= offset;
            b.z -= offset;
            const float half = street_half_width(i < e.widths.size() ? e.widths[i] : 0);
            g.install_bridge(a, b, half);
        }
    }

    return g;
}

void NavGrid::install_bridge(Vec3 a, Vec3 b, float half) {
    if (empty() || !(half > 0 && half < 1e6f) ||
        !(std::abs(a.x) <= 2e6f && std::abs(a.y) <= 2e6f && std::abs(a.z) <= 2e6f &&
          std::abs(b.x) <= 2e6f && std::abs(b.y) <= 2e6f && std::abs(b.z) <= 2e6f)) return;
    const Lifted lifted(*this);
    const float x0 = std::min(a.x, b.x) - half, x1 = std::max(a.x, b.x) + half;
    const float y0 = std::min(a.y, b.y) - half, y1 = std::max(a.y, b.y) + half;
    const auto c0 = static_cast<std::int64_t>(std::floor((x0 - origin_.x) / cell_));
    const auto c1 = static_cast<std::int64_t>(std::floor((x1 - origin_.x) / cell_));
    const auto r0 = static_cast<std::int64_t>(std::floor((y0 - origin_.y) / cell_));
    const auto r1 = static_cast<std::int64_t>(std::floor((y1 - origin_.y) / cell_));
    for (auto r = std::max<std::int64_t>(r0, 0); r <= std::min<std::int64_t>(r1, height_ - 1); ++r) {
        for (auto c = std::max<std::int64_t>(c0, 0); c <= std::min<std::int64_t>(c1, width_ - 1); ++c) {
            const auto cell = static_cast<std::size_t>(r) * width_ + static_cast<std::size_t>(c);
            const Vec3 center = cell_center(static_cast<std::uint32_t>(cell));
            // Over the area grid's ground and water, and over water areas (bridges);
            // not over areas that restrict the road (barricades, gates, "No vehicles").
            const std::uint8_t under = types_[cell];
            if (segment_distance_sq(center.x, center.y, a, b) <= half * half) {
                street_[cell] = true;
            }
            const bool was_water = under == kWater || (under != kOutside && water_cell(static_cast<std::uint32_t>(cell)));
            const bool replaceable = under == kLand || under == kRoad || was_water;
            if (replaceable && segment_distance_sq(center.x, center.y, a, b) <= half * half) {
                if (was_water && cell < water_bridge_.size()) {
                    water_bridge_[cell] = under;
                }
                types_[cell] = kRoad;
                const float dx = b.x - a.x, dy = b.y - a.y, len = dx * dx + dy * dy;
                const float t = len > 0 ? std::clamp(((center.x - a.x) * dx + (center.y - a.y) * dy) / len,
                                                     0.0f, 1.0f)
                                        : 0.0f;
                const float z = a.z + (b.z - a.z) * t;
                if (std::isnan(deck_[cell]) || z > deck_[cell]) {
                    deck_[cell] = z;
                }
            }
        }
    }
}

std::optional<std::uint32_t> NavGrid::cell_at(float x, float y) const {
    const float fx = (x - origin_.x) / cell_, fy = (y - origin_.y) / cell_;
    if (!(fx >= 0 && fy >= 0 && fx < static_cast<float>(width_) && fy < static_cast<float>(height_))) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(fy) * width_ + static_cast<std::uint32_t>(fx);
}

Vec3 NavGrid::cell_center(std::uint32_t cell) const {
    const std::uint32_t c = cell % width_, r = cell / width_;
    return {origin_.x + (static_cast<float>(c) + 0.5f) * cell_, origin_.y + (static_cast<float>(r) + 0.5f) * cell_, 0};
}

template <typename Fn>
void NavGrid::for_cells_in(Vec3 centre, float half_length, float half_width, float heading, Fn&& fn) const {
    if (types_.empty() || !(half_length > 0) || !(half_width > 0) || !std::isfinite(heading)) {
        return;
    }
    const float c = std::cos(heading), s = std::sin(heading);
    const float ex = std::abs(c) * half_length + std::abs(s) * half_width;
    const float ey = std::abs(s) * half_length + std::abs(c) * half_width;
    const auto c0 = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::floor((centre.x - ex - origin_.x) / cell_)));
    const auto c1 = std::min<std::int64_t>(width_ - 1, static_cast<std::int64_t>(std::floor((centre.x + ex - origin_.x) / cell_)));
    const auto r0 = std::max<std::int64_t>(0, static_cast<std::int64_t>(std::floor((centre.y - ey - origin_.y) / cell_)));
    const auto r1 = std::min<std::int64_t>(height_ - 1, static_cast<std::int64_t>(std::floor((centre.y + ey - origin_.y) / cell_)));
    for (auto r = r0; r <= r1; ++r) {
        for (auto col = c0; col <= c1; ++col) {
            const auto cell = static_cast<std::uint32_t>(r * width_ + col);
            const Vec3 p = cell_center(cell);
            const float dx = p.x - centre.x, dy = p.y - centre.y;
            if (std::abs(dx * c + dy * s) <= half_length && std::abs(-dx * s + dy * c) <= half_width) {
                fn(cell);
            }
        }
    }
}

std::size_t NavGrid::add_obstacle(Vec3 centre, float half_length, float half_width, float heading) {
    if (obstacle_type_ == 0xff) {
        if (table_.size() >= 255) {
            return 0;
        }
        model::TerrainType t = table_[kLand];
        t.name = "Obstacle";
        for (const MoverClass walker : {MoverClass::Civilian, MoverClass::Squad, MoverClass::Animal}) {
            t.speed[idx(walker)] = 0;
        }
        std::uint16_t mask = 0;
        for (std::size_t k = 0; k < kMoverClassCount; ++k) {
            mask = static_cast<std::uint16_t>(mask | (t.speed[k] > 0 ? 1u << k : 0u));
        }
        obstacle_type_ = static_cast<std::uint8_t>(table_.size());
        table_.push_back(std::move(t));
        class_mask_.push_back(mask);
    }
    std::size_t marked = 0;
    const Lifted lifted(*this);
    cover_thin_barrier(half_length, half_width, heading, cell_);
    for_cells_in(centre, half_length, half_width, heading, [&](std::uint32_t cell) {
        if (types_[cell] == kLand) {
            types_[cell] = obstacle_type_;
            ++marked;
            ++built_[cell];
        } else if (built_[cell] > 0) {
            ++built_[cell];
        }
    });
    return marked;
}

void NavGrid::remove_obstacle(Vec3 centre, float half_length, float half_width, float heading) {
    const Lifted lifted(*this);
    cover_thin_barrier(half_length, half_width, heading, cell_);
    for_cells_in(centre, half_length, half_width, heading, [&](std::uint32_t cell) {
        if (built_[cell] > 0 && --built_[cell] == 0 && types_[cell] == obstacle_type_) {
            types_[cell] = kLand;
        }
    });
}

template <class Fn> void NavGrid::for_area_cells(std::span<const Vec3> polygon, Fn visit) const {
    if (types_.empty() || polygon.size() < 3) return;
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (const Vec3& p : polygon) {
        if (!(std::abs(p.x) <= 2e6f && std::abs(p.y) <= 2e6f)) return;
        x0 = std::min(x0, p.x);
        y0 = std::min(y0, p.y);
        x1 = std::max(x1, p.x);
        y1 = std::max(y1, p.y);
    }
    const auto c0 = std::max<std::int64_t>(0, static_cast<std::int64_t>((x0 - origin_.x) / cell_));
    const auto c1 = std::min<std::int64_t>(width_ - 1, static_cast<std::int64_t>((x1 - origin_.x) / cell_));
    const auto r0 = std::max<std::int64_t>(0, static_cast<std::int64_t>((y0 - origin_.y) / cell_));
    const auto r1 = std::min<std::int64_t>(height_ - 1, static_cast<std::int64_t>((y1 - origin_.y) / cell_));
    for (auto r = r0; r <= r1; ++r) {
        for (auto c = c0; c <= c1; ++c) {
            const auto cell = static_cast<std::size_t>(r) * width_ + static_cast<std::size_t>(c);
            const Vec3 p = cell_center(static_cast<std::uint32_t>(cell));
            if (!point_in_polygon(polygon, p.x, p.y)) {
                continue;
            }
            visit(cell);
        }
    }
}

void NavGrid::set_rail_gate(std::span<const Vec3> polygon, bool closed) {
    if (rail_gates_.empty()) {
        if (!closed || types_.empty() || !barricade_) return;
        rail_gates_.resize(types_.size());
    }
    for_area_cells(polygon, [&](std::size_t cell) {
        auto& depth = rail_gates_[cell];
        if (closed) ++depth;
        else if (depth) --depth;
    });
}

bool NavGrid::rail_gate_blocks(MoverClass c, Vec3 point) const {
    if (rail_gates_.empty() || table_[barricade_].speed_of(c) > 0) return false;
    const auto cell = cell_at(point.x, point.y);
    return cell && rail_gates_[*cell] != 0;
}

std::optional<std::size_t> NavGrid::type_index(std::string_view type) const {
    const auto same = [&](const model::TerrainType& t) {
        return std::equal(t.name.begin(), t.name.end(), type.begin(), type.end(), [](char x, char y) {
            const auto fold = [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; };
            return fold(x) == fold(y);
        });
    };
    std::size_t index = 4; // the given types follow the built-in ones
    while (index < table_.size() && !same(table_[index])) {
        ++index;
    }
    return index < table_.size() ? std::optional{index} : std::nullopt;
}

void NavGrid::paint(std::size_t cell, std::size_t index) {
    const bool open = restricts_nobody(table_[index]);
    std::uint8_t t = static_cast<std::uint8_t>(index);
    if (open) {
        t = street_[cell] && ground_[cell] != kOutside ? kRoad
            : built_[cell] && ground_[cell] == kLand   ? obstacle_type_
                                                       : ground_[cell];
    }
    types_[cell] = t;
    closed_[cell] = !open && table_[index].speed_of(MoverClass::Traffic) <= 0;
}

bool NavGrid::set_area_terrain(std::span<const Vec3> polygon, std::string_view type) {
    const auto index = type_index(type);
    if (!index || types_.empty() || polygon.size() < 3) {
        return false;
    }
    const Lifted lifted(*this);
    for_area_cells(polygon, [&](std::size_t cell) { paint(cell, *index); });
    return true;
}

bool NavGrid::set_layer(std::uint32_t key, std::span<const Vec3> polygon, std::string_view type) {
    const auto index = type_index(type);
    if (!index || types_.empty() || polygon.size() < 3) {
        return false;
    }
    const Lifted lifted(*this);
    std::erase_if(layers_, [key](const Layer& l) { return l.key == key; });
    layers_.push_back({key, static_cast<std::uint8_t>(*index), {polygon.begin(), polygon.end()}});
    return true;
}

void NavGrid::remove_layer(std::uint32_t key) {
    const Lifted lifted(*this);
    std::erase_if(layers_, [key](const Layer& l) { return l.key == key; });
}

void NavGrid::lift() {
    for (const Covered& c : under_) {
        types_[c.cell] = c.type;
        closed_[c.cell] = c.closed;
    }
    under_.clear();
}

void NavGrid::lay() {
    if (layers_.empty()) {
        return;
    }
    std::vector<bool> saved(types_.size(), false);
    for (const Layer& layer : layers_) {
        for_area_cells(layer.polygon, [&](std::size_t cell) {
            if (!saved[cell]) {
                saved[cell] = true;
                under_.push_back({static_cast<std::uint32_t>(cell), types_[cell], closed_[cell]});
            }
            paint(cell, layer.type);
        });
    }
}

bool NavGrid::shut_to_traffic(float x, float y) const {
    const auto cell = cell_at(x, y);
    if (!cell || closed_.empty()) {
        return false;
    }
    // Rail gates have a direction. The crossing test lets traffic exit over the far gate.
    return closed_[*cell] || (!terrain_passable(MoverClass::Traffic, x, y) &&
                              terrain_passable(MoverClass::Car, x, y));
}

float NavGrid::road_share(Vec3 centre, float half_length, float half_width, float heading) const {
    std::size_t all = 0, road = 0;
    for_cells_in(centre, half_length, half_width, heading, [&](std::uint32_t cell) {
        ++all;
        road += types_[cell] == kRoad || !std::isnan(deck_[cell]);
    });
    return all ? static_cast<float>(road) / static_cast<float>(all) : 0.0f;
}

std::optional<float> NavGrid::deck_height(float x, float y) const {
    const auto cell = cell_at(x, y);
    if (!cell || deck_.empty() || std::isnan(deck_[*cell])) {
        return std::nullopt;
    }
    return deck_[*cell];
}

float NavGrid::speed(MoverClass c, float x, float y) const {
    const auto cell = cell_at(x, y);
    if (!cell) return 0;
    if (!rail_gates_.empty() && rail_gates_[*cell]) return table_[barricade_].speed_of(c);
    return table_[travel_type(c, *cell)].speed[idx(c)];
}

bool NavGrid::terrain_passable(MoverClass c, float x, float y) const {
    const auto cell = cell_at(x, y);
    return cell && table_[travel_type(c, *cell)].speed_of(c) > 0;
}

bool NavGrid::line_passable(MoverClass c, Vec3 a, Vec3 b, bool swim) const {
    const float len = distance_xy(a, b);
    const float step = cell_ * 0.5f;
    const int n = std::max(1, static_cast<int>(std::ceil(len / step)));
    const auto bit = (1u << idx(c)) | (swim ? (1u << idx(MoverClass::Boat)) | (1u << idx(MoverClass::Diver)) : 0u);
    std::optional<std::uint32_t> previous;
    for (int i = 0; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const auto cell = cell_at(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t);
        if (!cell || (class_mask_[travel_type(c, *cell)] & bit) == 0) {
            return false;
        }
        // A diagonal crossing between samples must respect the same corner rule as A*.
        if ((swim || c == MoverClass::Boat || c == MoverClass::Ship) && previous && *previous / width_ != *cell / width_ && *previous % width_ != *cell % width_) {
            const auto across = *previous / width_ * width_ + *cell % width_;
            const auto along = *cell / width_ * width_ + *previous % width_;
            if (!(class_mask_[travel_type(c, across)] & bit) || !(class_mask_[travel_type(c, along)] & bit)) return false;
        }
        previous = cell;
    }
    return true;
}

std::optional<Vec3> NavGrid::nearest_passable(MoverClass c, Vec3 p, float max_distance) const {
    const std::uint16_t bit = static_cast<std::uint16_t>(1u << idx(c));
    if (const auto cell = cell_at(p.x, p.y); cell && (class_mask_[travel_type(c, *cell)] & bit)) {
        return p;
    }
    const auto pc = static_cast<std::int64_t>(std::floor((p.x - origin_.x) / cell_));
    const auto pr = static_cast<std::int64_t>(std::floor((p.y - origin_.y) / cell_));
    const auto rings = static_cast<std::int64_t>(std::ceil(max_distance / cell_));
    std::optional<Vec3> best;
    float best_d = max_distance * max_distance;
    for (std::int64_t ring = 1; ring <= rings; ++ring) {
        for (std::int64_t r = pr - ring; r <= pr + ring; ++r) {
            for (std::int64_t c2 = pc - ring; c2 <= pc + ring; ++c2) {
                if (std::max(std::abs(r - pr), std::abs(c2 - pc)) != ring || r < 0 || c2 < 0 ||
                    r >= static_cast<std::int64_t>(height_) || c2 >= static_cast<std::int64_t>(width_)) {
                    continue;
                }
                const auto cell = static_cast<std::uint32_t>(r * width_ + c2);
                if ((class_mask_[travel_type(c, cell)] & bit) == 0) {
                    continue;
                }
                const Vec3 q = cell_center(cell);
                const float d = distance_sq_xy(p, q);
                if (d <= best_d) {
                    best_d = d;
                    best = Vec3{q.x, q.y, p.z};
                }
            }
        }
        if (best) {
            return best; // later rings are farther away than any cell of this one, up to sqrt(2)
        }
    }
    return best;
}

bool NavGrid::find_path(MoverClass mover, Vec3 from, Vec3 to, GridSearchScratch& s, std::vector<Vec3>& out,
                        std::uint32_t max_cells,
                        std::vector<std::uint32_t>* expanded_cells, bool swim) const {
    out.clear();
    s.cells.clear();
    const auto start = cell_at(from.x, from.y);
    const auto goal = cell_at(to.x, to.y);
    const auto bit = (1u << idx(mover)) |
                     (swim ? (1u << idx(MoverClass::Boat)) | (1u << idx(MoverClass::Diver)) : 0u);
    if (!start || !goal || (class_mask_[travel_type(mover, *goal)] & bit) == 0) {
        return false;
    }
    if (line_passable(mover, from, to, swim)) {
        out.push_back(to);
        return true;
    }
    const std::size_t n = std::size_t{width_} * height_;
    if (s.stamp.size() != n) {
        s.cost.assign(n, 0);
        s.parent.assign(n, 0);
        s.stamp.assign(n, 0);
        s.generation = 0;
    }
    if (++s.generation == 0) {
        std::fill(s.stamp.begin(), s.stamp.end(), 0);
        s.generation = 1;
    }
    const std::uint32_t gen = s.generation;
    const auto gc = static_cast<std::int32_t>(*goal % width_), gr = static_cast<std::int32_t>(*goal / width_);
    auto heuristic = [&](std::uint32_t cell) {
        const auto dx = static_cast<float>(std::abs(static_cast<std::int32_t>(cell % width_) - gc));
        const auto dy = static_cast<float>(std::abs(static_cast<std::int32_t>(cell / width_) - gr));
        return (std::max(dx, dy) + 0.41421356f * std::min(dx, dy)) * cell_;
    };
    auto heap_less = [](const auto& a, const auto& b) { return a.first > b.first; };
    s.open.clear();
    s.cost[*start] = 0;
    s.parent[*start] = *start;
    s.stamp[*start] = gen;
    s.open.emplace_back(heuristic(*start), *start);
    std::uint32_t expanded = 0;
    bool found = false;
    static constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    while (!s.open.empty()) {
        std::pop_heap(s.open.begin(), s.open.end(), heap_less);
        const auto [estimate, cell] = s.open.back();
        s.open.pop_back();
        if (estimate > s.cost[cell] + heuristic(cell)) { // pushed as cost + h: equal unless the cost dropped since
            continue; // a stale entry
        }
        if (cell == *goal) {
            found = true;
            break;
        }
        if (++expanded > max_cells) {
            break;
        }
        if (expanded_cells) {
            expanded_cells->push_back(cell);
        }
        const auto cc = static_cast<std::int32_t>(cell % width_), cr = static_cast<std::int32_t>(cell / width_);
        for (int k = 0; k < 8; ++k) {
            const std::int32_t nc = cc + kDx[k], nr = cr + kDy[k];
            if (nc < 0 || nr < 0 || nc >= static_cast<std::int32_t>(width_) || nr >= static_cast<std::int32_t>(height_)) {
                continue;
            }
            const auto next = static_cast<std::uint32_t>(nr) * width_ + static_cast<std::uint32_t>(nc);
            const auto& type = table_[travel_type(mover, next)];
            if ((class_mask_[travel_type(mover, next)] & bit) == 0) {
                continue;
            }
            if (k >= 4) { // no cutting corners
                const auto side_a = static_cast<std::uint32_t>(cr) * width_ + static_cast<std::uint32_t>(nc);
                const auto side_b = static_cast<std::uint32_t>(nr) * width_ + static_cast<std::uint32_t>(cc);
                if ((class_mask_[travel_type(mover, side_a)] & bit) == 0 || (class_mask_[travel_type(mover, side_b)] & bit) == 0) {
                    continue;
                }
            }
            float speed = type.speed_of(mover);
            if (swim && speed <= 0)
                speed = std::max(type.speed_of(MoverClass::Boat), type.speed_of(MoverClass::Diver));
            const float step = (k >= 4 ? 1.41421356f : 1.0f) * cell_ / std::max(speed, 0.05f);
            const float cost = s.cost[cell] + step;
            if (s.stamp[next] == gen && s.cost[next] <= cost) {
                continue;
            }
            s.stamp[next] = gen;
            s.cost[next] = cost;
            s.parent[next] = cell;
            s.open.emplace_back(cost + heuristic(next), next);
            std::push_heap(s.open.begin(), s.open.end(), heap_less);
        }
    }
    if (!found) {
        return false;
    }
    // Cells from the goal back to the start, then shortened by line of sight.
    s.cells.clear();
    for (std::uint32_t c = *goal; c != *start; c = s.parent[c]) {
        s.cells.push_back(c);
    }
    std::reverse(s.cells.begin(), s.cells.end());
    Vec3 anchor = from;
    std::size_t i = 0;
    while (i < s.cells.size()) {
        std::size_t j = i;
        while (j + 1 < s.cells.size() && line_passable(mover, anchor, j + 2 == s.cells.size() ? to : cell_center(s.cells[j + 1]), swim)) {
            ++j;
        }
        if (j + 1 == s.cells.size()) {
            break; // the goal cell is in sight
        }
        anchor = cell_center(s.cells[j]);
        out.push_back(anchor);
        i = j + 1;
    }
    out.push_back(to);
    return true;
}

} // namespace oe::sim
