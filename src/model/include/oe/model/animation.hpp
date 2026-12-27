#pragma once
// Skeletal animation: named clips of per-bone local transforms sampled at keys.
//
// A clip stores, for every key, the time of the key, a bounding box of the posed
// model and one parent-relative transform per bone. Bone order is the order of the
// skeleton the animation belongs to; the skeleton itself (parents, bind pose
// meshes) lives with the mesh, not here. All strings are UTF-8.
//
// Units: lengths (bounds, matrix translations) are in the model units of the
// mesh the animation belongs to, NOT metres: the scale of those units relative to
// metres is not known yet, so values are kept as stored. Times are milliseconds.

#include "oe/core/math.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace oe::model {

// Ground speeds the shared person clips are animated for, world units per second: how fast the
// planted foot of the base adult_anim.vmo moves back (docs/legacy/animations.md "Gait estimates").
// People move at these speeds, so their clips play at the rate they were made.
inline constexpr float kPersonWalkClipSpeed = 75;
inline constexpr float kPersonRunClipSpeed = 132;

struct ClipPlayback {
    bool loop = true;
    float speed = 1;
};

// Durations after playback speed, in seconds. Use these fallbacks only when
// the mounted person animation set has no matching timeline.
struct PersonActionTimes {
    float scout_sit = 2.333f, scout_stand = 2.333f;
    float put_toolbag = .633f, lift_toolbag = .500f;
    // One pass of each shared person clip, keyed by lower-case name, for temporary interruptions.
    std::unordered_map<std::string, float> clip_seconds;
};

struct BoneTrack {
    std::string bone;
    // One transform per key, parent-relative (local space). Row-major, acting on
    // column vectors, translation in m[0][3], m[1][3], m[2][3] (see oe/core/math.hpp).
    std::vector<Mat4> local_transforms;

    bool operator==(const BoneTrack&) const = default;
};

struct AnimationClip {
    std::string name;
    // Time of each key from the start of the clip, in milliseconds. Starts at 0 and
    // never decreases; two keys may share a time. The clip lasts key_times_ms.back().
    std::vector<std::uint32_t> key_times_ms;
    // Bounding box of the posed model at each key, in model space. Same size as key_times_ms.
    std::vector<Aabb> key_bounds;
    // One track per bone; every track has key_times_ms.size() transforms.
    std::vector<BoneTrack> tracks;

    bool operator==(const AnimationClip&) const = default;
};

struct SkeletalAnimationSet {
    std::vector<AnimationClip> clips;

    bool operator==(const SkeletalAnimationSet&) const = default;
};

} // namespace oe::model
