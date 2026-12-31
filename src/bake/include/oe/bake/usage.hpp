#pragma once
// Which files of a mod are used (docs/modding/packaging.md). A scan, not a proof: names built at
// run time are covered by keeping whatever a string fragment could name, and by keeping the
// folders the engine looks in by a computed name. When in doubt a file is kept.

#include "oe/core/bytes.hpp"

#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace oe::vfs {
class Vfs;
}

namespace oe::bake {

struct ModFile {
    std::string path; // as the mod's mount stores it
    std::uint64_t size = 0;
};

struct UsageFile {
    std::string path;
    std::uint64_t size = 0;
    bool used = false;
    bool junk = false;       // never kept: OS metadata, backups, archives, editor folders, saves
    bool by_pattern = false; // used only through a folder, a fragment or a `%` pattern
    bool model_texture_only = false; // every reference to it is a model's material texture
    bool opacity_inferred = false;   // a model reads it to decide which parts are glass
    // Folded paths of the materials that read this picture, if nothing else does: a bake that writes
    // their textures leaves it out.
    std::vector<std::string> source_of;
    std::string why;                 // the first reason to keep it (or to drop it)
};

struct Usage {
    std::vector<UsageFile> files; // the mod's files, sorted by case-folded path
    std::set<std::string> wheels; // folded keys of prototypes attached as wheels
    std::vector<std::string> warnings;
    bool cancelled = false;
};

struct UsageOptions {
    unsigned threads = 0; // 0: all cores
    std::function<bool(std::string_view stage, std::size_t done, std::size_t total)> progress;
};

// `files` holds the game, the lower mods and this mod on top; `mod` lists this mod's own files.
Usage scan_usage(const vfs::Vfs& files, const std::vector<ModFile>& mod, const UsageOptions& options = {});

// Whether a path is one that is never kept.
bool is_junk_path(std::string_view path);

// A keep-list line against a case-folded path: `*` matches anything (also `/`), `?` one byte.
bool glob_match(std::string_view pattern, std::string_view text);

inline constexpr std::string_view kKeepFile = "oe-keep.txt";

} // namespace oe::bake
