#pragma once
// The viewer's names for the asset loading, which is in src/assets since the editor uses it too.

#include "oe/assets/assets.hpp"

namespace oe::viewer {

using assets::asset_key;
using assets::AssetLoader;
using assets::AssetStats;
using assets::CpuModel;
using assets::CpuTexture;
using assets::GpuAssets;
using assets::GpuModel;
using assets::parent_path;
using assets::Prototype;
using assets::PrototypeLights;
using assets::PrototypePart;
using assets::PrototypeParticles;

} // namespace oe::viewer
