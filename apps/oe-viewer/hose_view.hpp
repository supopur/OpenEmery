// Fire hoses: one long hose (no couplings in between, the European way) along the way its
// holder walked, from the source's coupling to the nozzle in the hand. A tube near the
// camera, a flat strip far away; a hose is rebuilt only when it moves
// (docs/presentation.md, "Hoses").
#pragma once

#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/render/hose.hpp"
#include "oe/sim/simulation.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::viewer {

class HoseView {
public:
    enum class Style : std::uint8_t { Auto, Flat, Tube };

    // Loads the hose's picture, mod:Textures/firehose.dds (a mod's own wins).
    void start(AssetLoader& loader, drivers::Renderer& renderer, Scene& scene);
    // `hands`: where each holder's hands are this frame, by person id.
    void draw(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
              const std::vector<sim::Snapshot::HoseLine>& hoses,
              const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye);

    void set_style(Style style) { style_ = style; }
    // --hose-stress: this many made-up hoses around the camera's target, their ends moving.
    void stress(std::uint32_t count) { stress_ = count; }
    bool stressed() const { return stress_ > 0; }
    void ground(std::function<float(float, float)> height) { ground_ = std::move(height); }
    // Rebuilds and CPU time of draw() so far, for the benchmark.
    std::string summary() const;

private:
    static constexpr std::size_t kLods = 3;

    struct Slot {
        std::uint32_t mesh = 0;
        render::InstanceSet::Id instance = 0;
        std::uint32_t color = 0;
    };
    struct Shown {
        std::size_t lod = kLods; // none yet
        Slot slot;
        std::uint64_t signature = 0;
        std::optional<Scene::Part> coupling, nozzle; // at the source and at the far end
        bool seen = false;
    };

    render::HoseShape shape(std::size_t lod) const;
    std::optional<Slot> take_slot(drivers::Renderer& renderer, Scene& scene, std::size_t lod, std::uint32_t color);
    void add_stress(Vec3 centre);
    void one(drivers::Renderer& renderer, Scene& scene, MapStream& stream, const sim::Snapshot::HoseLine& line,
             const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye);

    Style style_ = Style::Auto;
    std::uint32_t texture_ = render::kNoTexture;
    std::array<std::vector<Slot>, kLods> free_;
    std::unordered_map<std::uint32_t, Shown> shown_; // by hose id
    std::vector<Vec3> control_, samples_;
    std::vector<render::Vertex> vertices_;
    std::uint32_t stress_ = 0;
    std::function<float(float, float)> ground_;
    std::vector<sim::Snapshot::HoseLine> stress_lines_;
    std::uint64_t frames_ = 0, rebuilds_ = 0;
    double micros_ = 0;
};

} // namespace oe::viewer
