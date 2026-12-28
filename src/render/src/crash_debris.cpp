#include "oe/render/crash_debris.hpp"

#include "oe/render/math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <random>

namespace oe::render {
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
// Choices to tune, in world units (62.5 to the metre).
constexpr float kGravity = 613;
constexpr float kScrape = 700;    // what slows a piece that slides on the road
constexpr float kReach = 1500;    // no piece gets this far
constexpr float kPaintReach = 60; // paint comes from this near the hit
constexpr float kLongestStep = 1.0f / 90;

class Random {
  public:
    explicit Random(std::uint32_t seed) : engine_(seed) {}
    float operator()(float from, float to) {
        // Not std::uniform_real_distribution: its results differ between standard libraries.
        return from + (to - from) * (static_cast<float>(engine_() >> 8) / 16777216.0f);
    }

  private:
    std::mt19937 engine_;
};

std::uint32_t rgb(float r, float g, float b) {
    const auto byte = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255 + 0.5f); };
    return byte(r) | byte(g) << 8 | byte(b) << 16 | 0xff000000u;
}

// The triangles of one submesh kind under construction.
struct Shape {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    void triangle(Vertex a, Vertex b, Vertex c) {
        const Vec3 n = normalize(cross(b.position - a.position, c.position - a.position));
        for (Vertex* v : {&a, &b, &c}) {
            v->normal = n;
            indices.push_back(static_cast<std::uint32_t>(vertices.size()));
            vertices.push_back(*v);
        }
    }
    // A flat outline, seen from both sides.
    void plate(std::span<const Vertex> outline) {
        for (std::size_t i = 1; i + 1 < outline.size(); ++i) {
            triangle(outline[0], outline[i], outline[i + 1]);
            triangle(outline[0], outline[i + 1], outline[i]);
        }
    }
    // A box round `c`, turned by `yaw`.
    void box(Vec3 c, Vec3 half, float yaw, std::uint32_t color) {
        const float cs = std::cos(yaw), sn = std::sin(yaw);
        std::array<Vertex, 8> v;
        for (std::size_t i = 0; i < 8; ++i) {
            const Vec3 p{i & 1 ? half.x : -half.x, i & 2 ? half.y : -half.y, i & 4 ? half.z : -half.z};
            v[i].position = c + Vec3{p.x * cs - p.y * sn, p.x * sn + p.y * cs, p.z};
            v[i].color = color;
        }
        constexpr std::array<std::array<std::size_t, 4>, 6> kFaces{
            {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}}};
        for (const auto& f : kFaces) {
            triangle(v[f[0]], v[f[1]], v[f[2]]);
            triangle(v[f[0]], v[f[2]], v[f[3]]);
        }
    }
};

// An uneven outline of `corners` corners about `size` across.
std::vector<Vec3> outline(Random& random, int corners, float size) {
    std::vector<Vec3> out;
    const float turn = random(0, 2 * kPi);
    for (int i = 0; i < corners; ++i) {
        const float a = turn + 2 * kPi * (static_cast<float>(i) + random(-0.3f, 0.3f)) / static_cast<float>(corners);
        const float r = size * random(0.3f, 0.6f);
        out.push_back({std::cos(a) * r, std::sin(a) * r * 0.75f, 0});
    }
    return out;
}

// A place on the paintwork: which material, and how its picture runs over a flat piece.
struct Paint {
    std::uint32_t material = 0;
    Vec2 uv, du, dv; // at the middle, and per world unit of the piece
    std::uint32_t color = 0xffffffff;
};

