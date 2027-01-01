#pragma once
// The cinematic vehicle camera (as GTA's): cuts by itself between good angles of one vehicle. The
// choice of shots depends on the seed only, the place of a shot on where the vehicle was when it
// began and is now. CinematicCamera runs it live; films call the same functions for any time.

#include "oe/core/math.hpp"
#include "oe/render/math.hpp"

#include <cstdint>

namespace oe::studio {

// The ground a camera stays above. Positions in world units, z up.
class Ground {
  public:
    virtual float height(float x, float y) const = 0;

  protected:
    ~Ground() = default;
};

struct VehicleState {
    Vec3 position;     // on the ground, middle of the vehicle
    float heading = 0; // radians, as render::Camera::look_along: 0 is +Y, positive towards +X
    float speed = 0;   // world units a second
};

enum class CinematicShot : std::uint8_t { Passing, FrontCorner, Wheel, HighChase, SideTrack, Helicopter };
inline constexpr int kCinematicShots = 6;

struct CinematicCut {
    std::uint32_t index = 0;
    CinematicShot shot = CinematicShot::HighChase;
    double start = 0;
    float duration = 4;    // 3..6 s
    std::uint64_t bits = 0; // the shot's own choices (side, ...)
};

// The first cut, and the one after `cut`: never the same shot twice in a row.
CinematicCut first_cut(std::uint64_t seed);
CinematicCut next_cut(std::uint64_t seed, const CinematicCut& cut);
CinematicCut cut_at(std::uint64_t seed, double time);

struct CinematicPose {
    Vec3 eye;
    Vec3 aim; // the point looked at
    float focal_mm = 35;
};

// `anchor`: the vehicle when the cut began; `age`: seconds since then.
CinematicPose cinematic_pose(const CinematicCut& cut, const VehicleState& anchor, const VehicleState& now,
                             double age, const Ground& ground);
// The upright orientation of a camera at `eye` looking at `aim`.
render::Quat aim_orientation(Vec3 eye, Vec3 aim);

class CinematicCamera {
  public:
    explicit CinematicCamera(std::uint64_t seed) { reset(seed); }
    void reset(std::uint64_t seed);
    // `dt` seconds after the last call, with the vehicle as it is now.
    const CinematicPose& update(const VehicleState& vehicle, float dt, const Ground& ground);
    const CinematicCut& cut() const { return cut_; }

  private:
    std::uint64_t seed_ = 0;
    CinematicCut cut_;
    VehicleState anchor_;
    CinematicPose pose_;
    double time_ = 0;
    bool anchored_ = false;
};

} // namespace oe::studio
