#pragma once
// A vehicle's cut off roof (docs/presentation.md "Removed parts and crews"): the parts crossing the
// cut get meshes of their own, made once, and what was cut off is drawn as further instances.

#include "scene.hpp"

#include "oe/sim/scene.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace oe::viewer {

class RoofCuts {
public:
    bool empty() const { return vehicles_.empty(); }
    // For one vehicle per frame, before its parts are placed: if `now` takes its roof off, makes or
    // keeps the cut meshes and poses the roof at `time`. `dents`: the vehicle's, already drawn.
    void prepare(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream,
                 const MapStream::PlacedObject& vehicle, const sim::VehicleParts& now,
                 const sim::VehicleParts* before, std::span<const render::Dent> dents, double time);
    // Of the vehicle last prepared. A part wholly above the cut: what takes the place of the
    // vehicle's transform. A part cut in two shows no animated pose.
    const Mat4* world(std::size_t part) const;
    bool cut(std::size_t part) const;
    // After its parts are placed (their visibility is what the roof's pieces follow).
    void place(Scene& scene, float snow);
    void next_vehicle() { current_ = nullptr; }
    // After all vehicles: what was not prepared this frame is taken back.
    void end_frame(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream);

private:
    struct Part {
        std::size_t index = 0;
        render::InstanceSet::Id id = 0;
        bool whole = false;                      // wholly above the cut: moved as it is
        std::optional<std::uint32_t> below;      // drawn on the car
        std::optional<std::uint32_t> above;      // drawn by `piece`
        std::optional<render::InstanceSet::Id> piece;
        Mat4 offset;
    };
    struct Vehicle {
        const Prototype* prototype = nullptr;
        float height = 0;
        std::vector<render::Dent> dents;
        std::vector<std::pair<const CpuModel*, bool>> models; // per part: its model, taken into the cut
        std::vector<Part> parts;
        Aabb box{}; // round everything cut off, vehicle space
        Mat4 moved; // the roof's transform
        bool seen = false;
    };
    void build(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream::PlacedObject& vehicle,
               const Aabb& body, Vehicle& state);
    void release(drivers::Renderer& renderer, GpuAssets& gpu, Scene& scene, const MapStream& stream,
                 std::uint32_t vehicle, Vehicle& state);

    std::unordered_map<std::uint32_t, Vehicle> vehicles_; // by map id
    std::vector<render::InstanceSet::Id> spare_;          // hidden pieces, for reuse
    std::vector<std::pair<const CpuModel*, bool>> models_; // of the vehicle being prepared
    Vehicle* current_ = nullptr;
};

} // namespace oe::viewer
