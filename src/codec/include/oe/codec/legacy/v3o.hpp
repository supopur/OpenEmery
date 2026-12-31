#pragma once
// Vision text models (.v3o). See docs/formats/v3o.md.
//
// The reader is lenient on purpose: mods ship hand-edited and third-party-exported
// files with stray lines, wrong counts, missing headers and mixed line endings,
// and the original game loads them. Lines it cannot use are skipped and reported
// as warnings. It fails only when there is no model in the file at all.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/mesh.hpp"

#include <string>
#include <vector>

namespace oe::codec::legacy {

// `data` is the plain file content (container already unwrapped by the VFS).
// Warnings, if requested, describe every skipped or repaired line.
Result<model::Mesh> read_v3o(ByteView data, std::vector<std::string>* warnings = nullptr);

// Only bounds and clip names/key durations are meaningful. Falls back to
// the full decoder when bounds must be derived or the mesh is baked.
Result<model::Mesh> read_v3o_summary(ByteView data, bool include_clips);

} // namespace oe::codec::legacy
