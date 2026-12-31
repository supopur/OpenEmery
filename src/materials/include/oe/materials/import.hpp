#pragma once
// A downloaded set of pictures (a zip of Poly Haven, ambientCG, ..., a folder or single files) -> a material and
// the files that go into the mod. Nothing is written here: the caller shows the proposal, the modder changes it
// and the caller writes `files` and codec::native::write_material.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/surface_material.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace oe::materials {

struct NamedFile {
    std::string name; // UTF-8, '/' between folders, never absolute and without ".."
    Bytes data;
};

// The entries of a zip archive (stored and deflated, zip64 too). Limits: 4096 entries, 1 GiB an entry and
// 4 GiB in all, unpacked; encrypted entries, links and names that lead out of the folder are errors.
// `wanted` (may be empty: all) picks entries by name before anything is unpacked.
Result<std::vector<NamedFile>> read_zip(ByteView data, bool (*wanted)(std::string_view name) = nullptr);

// Is this a picture a material can use (by its ending)?
bool is_picture(std::string_view name);

// The pictures of a zip, a folder (not its subfolders' subfolders) or one picture with those beside it that
// share its name stem.
Result<std::vector<NamedFile>> open_source(const std::filesystem::path& path);

struct Proposal {
    std::string name;                 // "cobblestone_floor_01": a file name for the material
    model::SurfaceMaterial material;  // map paths are the names of `files`
    std::vector<NamedFile> files;     // only those the material uses
    std::vector<std::string> notes;   // what was recognised, decided and left out; short sentences
    std::vector<std::string> unused;  // pictures nobody could place
};
// Tells the maps by their names (diff, col, nor_gl, nor_dx, rough, gloss, disp, ao, metal, arm, orm, rma,
// opacity, emission, ... docs/materials-plan.md), takes the best of several formats or sizes of the same map
// and measures what names do not say (the height's middle). An error if no base colour is found.
Result<Proposal> propose(std::vector<NamedFile> files, std::string_view source_name);

} // namespace oe::materials
