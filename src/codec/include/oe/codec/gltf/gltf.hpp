#pragma once
// glTF 2.0 (`.gltf`, `.glb`) <-> model::Mesh (docs/editor-plan.md 3.5, D-118). The file is parsed by
// cgltf, wrapped here so that a bad file is an error and never a crash: limits on sizes, every
// index checked, nothing trusted. Not a legacy format.
//
// What is imported: the meshes of the scene's nodes (triangles, strips and fans) with positions,
// normals, the first UV set and vertex colours, placed by their node transforms; skins (joints,
// inverse bind matrices, per-vertex influences) and skeletal animations; materials (base colour
// texture, alpha mode, double sided); named empty nodes as attachment points (wheel centres, door
// hinges, light positions). **Not yet:** morph targets (a warning says so), tangents, other
// materials' maps, cameras and lights.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/mesh.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace oe::codec::gltf {

struct ImportSettings {
    // Engine units per glTF metre (docs/editor-plan.md 3.5: 50 per metre, **likely**).
    float scale = 50;
    // glTF is Y up; false: the file is already Z up and only scaled.
    bool y_up = true;
    bool operator==(const ImportSettings&) const = default;
};

// `<model>.import.toml`; a bad value is an error, a missing key keeps its default.
Result<ImportSettings> parse_import_settings(std::string_view text);
std::string write_import_settings(const ImportSettings& settings);

struct Image {
    std::string name;
    std::string uri; // a file next to the model (as written in the glTF), empty if embedded
    Bytes data;      // an embedded image (PNG or JPEG), else empty
};

struct Attachment {
    std::string name;
    Vec3 position; // engine units
};

struct Import {
    model::Mesh mesh;
    model::SkeletalAnimationSet animations;
    std::vector<Image> images;
    // Per mesh material: which of `images` is its base colour texture, or -1.
    std::vector<std::int32_t> material_image;
    std::vector<Attachment> attachments;
    std::vector<std::string> warnings;
};

// Reads a `.glb` or `.gltf`. `read_external` gives the bytes of a file named by a buffer's `uri`
// (a `.gltf` next to its `.bin`); data URIs need none. Images are not decoded here.
using ExternalReader = std::function<std::optional<Bytes>(const std::string&)>;
Result<Import> read_gltf(ByteView data, const ImportSettings& settings = {},
                         const ExternalReader& read_external = {});

// A binary glTF of a mesh (static or skinned: positions, normals, UVs, joints/weights, materials
// with their texture file names as image uris, vertex colours, and optional skeletal animations).
Result<Bytes> write_glb(const model::Mesh& mesh, const ImportSettings& settings = {},
                        const model::SkeletalAnimationSet* animations = nullptr);

} // namespace oe::codec::gltf
