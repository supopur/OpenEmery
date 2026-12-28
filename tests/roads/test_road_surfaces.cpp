// The surface of a road has no gaps: ground must not show through in bends and junctions.
#include "road_test_maps.hpp"

#include "oe/roads/surfaces.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

using namespace oe;
using namespace oe::roads;

namespace {

constexpr float kCell = 4;     // 8 cm
// Cells: a gap narrower than twice this has road on both sides. A wedge is that narrow at its tip; the
// inside of a tight bend, which has road on two sides too, never is.
constexpr int kReach = 3;
constexpr float kDegree = std::numbers::pi_v<float> / 180;

// What the surfaces cover of a square round a place.
class Cover {
  public:
    Cover(const RoadNetwork& roads, Vec2 centre, float half)
        : from_(centre - Vec2{half, half}), size_(static_cast<int>(2 * half / kCell)),
          cells_(static_cast<std::size_t>(size_) * static_cast<std::size_t>(size_)) {
        const Layout layout = lay_out(roads, test::flat);
        for (std::size_t i = 0; i < layout.segments.size(); ++i) add(segment_surface(roads, layout, i, test::flat));
        for (std::size_t i = 0; i < layout.junctions.size(); ++i) add(junction_surface(roads, layout, i, test::flat));
    }

    // Cells that are bare although there is road close by on two opposite sides.
    int gaps(Vec2* where) const {
        static constexpr std::array<std::array<int, 2>, 4> kWays{{{1, 0}, {0, 1}, {1, 1}, {1, -1}}};
        const auto gap = [&](int x, int y) {
            return !covered(x, y) && std::any_of(kWays.begin(), kWays.end(), [&](const auto& w) {
                const auto near = [&](int sign) {
                    for (int i = 1; i <= kReach; ++i) {
                        if (covered(x + sign * w[0] * i, y + sign * w[1] * i)) return true;
                    }
                    return false;
                };
                return near(1) && near(-1);
            });
        };
        int found = 0;
        for (int y = 2 * kReach; y < size_ - 2 * kReach; ++y) {
            for (int x = 2 * kReach; x < size_ - 2 * kReach; ++x) {
                // Two by two: a single cell is only the grid's rounding along a slanted edge.
                if (gap(x, y) && gap(x + 1, y) && gap(x, y + 1) && gap(x + 1, y + 1) && found++ == 0) {
                    *where = from_ + Vec2{static_cast<float>(x), static_cast<float>(y)} * kCell;
                }
            }
        }
        return found;
    }

  private:
    bool covered(int x, int y) const { return cells_[static_cast<std::size_t>(y * size_ + x)] != 0; }

    void add(const std::vector<SurfacePiece>& pieces) {
        for (const SurfacePiece& p : pieces) {
            if (p.marking) continue;
            for (const auto& t : p.mesh.triangles) {
                std::array<Vec2, 3> v;
                for (std::size_t i = 0; i < 3; ++i) {
                    v[i] = (roads::flat(p.mesh.vertices[t.vertices[i]].position) - from_) * (1 / kCell);
                }
                fill(v);
            }
        }
    }

    void fill(std::array<Vec2, 3> v) {
        const float area = cross(v[1] - v[0], v[2] - v[0]);
        if (std::abs(area) < 1e-6f) return;
        if (area < 0) std::swap(v[1], v[2]);
        const auto low = [&](float a, float b, float c) { return std::max(0, static_cast<int>(std::min({a, b, c})) - 1); };
        const auto high = [&](float a, float b, float c) {
            return std::min(size_ - 1, static_cast<int>(std::max({a, b, c})) + 1);
        };
        for (int y = low(v[0].y, v[1].y, v[2].y); y <= high(v[0].y, v[1].y, v[2].y); ++y) {
            for (int x = low(v[0].x, v[1].x, v[2].x); x <= high(v[0].x, v[1].x, v[2].x); ++x) {
                const Vec2 p{static_cast<float>(x), static_cast<float>(y)};
                bool in = true;
                for (std::size_t i = 0; i < 3 && in; ++i) {
                    const Vec2 edge = v[(i + 1) % 3] - v[i];
                    in = cross(edge, p - v[i]) >= -0.1f * length(edge); // a tenth of a cell: rounding
                }
                if (in) cells_[static_cast<std::size_t>(y * size_ + x)] = 1;
            }
        }
    }

