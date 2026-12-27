#pragma once
// A mod's `OpenEmery/scenes.toml`: joint scenes (model::SceneDef, docs/sim.md "Joint scenes").
// Anything wrong inside a file is left out with a warning; the reader does not crash on bad
// input.

#include "oe/model/scene.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::native {

inline constexpr std::string_view kSceneFile = "OpenEmery/scenes.toml";

// One mod's file, as vfs.read_layers gives it.
struct SceneLayer {
    std::string where;     // for warnings, such as "<folder>/OpenEmery/scenes.toml"
    std::string_view text; // must outlive the call
};

struct SceneFile {
    std::vector<model::SceneDef> scenes; // in the order first declared
    std::vector<std::string> warnings;   // each starts with its layer's `where`
};

// `layers` lowest first: a later scene replaces an earlier one of the same name. A scene with a
// bad role, part or phase is left out whole (an earlier one of its name stays); a layer that is
// not TOML or is over 256 KB is skipped. Numbers out of range are clamped, lists over their
// limit are cut.
SceneFile read_scenes(std::span<const SceneLayer> layers);

} // namespace oe::codec::native
