#include "oe/codec/legacy/collision.hpp"

#include <cmath>

namespace oe::codec::legacy {
namespace {

constexpr std::size_t kMaxShapes = 64; // bad mod data must not make thousands
constexpr float kMaxSize = 100000;

// Rz(roll) * Ry(pitch) * Rx(yaw): the engine's names, though "Roll" turns about the vertical
// (docs/formats/e4p.md).
Mat3 euler(float yaw, float pitch, float roll) {
    const float cx = std::cos(yaw), sx = std::sin(yaw), cy = std::cos(pitch), sy = std::sin(pitch),
                cz = std::cos(roll), sz = std::sin(roll);
    Mat3 m;
    m.m = {{{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx},
            {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx},
            {-sy, cy * sx, cy * cx}}};
    return m;
}

bool sane(float v) {
    return std::isfinite(v) && std::abs(v) < kMaxSize;
}

void collect(const model::PropertyNode& n, Vec3 origin, int depth, std::vector<model::CollisionShape>& out) {
    if (depth > 6 || out.size() >= kMaxShapes) {
        return;
    }
    auto get = [&](const char* key) { return n.get_float(key).value_or(0); };
    if (n.name == "RigidBody") {
        origin = {origin.x + get("x"), origin.y + get("y"), origin.z + get("z")};
    }
    if (n.name == "Geom") {
        model::CollisionShape s;
        s.centre = {origin.x + get("x"), origin.y + get("y"), origin.z + get("z")};
        s.rotation = euler(get("Yaw"), get("Pitch"), get("Roll"));
        const int type = n.get_int("class").value_or(1);
        const float radius = get("radius");
        if (type == 2) {
            s.type = model::CollisionShape::Type::Sphere;
            s.half = {radius, radius, radius};
        } else if (type == 3 || type == 4) {
            s.type = model::CollisionShape::Type::Cylinder;
            s.half = {radius, radius, get("length") * 0.5f};
        } else {
            s.half = {get("width") * 0.5f, get("height") * 0.5f, get("length") * 0.5f};
        }
        const bool ok = sane(s.centre.x) && sane(s.centre.y) && sane(s.centre.z) && sane(s.half.x) &&
                        sane(s.half.y) && sane(s.half.z) && s.half.x > 0 && s.half.y > 0 && s.half.z > 0 &&
                        std::isfinite(s.rotation.m[0][0]) && std::isfinite(s.rotation.m[2][2]);
        if (ok) {
            out.push_back(s);
        }
        return;
    }
    for (const auto& child : n.children) {
        collect(child, origin, depth + 1, out);
    }
}

} // namespace

std::vector<model::CollisionShape> collision_shapes(const model::PropertyDocument& doc) {
    std::vector<model::CollisionShape> out;
    const model::PropertyNode* proto = doc.root.child("Prototype");
    if (!proto || proto->get_int("Collision").value_or(1) == 0) {
        return out;
    }
    const model::PropertyNode* physics = proto->child("PhysicsObject");
    if (!physics) {
        return out;
    }
    const Vec3 origin{physics->get_float("modelTransX").value_or(0), physics->get_float("modelTransY").value_or(0),
                      physics->get_float("modelTransZ").value_or(0)};
    collect(*physics, origin, 0, out);
    return out;
}

} // namespace oe::codec::legacy
