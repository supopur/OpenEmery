#pragma once

#include "oe/editor/map_edit.hpp"
#include "oe/editor/transform.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/native/map.hpp"

#include <functional>
#include <map>
#include <span>
#include <utility>

namespace oe::editor {

// What a native map can hold (codec/native/map.hpp), and what a legacy one can: up to there heights are
// saved a sixteenth of a unit apart, on taller maps up to one unit.
inline constexpr float kMinHeight = codec::native::kMinMapHeight, kMaxHeight = codec::native::kMaxMapHeight;
inline constexpr float kMinUsualHeight = -2032, kMaxUsualHeight = 2063.9375f;
inline constexpr float kHeightStepsPerUnit = 16;

// Brush radii the interface offers, in world units, and the step of the [ and ] keys.
inline constexpr float kMinSculptRadius = 1 * kUnitsPerMetre, kMaxSculptRadius = 80 * kUnitsPerMetre;
inline constexpr float kMinPaintRadius = 2 * kUnitsPerMetre, kMaxPaintRadius = 15 * kUnitsPerMetre;
inline constexpr float kBrushKeyStep = 1.15f;

inline constexpr std::size_t kMaxRoadPoints = 8192;  // of a street after reshaping
inline constexpr std::size_t kMaxPaintCorners = 128; // of one painted or paved polygon
inline constexpr std::size_t kMaxPaintStamps = 4096; // of one paint drag

enum class Sculpt { Raise, Lower, Smooth, Level, Noise, Terrace, Grade };

// All distances in world units. Grade interpolates the elevations of the stroke ends.
struct Brush {
    Sculpt mode = Sculpt::Raise;
    float radius = 400, hardness = 0.35f, opacity = 1, amount = 25, level = 0;
    float minimum = kMinHeight, maximum = kMaxHeight, max_slope = 90;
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
std::vector<Vec3> stroke_outline(std::span<const Vec3> path, float radius,
                                 std::size_t max_points = kMaxPaintCorners);

// The stamps of one paint drag. Where the cursor leaves the ground a piece ends, and the next
// stamp starts another one, so nothing is painted across the gap.
class PaintPath {
  public:
    // Adds a stamp once the brush has travelled far enough since the last one of its piece.
    void add(Vec3 at, float radius);
    void lift() { down_ = false; }
    void clear();
    bool full() const { return count_ >= kMaxPaintStamps; }
    const std::vector<std::vector<Vec3>>& pieces() const { return pieces_; }

  private:
    std::vector<std::vector<Vec3>> pieces_;
    std::size_t count_ = 0;
    bool down_ = false;
};
std::vector<Elevation> heightmap_changes(const model::Heightfield& field, const codec::image::GrayImage& image,
                                         float low, float high, bool north_first);
// `stays` names positions (as they are before the change) that do not go with the ground.
void apply_heights(MapEdit& edit, std::vector<Elevation> changes, std::string label,
                   const std::function<bool(const Vec3&)>& stays = {});
// Cuts or fills the ground to the street's profile. The street, and whatever already lies at its
// profile within the graded strip, stays where it is.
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
