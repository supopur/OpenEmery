#pragma once
// Shadows of vehicles' emergency lamps (docs/presentation.md "Lights", "Shadows of emergency
// lights"): one map per vehicle, four faces around a point above its lamps. While the vehicle
// stands, its map is baked once and re-baked only when it or something near it moves; moving
// vehicles get one of the few maps that are drawn every frame. Nothing here touches the GPU.

#include "oe/core/math.hpp"
#include "oe/render/instances.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/shadows.hpp"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace oe::render {

inline constexpr std::uint32_t kEmergencyAtlas = 2048; // texels per side
inline constexpr std::uint32_t kEmergencyTile = 256;   // a vehicle's: 2 x 2 faces
inline constexpr std::uint32_t kEmergencyFace = 128;
inline constexpr std::uint32_t kEmergencySlots = 64;
inline constexpr std::uint32_t kEmergencyMoving = 4; // the first slots: drawn every frame

struct EmergencyShadowFrame {
    std::uint32_t count = 0;               // faces to draw this frame
    std::vector<ShadowRender> renders;     // the first `count`; x, y: texels of the atlas
    std::uint32_t lit = 0, baked = 0;      // vehicles with a shadow; faces baked (statistics)
};

class EmergencyShadows {
  public:
    std::uint32_t moving_limit = kEmergencyMoving; // fewer: searchlights and lamps took the budget
    std::uint32_t bake_faces = 8;                  // of standing vehicles, per frame at most

    // After LightFrameBuilder::end(): picks maps for the frame's vehicles (the nearest to `focus`
    // first), draws what changed and tells the light records. `all`: bake everything now
    // (screenshots).
    const EmergencyShadowFrame& prepare(InstanceSet& instances, LightFrameBuilder& lights, Vec3 focus,
                                        double time, bool all = false);
    void clear(); // another map
    const EmergencyShadowFrame& frame() const { return frame_; }
    std::uint32_t moving() const { return moving_; } // moving vehicles given a map, last prepare()

  private:
    struct Track {
        Vec3 origin;
        float heading[2] = {};
        double moved_at = -1e30;
        double seen_at = 0;
    };
    struct Slot {
        std::uint32_t id = 0;
        bool used = false, drawn = false;
        Vec3 origin;                  // where it was baked from
        std::uint64_t signature = 0;  // of what stands around
        double seen_at = 0;
    };
    void add_faces(InstanceSet& instances, std::uint32_t slot, Vec3 origin, const CullFilter& filter);

    std::array<Slot, kEmergencySlots> slots_{};
    std::unordered_map<std::uint32_t, Track> tracks_;
    std::vector<std::pair<float, std::uint32_t>> order_; // distance, candidate
    EmergencyShadowFrame frame_;
    std::uint32_t turn_ = 0; // which standing maps are checked this frame
    std::uint32_t moving_ = 0;
};

// What belongs to the vehicle itself, for the casters of its lamps' maps: its model's box
// (object space) grown a little, in the vehicle's space (`rows`: object to world, the first three
// rows of its matrix). A vehicle never shadows its own lamps (they sit outside and shine outward),
// but things beside it do. Nullopt if the box is empty or the matrix cannot be inverted.
std::optional<CullFilter::Body> vehicle_body(const float (&rows)[3][4], const Aabb& body);

// The view of face 0 .. 3 (+x, -x, +y, -y) from `origin`, depth 0 .. 1, as lighting.glsl reads it.
Mat4 emergency_face(Vec3 origin, std::uint32_t face);

} // namespace oe::render