std::vector<Paint> paint_near(const RenderMesh& body, const Mat4& to_world, Vec3 hit) {
    std::vector<Paint> out;
    for (const Submesh& sm : body.submeshes) {
        if (sm.material >= body.materials.size() || body.materials[sm.material].alpha != AlphaMode::Opaque) {
            continue;
        }
        for (std::uint32_t k = 0; k + 2 < sm.index_count; k += 3) {
            const Vertex& a = body.vertices[body.indices[sm.first_index + k]];
            const Vertex& b = body.vertices[body.indices[sm.first_index + k + 1]];
            const Vertex& c = body.vertices[body.indices[sm.first_index + k + 2]];
            const Vec3 pa = transform_point(to_world, a.position);
            const Vec3 ab = transform_point(to_world, b.position) - pa, ac = transform_point(to_world, c.position) - pa;
            const Vec3 middle = pa + (ab + ac) * (1.0f / 3);
            const float area = length(cross(ab, ac)) * 0.5f;
            // Slivers have no usable picture; far larger ones still count when they reach the hit.
            if (area < 4 || length(middle - hit) > kPaintReach + std::sqrt(area)) {
                continue;
            }
            const Vec3 u = normalize(ab);
            const Vec3 v = normalize(ac - u * dot(ac, u));
            const float bx = length(ab), cx = dot(ac, u), cy = dot(ac, v);
            if (!(bx > 1e-3f) || !(cy > 1e-3f)) {
                continue;
            }
            const Vec2 eb{b.uv.x - a.uv.x, b.uv.y - a.uv.y}, ec{c.uv.x - a.uv.x, c.uv.y - a.uv.y};
            Paint p;
            p.material = sm.material;
            p.uv = {a.uv.x + (eb.x + ec.x) / 3, a.uv.y + (eb.y + ec.y) / 3};
            p.du = {eb.x / bx, eb.y / bx};
            p.dv = {(ec.x - p.du.x * cx) / cy, (ec.y - p.du.y * cx) / cy};
            p.color = a.color;
            out.push_back(p);
        }
    }
    return out;
}

} // namespace

