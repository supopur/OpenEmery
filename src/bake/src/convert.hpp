#pragma once
// One file (or one native map folder) of a mod turned into what goes into the bake or the export.

#include "oe/bake/usage.hpp"
#include "oe/core/bytes.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace oe::bake::detail {

enum class Purpose : std::uint8_t { Bake, Export };

struct Job {
    std::string path;                // the source, or the folder of a native map
    std::vector<std::string> folder; // the map's files, for a folder job
    std::uint64_t size = 0;          // source bytes (for the memory budget)
    bool model_texture_only = false;
    bool opacity_inferred = false; // UsageFile::opacity_inferred
};

struct Output {
    std::string path;
    Bytes data;
    vfs::PackCodec codec = vfs::PackCodec::Deflate;
    vfs::ContentHash hash{};
};

// What became of one material (.oemat.toml).
struct MaterialResult {
    std::string path;
    bool complete = false;                         // its textures hold every map: the pictures can go
    std::uint32_t source_side = 0, baked_side = 0; // pixels, the longer side; 0: not known
    std::uint64_t source_bytes = 0, baked_bytes = 0;
};

struct Converted {
    std::optional<MaterialResult> material;
    std::vector<Output> outputs;
    std::string conversion;  // what was done, "" if copied
    std::string kept_legacy; // why a convertible file was copied
    std::vector<std::string> warnings, errors;
};

// What the material rules ask of a texture, remembered across the models that share it.
struct TextureFact {
    bool usable = false, holes = false, shine_mask = false, invisible = false;
    bool reflection_mask = false;
};
struct TextureFacts {
    std::mutex mutex;
    std::map<std::string, TextureFact> known; // by folded path
};

struct Context {
    const vfs::Vfs& files;   // all layers
    const vfs::Mount& mod;   // the mod's own files
    Purpose purpose;
    bool native_maps = true, native_prototypes = true;
    std::set<std::string> mod_keys; // folded paths of the mod's files
    std::set<std::string> wheels;   // Usage::wheels
    TextureFacts* textures = nullptr;
};

Converted convert(const Context& context, const Job& job);

} // namespace oe::bake::detail
