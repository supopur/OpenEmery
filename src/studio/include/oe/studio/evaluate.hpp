#pragma once
// What a film shows at a moment. Preview and export call the same function.

#include "oe/model/look.hpp"
#include "oe/render/shot.hpp"
#include "oe/studio/cinematic.hpp"
#include "oe/studio/project.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace oe::studio {

// A unit at a moment. Its own axes: +X right, +Y forward, +Z up.
struct UnitState {
    Vec3 position;
    render::Quat rotation;
};

// What the evaluation needs to know of the replay. Times are replay seconds.
class SceneQuery : public Ground {
  public:
    // Empty: the unit is not there at that time.
    virtual std::optional<UnitState> unit(std::uint32_t id, double replay_time) const = 0;
    // What the look files give then; "look." tracks are laid over it.
    virtual model::LookValues base_look(double /*replay_time*/) const { return {}; }

  protected:
    ~SceneQuery() = default;
};

// One clip's picture. A camera whose unit is gone stays where the unit was last seen (up to 30 s
// back); never seen: at its "position" track, else 10 m above the map's origin looking down.
struct ClipView {
    std::size_t clip = 0; // index
    double clip_time = 0;
    double replay_time = 0;
    std::uint32_t camera = 0; // id; 0: the clip has none
    render::Shot shot;
    render::SceneOverrides overrides;
    std::vector<Bolt> bolts; // struck within the last second; `time` is then their age
    std::vector<UnitLook> units;
};

struct TitleState {
    std::uint32_t id = 0;
    float opacity = 0;
};

struct SoundState {
    std::uint32_t id = 0;
    double position = 0; // seconds into the file
    float volume = 1;
};

struct FilmFrame {
    bool valid = false; // false: no clips
    ClipView view;
    std::optional<ClipView> next; // during a crossfade
    float mix = 0;                // of `next` in the picture, 0..1
    float fade = 0;               // 0..1 towards black
    std::vector<TitleState> titles;
    std::vector<SoundState> sounds;
};

// `output_time` is kept within the film. Reuses the vectors of `out`.
void evaluate(const Project& project, double output_time, const SceneQuery& scene, FilmFrame& out);
// One clip at its own time; `output_time` drives the shake.
void evaluate_clip(const Project& project, std::size_t index, double clip_time, double output_time,
                   const SceneQuery& scene, ClipView& out);
// A shot from where the eye is: the lens' focus is also the camera's pivot distance.
render::Shot make_shot(Vec3 eye, render::Quat orientation, const render::Lens& lens);

} // namespace oe::studio