CrashDebris::CrashDebris(const CrashHit& hit, const RenderMesh& body, const Mat4& body_to_world, Ground ground)
    : origin_(hit.point), ground_(std::move(ground)) {
    Random random(hit.seed);
    const float much = std::clamp(hit.strength / 600, 0.15f, 2.0f);
    const auto many = [&](float n) { return static_cast<int>(std::lround(n * much)); };
    const Vec3 side = cross(Vec3{0, 0, 1}, hit.out);

    mesh_.materials = body.materials;
    const auto plain = static_cast<std::uint32_t>(mesh_.materials.size());
    mesh_.materials.emplace_back();
    std::vector<std::vector<std::uint32_t>> indices(mesh_.materials.size());

    const auto add = [&](const Shape& shape, std::uint32_t material, float rest, float heavy) {
        Piece p;
        p.first = static_cast<std::uint32_t>(shapes_.size());
        p.count = static_cast<std::uint32_t>(shape.vertices.size());
        for (const std::uint32_t i : shape.indices) {
            indices[material].push_back(p.first + i);
        }
        shapes_.insert(shapes_.end(), shape.vertices.begin(), shape.vertices.end());
        p.rest = rest;
        p.position = side * random(-26, 26) + hit.out * random(0, 6) + Vec3{0, 0, random(-14, 16)};
        // Light pieces fly wide, heavy ones mostly go where the vehicle goes.
        // Most fall near the hit, a few fly far.
        const float reach = random(0, 1);
        const float wild = (0.5f + 0.5f * much) / heavy * (0.25f + 0.9f * reach * reach);
        p.velocity = hit.velocity * (0.12f + 0.75f * reach * random(0.3f, 1.0f)) + hit.out * (random(-20, 170) * wild) +
                     side * (random(-230, 230) * wild) + Vec3{0, 0, random(60, 270) * std::max(wild, 0.5f / heavy)};
        p.yaw = random(0, 2 * kPi);
        p.tumble = random(0, 2 * kPi);
        p.spin = random(-22, 22) / heavy;
        pieces_.push_back(p);
    };

    // Paint: pieces of the panel that was struck, with its own picture.
    const std::vector<Paint> paints = paint_near(body, body_to_world, hit.point);
    for (int i = 0; !paints.empty() && i < many(16); ++i) {
        const auto pick = static_cast<std::size_t>(random(0, static_cast<float>(paints.size())));
        const Paint& paint = paints[std::min(pick, paints.size() - 1)];
        std::vector<Vertex> edge;
        for (const Vec3 c : outline(random, 5, random(3, 11))) {
            Vertex v;
            v.position = c;
            v.uv = {paint.uv.x + paint.du.x * c.x + paint.dv.x * c.y,
                    paint.uv.y + paint.du.y * c.x + paint.dv.y * c.y};
            v.color = paint.color;
            edge.push_back(v);
        }
        Shape s;
        s.plate(edge);
        add(s, paint.material, 0.4f, 1.0f);
    }
    // Glass: many small splinters.
    const auto splinters = [&](int count, float from, float to, float r, float g, float b) {
        for (int i = 0; i < count; ++i) {
            const float shade = random(0.75f, 1.0f);
            std::vector<Vertex> edge;
            for (const Vec3 c : outline(random, 3, random(from, to))) {
                Vertex v;
                v.position = c;
                v.color = rgb(r * shade, g * shade, b * shade);
                edge.push_back(v);
            }
            Shape s;
            s.plate(edge);
            add(s, plain, 0.3f, 0.8f);
        }
    };
    splinters(many(hit.end ? 45.0f : 70.0f), 1.6f, 4.0f, 0.78f, 0.90f, 0.88f);
    if (hit.end) {
        splinters(many(9), 2.0f, 5.0f, 1.0f, 0.42f, 0.05f); // indicators
        splinters(many(9), 2.0f, 6.0f, 0.95f, 0.95f, 0.92f); // headlamps
    }
    // Broken plastic: mounts, grille, trim.
    for (int i = 0; i < many(hit.end ? 18.0f : 10.0f); ++i) {
        const float dark = random(0.05f, 0.13f);
        Shape s;
        const float yaw = random(0, kPi);
        s.box({}, {random(1.5f, 5), random(0.6f, 2), 0.5f}, 0, rgb(dark, dark, dark));
        s.box({random(-2, 2), random(-1, 1), 0}, {random(1, 3), random(0.5f, 1.4f), 0.6f}, yaw, rgb(dark, dark, dark));
        add(s, plain, 0.6f, 1.2f);
    }
    // One large part: the bumper's skin, or the strip along the doors. Bent, so of several boxes.
    if (hit.strength > 220) {
        Shape s;
        const float span = hit.end ? hit.width * 0.72f : 46.0f;
        const float broad = hit.end ? 4.2f : 1.6f;
        constexpr int kParts = 7;
        const float bend = random(0.03f, 0.08f) * (random(0, 1) < 0.5f ? -1.0f : 1.0f);
        Vec3 at{-span / 2, 0, 0};
        for (int i = 0; i < kParts; ++i) {
            const float yaw = bend * (static_cast<float>(i) - (kParts - 1) / 2.0f);
            const Vec3 step{std::cos(yaw) * span / kParts, std::sin(yaw) * span / kParts, 0};
            s.box(at + step * 0.5f, {span / kParts * 0.54f, broad, hit.end ? 1.1f : 0.6f}, yaw, rgb(0.09f, 0.09f, 0.10f));
            at = at + step;
        }
        add(s, plain, hit.end ? 1.2f : 0.7f, 2.5f);
    }
    // And a wheel cover that rolls off.
    if (hit.strength > 350) {
        Shape s;
        constexpr int kSpokes = 14;
        for (int i = 0; i < kSpokes; ++i) {
            const float a = 2 * kPi * static_cast<float>(i) / kSpokes, b = 2 * kPi * static_cast<float>(i + 1) / kSpokes;
            const float shade = i % 2 ? 0.56f : 0.46f;
            std::array<Vertex, 3> v;
            v[0].position = {0, 0, 0.8f};
            v[1].position = {std::cos(a) * 9, std::sin(a) * 9, 0};
            v[2].position = {std::cos(b) * 9, std::sin(b) * 9, 0};
            for (Vertex& c : v) {
                c.color = rgb(shade, shade, shade + 0.02f);
            }
            s.plate(v);
        }
        add(s, plain, 0.6f, 1.6f);
    }

    for (std::uint32_t m = 0; m < indices.size(); ++m) {
        if (!indices[m].empty()) {
            mesh_.submeshes.push_back({static_cast<std::uint32_t>(mesh_.indices.size()),
                                       static_cast<std::uint32_t>(indices[m].size()), m});
            mesh_.indices.insert(mesh_.indices.end(), indices[m].begin(), indices[m].end());
        }
    }
    mesh_.vertices = shapes_;
    mesh_.bounds = {{-kReach, -kReach, -300}, {kReach, kReach, 300}};
    for (const Piece& p : pieces_) {
        write(p);
    }
}

