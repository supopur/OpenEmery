#pragma once
// A mod as one `.oemod` file, or as a folder without what it does not use
// (docs/modding/packaging.md).

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/map_picture.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace oe::bake {

struct ModBakeOptions {
    std::filesystem::path mod;                // the mod's folder, never written to
    std::vector<std::filesystem::path> below; // the game's Data folder, then lower mods
    std::filesystem::path out;                // the .oemod file, or the export folder
    unsigned threads = 0;                     // 0: all cores
    bool keep_unused = false;                 // keep files nothing refers to (junk is still dropped)
    bool dry_run = false;                     // scan and report only
    bool native_maps = true;                  // convert maps to the native form
    bool native_prototypes = true;            // convert prototypes to the native form
    // Return false to cancel. Called from the calling thread.
    std::function<bool(std::string_view stage, std::size_t done, std::size_t total)> progress;
    // Draws a map for the menus of the game and gives a PNG (oe::drivers::draw_map_picture), so that
    // players need not; bake only. Stops when `keep_going` says false. Empty: no pictures.
    std::function<Result<Bytes>(const model::MapPicture& picture, const std::function<bool()>& keep_going)>
        draw_map;
    // Draws the units the mod brings for the game's interface (oe::drivers::draw_unit_pictures): file name and
    // PNG. Bake only; empty: players' games draw them.
    std::function<Result<std::vector<std::pair<std::string, Bytes>>>(const std::function<bool()>& keep_going)>
        draw_units;
};

struct ReportedFile {
    std::string path;
    std::uint64_t size = 0;
    std::string reason;
};

// A material the bake made textures of.
struct ReportedMaterial {
    std::string path;
    std::uint32_t source_side = 0, baked_side = 0; // pixels, the longer side
    std::uint64_t source_bytes = 0, baked_bytes = 0;
};

struct ModBakeReport {
    std::size_t files = 0; // in the mod
    std::size_t kept = 0;
    std::size_t written = 0;
    std::uint64_t bytes_in = 0;      // all files of the mod
    std::uint64_t bytes_out = 0;     // the .oemod, or the files of the export
    std::uint64_t bytes_dropped = 0;
    std::vector<ReportedFile> dropped;    // sorted by path (so by folder)
    std::vector<ReportedFile> by_pattern; // kept only through a pattern
    std::vector<ReportedMaterial> materials;
    std::map<std::string, std::size_t> conversions;
    std::map<std::string, std::size_t> kept_legacy; // why a file was not converted
    std::vector<std::string> warnings, errors;
};

ModBakeReport bake_mod(const ModBakeOptions& options);   // -> one .oemod
ModBakeReport export_mod(const ModBakeOptions& options); // -> a folder of editable files

std::string report_text(const ModBakeReport& report);
std::string report_toml(const ModBakeReport& report);

} // namespace oe::bake
