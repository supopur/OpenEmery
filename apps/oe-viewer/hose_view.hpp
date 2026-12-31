// Fire hoses: one long hose (no couplings in between, the European way) along the way its
// holder walked, from the source's coupling to the nozzle in the hand. It is drawn in parts of
// some 25 m that are culled, coarsened by distance and rebuilt each by itself, so that
// kilometres of hose cost little (docs/presentation.md, "Hoses").
#pragma once

#include "scene.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/render/hose.hpp"
#include "oe/sim/snapshot.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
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
    void set_time(double seconds) { now_ = seconds; } // for swaying; never called: the steady clock
    void draw(drivers::Renderer& renderer, Scene& scene, MapStream& stream,
              const std::vector<sim::Snapshot::HoseLine>& hoses,
              const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye);

    // After a jump in a replay: the hoses lie as the state has them, without easing from before.
    void restart() {
        for (auto& [id, shown] : shown_) {
            shown.built = false;
            shown.easing = false;
        }
    }

    void set_style(Style style) { style_ = style; }
    // --hose-stress: this many made-up hoses around the camera's target, their ends moving.
    void stress(std::uint32_t count) { stress_ = count; }
    bool stressed() const { return stress_ > 0; }
    void ground(std::function<float(float, float)> height) { ground_ = std::move(height); }
    // Rebuilds and CPU time of draw() so far, for the benchmark.
    std::string summary() const;

private:
    static constexpr std::size_t kLods = 4; // fine tube, coarse tube, strip, coarse strip

    // A mesh from the pool, for parts of one shape.
    struct Slot {
        std::uint32_t mesh = 0;
        render::InstanceSet::Id instance = 0;
        std::uint32_t sides = 0, samples = 0;
        std::uint32_t color = 0; // 0: the picture; kPlain: only the vertices' colours
    };
    struct Part {
        std::size_t lod = kLods; // none yet
        std::optional<Slot> slot;
        std::uint64_t signature = 0;
        Aabb bounds;
        bool sways = false;
    };
    struct Shown {
        std::vector<Part> parts;
        std::uint32_t version = 0;
        Vec3 from, to, end; // as last drawn
        bool in_hand = false, built = false;
        std::vector<Vec3> path; // as last drawn
        bool easing = false;    // on its way to the points of the simulation (a surge)
        std::optional<Scene::Part> coupling, nozzle; // at the source and at the far end
        bool seen = false;
    };

    static constexpr std::uint32_t kPlain = 0x1000000;

    std::size_t wanted_lod(const Part& part, Vec3 eye) const;
    render::HoseShape shape(const sim::HoseLook& look, float width, std::size_t lod) const;
    std::optional<Slot> take_slot(drivers::Renderer& renderer, Scene& scene, std::uint32_t sides,
                                  std::uint32_t samples, std::uint32_t color);
    void give_back(Scene& scene, Part& part);
    void trace(const sim::Snapshot::HoseLine& line, const std::vector<Vec3>& path, float width, Vec3 from, Vec3 end);
    void build(drivers::Renderer& renderer, Scene& scene, const sim::Snapshot::HoseLine& line, float width,
               Part& part, std::size_t first, std::size_t last);
    void fittings(Scene& scene, MapStream& stream, Shown& shown, Vec3 from);
    bool ease(Shown& shown, const sim::Snapshot::HoseLine& line) const;
    void add_stress(Vec3 centre);
    void one(drivers::Renderer& renderer, Scene& scene, MapStream& stream, const sim::Snapshot::HoseLine& line,
             const std::unordered_map<std::uint32_t, Vec3>& hands, Vec3 eye);

    Style style_ = Style::Auto;
    std::uint32_t texture_ = render::kNoTexture;
    std::vector<Slot> free_;
    std::unordered_map<std::uint32_t, Shown> shown_; // by hose id
    // The hose being drawn: its points, the piece (HoseLine::segments) that leads to each, and the
    // length up to each.
    std::vector<Vec3> control_, points_;
    std::vector<std::uint32_t> piece_;
    std::vector<float> laid_;
    std::vector<render::HoseSample> samples_;
    std::vector<render::HoseCross> cross_;
    std::vector<render::Vertex> vertices_;
    std::uint32_t stress_ = 0;
    std::function<float(float, float)> ground_;
    std::vector<sim::Snapshot::HoseLine> stress_lines_;
    std::uint64_t frames_ = 0, rebuilds_ = 0;
    std::uint32_t lod_changes_ = 0; // in this frame
    float clock_ = 0;               // seconds, for swaying
    std::optional<double> now_;     // set_time()
    float step_ = 0;                // since the last frame
    double micros_ = 0;
};

} // namespace oe::viewer