void CrashDebris::step(Piece& p, float dt) {
    if (p.still) {
        return;
    }
    if (!p.down) {
        p.velocity.z -= kGravity * dt;
    }
    p.position = p.position + p.velocity * dt;
    p.position.x = std::clamp(p.position.x, -kReach, kReach);
    p.position.y = std::clamp(p.position.y, -kReach, kReach);
    p.tumble += p.spin * dt;
    const float floor = ground_(origin_.x + p.position.x, origin_.y + p.position.y) - origin_.z + p.rest;
    if (!p.down) {
        if (p.position.z > floor || p.velocity.z > 0) {
            return;
        }
        p.position.z = floor;
        p.velocity = {p.velocity.x * 0.6f, p.velocity.y * 0.6f, p.velocity.z * -0.3f};
        p.spin *= 0.6f;
        p.down = p.velocity.z < 45;
        if (!p.down) {
            return;
        }
        p.velocity.z = 0;
        p.spin = 0;
    }
    // On the ground: scrapes to a stop and falls flat, on the nearer side.
    p.position.z = floor;
    const float flat = std::round(p.tumble / kPi) * kPi;
    p.tumble += (flat - p.tumble) * std::min(1.0f, 14 * dt);
    const float v = std::hypot(p.velocity.x, p.velocity.y);
    const float left = std::max(0.0f, v - kScrape * dt);
    p.velocity = v > 0 ? p.velocity * (left / v) : Vec3{};
    p.yaw += v * 0.01f * dt;
    if (left == 0 && std::abs(flat - p.tumble) < 0.02f) {
        p.tumble = flat;
        p.still = true;
    }
}

void CrashDebris::write(const Piece& p) {
    const float cy = std::cos(p.yaw), sy = std::sin(p.yaw), ct = std::cos(p.tumble), st = std::sin(p.tumble);
    const auto turn = [&](Vec3 v) { // about its own X, then about the vertical
        const Vec3 t{v.x, v.y * ct - v.z * st, v.y * st + v.z * ct};
        return Vec3{t.x * cy - t.y * sy, t.x * sy + t.y * cy, t.z};
    };
    for (std::uint32_t i = p.first; i < p.first + p.count; ++i) {
        mesh_.vertices[i].position = p.position + turn(shapes_[i].position);
        mesh_.vertices[i].normal = turn(shapes_[i].normal);
    }
}

bool CrashDebris::advance(float seconds) {
    if (resting_ || !(seconds > 0)) {
        return false;
    }
    seconds = std::min(seconds, 1.0f);
    const int steps = std::max(1, static_cast<int>(std::ceil(seconds / kLongestStep)));
    for (Piece& p : pieces_) {
        if (p.still) {
            continue;
        }
        for (int i = 0; i < steps; ++i) {
            step(p, seconds / static_cast<float>(steps));
        }
        write(p);
    }
    resting_ = std::ranges::all_of(pieces_, &Piece::still);
    return true;
}

std::vector<Vec3> CrashDebris::positions() const {
    std::vector<Vec3> out;
    for (const Piece& p : pieces_) {
        out.push_back(origin_ + p.position);
    }
    return out;
}

} // namespace oe::render
