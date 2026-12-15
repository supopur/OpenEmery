#pragma once
// Debug controls and 3D overlay for fire in `oe-viewer --sim`:
//   N: ignite the burnable object or map fire under the cursor
//   P: toggle the fire debug overlay (heat release, ignition dose, burn state)
//   C: explosion at the cursor (the ground under it)

#include "assets.hpp"
#include "scene.hpp"

#include "oe/codec/legacy/fire.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/sim/runner.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class FireDebug {
  public:
    void prepare_setup(AssetLoader& loader, const model::Map& map, sim::SimSetup& setup, Scene& scene);
    void init(const sim::World& world, const sim::FireSystem& fire, drivers::Renderer& renderer, Scene& scene);
    void handle_input(const drivers::InputFrame& in, Vec3 ray_origin, Vec3 ray_dir,
                      std::optional<Vec3> ground_hit, const sim::Snapshot& snapshot,
                      sim::SimRunner& runner);
    void update(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot& snapshot);
    std::string status(const sim::Snapshot& snapshot) const;
    bool visible() const { return visible_; }
    void set_visible(bool visible) { visible_ = visible; }
    bool ignite_at(Vec3 ray_origin, Vec3 ray_dir, std::optional<Vec3> ground_hit, const sim::Snapshot& snapshot,
                   sim::SimRunner& runner);

  private:
    struct Target {
        sim::ObjectId object;
        sim::FireId fire;
        Vec3 position;
        float radius = 120.0f;
        bool movable = false;
    };

    std::optional<model::FireMaterials> base_materials_;
    std::optional<model::FireMaterials> materials_;
    std::vector<Target> targets_;
    std::unordered_map<std::uint32_t, Vec3> pos_by_id_;
    sim::ObjectId last_ignited_;

    bool visible_ = false; // P: the flames and smoke show the fire; the overlay shows its numbers
    std::optional<render::InstanceSet::Id> instance_;
    std::uint32_t mesh_ = 0;
    std::vector<render::Vertex> vertices_;
};

} // namespace oe::viewer
