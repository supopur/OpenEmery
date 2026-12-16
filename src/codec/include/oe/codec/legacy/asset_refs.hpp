#pragma once
// What kind of asset a file is, what other files it names, and where the game looks for them:
// what the editor's asset database needs, without it knowing any format.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/asset.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::legacy {

// By the file's extension; nullopt for files that are not assets (scripts, specs, ...).
std::optional<model::AssetKind> asset_kind(std::string_view path);

// The references a file makes, as written in it, each once. Empty for sounds and textures.
Result<std::vector<std::string>> asset_references(model::AssetKind kind, ByteView data);

// The paths the game would try, in order, for `reference` found in the file `referrer`.
std::vector<std::string> reference_candidates(std::string_view referrer, std::string_view reference);

// The mod's own description of itself in a legacy mod folder (e4mod.info).
inline constexpr std::string_view kLegacyModInfoFile = "e4mod.info";
Result<model::ModInfo> read_legacy_mod_info(ByteView data);
// The program in the game's own folder, by which the folder is known (lower case).
inline constexpr std::string_view kLegacyGameProgram = "em4.exe";

} // namespace oe::codec::legacy
