#pragma once
// What a joint scene shows (docs/presentation.md "Removed parts and crews"): parts taken off a
// vehicle and the crew's clips, both drawn from the snapshot alone.

#include "scene.hpp"

#include "oe/sim/scene.hpp"
#include "oe/sim/simulation.hpp"

#include <cstddef>
#include <vector>

namespace oe::viewer {

// Whether this part of a placed vehicle is what was taken off. A roof is not a part: never (roof_view.hpp).
bool is_removed(const sim::RemovedPart& removed, const Scene::Part& part, const PrototypePart& prototype);

// The parts taken off one vehicle, posed at a view time. Kept between frames: no allocation once grown.
class PartRemovals {
public:
    // `before`: the previous snapshot's entry or null; it still holds while `time` is before the
    // newer move's start.
    void pose(const sim::VehicleParts& now, const sim::VehicleParts* before,
              const MapStream::PlacedObject& vehicle, double time);
    void clear() { of_part_.clear(); }
    // For the vehicle's part of this index: what takes the place of the vehicle's transform, or
    // null while the part is on the car.
    const Mat4* world(std::size_t part) const {
        return part < of_part_.size() && of_part_[part] >= 0
                   ? &worlds_[static_cast<std::size_t>(of_part_[part])]
                   : nullptr;
    }

private:
    std::vector<int> of_part_; // index into worlds_, -1: on the car
    std::vector<Mat4> worlds_;
};

// The person's place in a running scene at view time `time`, or null: then it acts as usual.
const sim::SceneActor* scene_actor(const sim::Snapshot& latest, const sim::Snapshot& previous,
                                   sim::ObjectId person, double time);

} // namespace oe::viewer
