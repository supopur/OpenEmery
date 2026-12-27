#pragma once
// What flies off a struck vehicle and stays on the road (docs/presentation.md "Debris"):
// chips of its own paintwork, broken plastic, glass, a wheel cover, a bumper or a trim strip.
// Looks only: made and moved on the client, nothing here touches the simulation (D-093).
//
// All pieces of one hit are one mesh whose vertices move until the last piece lies still. A piece
// is flat in its own XY plane, tumbles about a level axis and settles flat on the ground.

#include "oe/core/math.hpp"
#include "oe/render/mesh.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace oe::render {

struct CrashHit {
    Vec3 point;          // on the bodywork, world space
    Vec3 out{1, 0, 0};   // unit length, level, away from the vehicle
    Vec3 velocity;       // of the vehicle after the hit, world units per second
    float strength = 0;  // change of its velocity: how much breaks
    float width = 80;    // of the vehicle
    bool end = false;    // struck at the front or rear: bumper and lamps, not doors
    std::uint32_t seed = 0;
};

class CrashDebris {
  public:
    using Ground = std::function<float(float x, float y)>;

    // `body`: the vehicle's main mesh, for the paint chips, placed by `body_to_world`. The mesh gets
    // the body's materials in the same order (the caller binds their textures) and an untextured one.
    CrashDebris(const CrashHit& hit, const RenderMesh& body, const Mat4& body_to_world, Ground ground);

    // Moves the pieces on; true if vertices changed.
    bool advance(float seconds);
    bool resting() const { return resting_; }

    // Vertices are relative to origin(); the bounds hold everything that can fly from there.
    const RenderMesh& mesh() const { return mesh_; }
    Vec3 origin() const { return origin_; }
    std::size_t pieces() const { return pieces_.size(); }
    // The middle of every piece, world space.
    std::vector<Vec3> positions() const;

  private:
    struct Piece {
        Vec3 position, velocity; // relative to origin_
        float yaw = 0, tumble = 0, spin = 0;
        float rest = 0;          // its middle lies this high
        std::uint32_t first = 0, count = 0; // vertices
        bool down = false, still = false;
    };
    void step(Piece& p, float dt);
    void write(const Piece& p);

    RenderMesh mesh_;
    std::vector<Vertex> shapes_; // the pieces' vertices in their own space
    std::vector<Piece> pieces_;
    Vec3 origin_;
    Ground ground_;
    bool resting_ = false;
};

} // namespace oe::render
