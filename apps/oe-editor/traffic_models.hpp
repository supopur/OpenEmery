#pragma once
// The vehicles of the traffic preview as the mounted game and mods have them: civil cars, trucks and
// buses and the emergency services. Without a game there are none, and the preview draws plain boxes.

#include "map_view.hpp"

#include "oe/roads/preview.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace oe::editor_app {

class TrafficModels {
  public:
    explicit TrafficModels(MapView& view);
    TrafficModels(const TrafficModels&) = delete;
    TrafficModels& operator=(const TrafficModels&) = delete;
    ~TrafficModels() { hide(); }

    // Asks for the models the first time. False while they load; then the preview has them.
    bool load(roads::Preview& preview);
    // Puts the vehicles in the scene; they are drawn with the next picture.
    void show(const roads::Preview& preview, float dt);
    void hide();
    // Whether it is in the scene and needs no box.
    bool drawn(const roads::Preview::Vehicle& v) const { return v.model < models_.size(); }

  private:
    struct Wanted {
        roads::Preview::Kind kind;
        std::string path;
    };
    struct Model {
        std::shared_ptr<const viewer::Prototype> prototype;
        Vec3 origin; // what stands at the vehicle's place: the middle of its box, at the wheels' foot
        float wheelbase = 0;
        std::vector<std::vector<viewer::Scene::Part>> copies; // kept when nobody uses them
        std::size_t used = 0, shown = 0;
    };
    struct Motion {
        float turned = 0; // how far it has driven, for the wheels
        float heading = 0, steer = 0;
        std::uint64_t frame = 0;
    };
    void collect();

    MapView& view_;
    bool collected_ = false;
    std::vector<Wanted> wanted_;
    std::vector<Model> models_; // as in the preview's fleet
    std::vector<roads::Preview::Model> fleet_;
    std::unordered_map<std::uint32_t, Motion> motion_; // by vehicle
    std::uint64_t frame_ = 0;
};

} // namespace oe::editor_app
