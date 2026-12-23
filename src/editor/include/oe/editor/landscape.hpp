#pragma once

#include "oe/editor/map_edit.hpp"
#include "oe/codec/image/image.hpp"

#include <map>
#include <span>
#include <utility>

namespace oe::editor {

enum class Sculpt { Raise, Lower, Smooth, Level, Noise, Terrace, Grade };

// All distances in world units. Grade interpolates the elevations of the stroke ends.
struct Brush {
    Sculpt mode = Sculpt::Raise;
    float radius = 400, hardness = 0.35f, opacity = 1, amount = 25, level = 0;
    float minimum = -2032, maximum = 2063.9375f, max_slope = 90;
    unsigned seed = 1;
};

struct Elevation {
    std::uint32_t index;
    float before, after;
};

// Retain the strongest influence per sample. A slow drag and a fast one over the
// same line produce the same surface. All filters read the untouched document.
class Stroke {
  public:
    void sweep(const model::Heightfield& field, Vec3 a, Vec3 b, const Brush& brush);
    std::vector<Elevation> changes() const;
    std::vector<Elevation> take_preview() { return std::exchange(preview_, {}); }

  private:
    struct Sample {
        float weight, distance;
        Elevation edit;
    };
    std::map<std::uint32_t, Sample> samples_;
    std::vector<Elevation> preview_;
};

// The outline of a round brush dragged along `path`: one polygon of at most `max_points` that does
// not cross itself (a loop's middle is filled). Empty if there is nothing to outline.
std::vector<Vec3> stroke_outline(std::span<const Vec3> path, float radius, std::size_t max_points = 128);
std::vector<Elevation> heightmap_changes(const model::Heightfield& field, const codec::image::GrayImage& image,
                                         float low, float high, bool north_first);
void apply_heights(MapEdit& edit, std::vector<Elevation> changes, std::string label);
void grade_road(MapEdit& edit, const model::MapEntity& road, float shoulder, float feather);
enum class RoadShape { Round, Subdivide, Straighten, Grade, Drape };
bool shape_road(model::MapEntity& road, RoadShape action, float spacing, const model::Heightfield& field);
// Positive offset is to the left of travel. Corners use limited mitres.
std::vector<Vec3> parallel_line(const model::MapEntity& road, float offset, bool relative = false);
std::vector<Vec3> road_outline(const model::MapEntity& road);
// A local coordinate frame at a distance along a street, for crossings and bays.
struct RoadSection {
    Vec3 centre;
    Vec2 forward;
    float half_width;
    Vec3 point(float along, float left) const;
    std::vector<Vec3> rectangle(float length, float from_left, float to_left) const;
};
std::optional<RoadSection> road_section(const model::MapEntity& road, float distance);
bool connect_ends(model::MapEntity& road, const MapDocument& document, ElementId self,
                  float distance, float tolerance);
} // namespace oe::editor