    Vec2 from_;
    int size_;
    std::vector<std::uint8_t> cells_;
};

void check_whole(const RoadNetwork& roads, Vec2 centre, float half = 2000) {
    Vec2 where;
    const int gaps = Cover(roads, centre, half).gaps(&where);
    CAPTURE(where.x);
    CAPTURE(where.y);
    CHECK(gaps == 0);
}

Vec2 way(float degrees) { return {std::cos(degrees * kDegree), std::sin(degrees * kDegree)}; }

std::vector<std::string> kinds() {
    std::vector<std::string> out;
    for (const auto& group : presets()) {
        for (const auto& p : group.presets) out.push_back(p.id);
    }
    // Each has its widths and strips; every third is enough and keeps the test short.
    std::vector<std::string> some;
    for (std::size_t i = 0; i < out.size(); i += 3) some.push_back(out[i]);
    return some;
}

void lay(RoadNetwork& roads, const Curve& curve, const RoadStyle& with) {
    SnapOptions options;
    options.angle = options.guides = false;
    Draw d;
    d.from = snap(roads, curve.p0, options);
    d.to = snap(roads, curve.p3, options);
    d.curve = curve;
    d.style = with;
    const auto drawn = draw(roads, d);
    REQUIRE_MESSAGE(drawn.ok(), (drawn ? std::string{} : drawn.error().message));
}

} // namespace

TEST_CASE("road surface: no gap where two straight roads meet at an angle") {
    for (const auto& kind : kinds()) {
        CAPTURE(kind);
        for (const float turn : {0.2f, 0.5f, 1.0f, 3.0f, 10.0f, 30.0f, 60.0f, 90.0f, 110.0f}) {
            CAPTURE(turn);
            RoadNetwork roads;
            test::stroke(roads, {-4000, 0}, {0, 0}, test::style(kind));
            test::stroke(roads, {0, 0}, way(turn) * 4000, test::style(kind));
            check_whole(roads, {0, 0});
        }
    }
}

TEST_CASE("road surface: no gap along a curve and where curves go on") {
    for (const auto& kind : kinds()) {
        CAPTURE(kind);
        for (const float radius : {1000.0f, 1500.0f, 3000.0f}) {
            CAPTURE(radius);
            RoadNetwork roads;
            const RoadStyle with = test::style(kind);
            lay(roads, straight({-radius - 2000, 0}, {-radius, 0}), with);
            lay(roads, bend({-radius, 0}, {0, 0}, {0, radius}), with);
            lay(roads, onwards({0, radius}, {0, 1}, {radius, 2 * radius}), with);
            check_whole(roads, {-radius, 0}, 1200);
            check_whole(roads, {-radius * 0.3f, radius * 0.3f}, 1200);
            check_whole(roads, {0, radius}, 1200);
        }
    }
}

TEST_CASE("road surface: no gap where a curve is split or roads of two widths meet") {
    const auto all = kinds();
    for (const auto& kind : all) {
        CAPTURE(kind);
        RoadNetwork roads;
        lay(roads, bend({-1500, 0}, {0, 0}, {0, 1500}), test::style(kind));
        const auto node = split(roads, roads.segments.front().id, 0.4f);
        const Vec2 at = roads.node(node)->position;
        check_whole(roads, at, 1200);
        set_style(roads, roads.segments.back().id, test::style(all.front()));
        check_whole(roads, at, 1200);
        RoadStyle more = test::style(kind); // wider on one side of its line only
        for (std::size_t i = 0; i < more.lanes.size(); ++i) {
            if (!is_driven(more.lanes[i].kind)) continue;
            more.lanes.insert(more.lanes.begin() + static_cast<std::ptrdiff_t>(i), model::RoadLane(more.lanes[i]));
            break;
        }
        set_style(roads, roads.segments.back().id, more);
        check_whole(roads, at, 1200);
    }
}

TEST_CASE("road surface: no gap in junctions of any angle, straight or curved") {
    for (const auto& kind : kinds()) {
        CAPTURE(kind);
        for (const float angle : {45.0f, 60.0f, 90.0f, 120.0f}) {
            CAPTURE(angle);
            RoadNetwork roads;
            const RoadStyle with = test::style(kind);
            test::stroke(roads, {-5000, 0}, {5000, 0}, with);
            test::stroke(roads, {0, 0}, way(angle) * 5000, with);
            check_whole(roads, {0, 0}, 2500);
            const Vec2 out = way(-90);
            lay(roads, Curve{{0, 0}, out * 1000, out * 2000 + Vec2{800, 0}, out * 3500 + Vec2{3000, 0}}, with);
            check_whole(roads, {0, 0}, 2500);
        }
    }
}
