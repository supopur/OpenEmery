#pragma once
// glTF 2.0 (`.gltf`, `.glb`) <-> model::Mesh (docs/editor-plan.md 3.5, D-118). The file is parsed by
// cgltf, wrapped here so that a bad file is an error and never a crash: limits on sizes, every
// index checked, nothing trusted. Not a legacy format.
//
// What is imported: the meshes of the scene's nodes (triangles, strips and fans) with positions,
// normals, the first UV set and vertex colours, placed by their node transforms; skins (joints,
// inverse bind matrices, per-vertex influences) and skeletal animations; materials (base colour
// texture, alpha mode, double sided); named empty nodes as attachment points (wheel centres, door
// hinges, light positions). Each material also becomes a model::SurfaceMaterial with its PBR maps and
// factors (docs/formats/native-material.md "glTF"). **Not yet:** morph targets (a warning says so),
// tangents, cameras and lights.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/mesh.hpp"
#include "oe/model/surface_material.hpp"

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
    // Per mesh material: its PBR maps and values. A MapRef's path is the image's `uri` (relative to the
    // model's folder), or "#<index into images>" for an embedded image.
    std::vector<model::SurfaceMaterial> surfaces;
    std::vector<Attachment> attachments;
    std::vector<std::string> warnings;
};

// Reads a `.glb` or `.gltf`. `read_external` gives the bytes of a file named by a buffer's `uri`
// (a `.gltf` next to its `.bin`); data URIs need none. Images are not decoded here.
using ExternalReader = std::function<std::optional<Bytes>(const std::string&)>;
Result<Import> read_gltf(ByteView data, const ImportSettings& settings = {},
                         const ExternalReader& read_external = {});

// Does an imported surface (Import::surfaces) say more than a base colour picture and defaults, so that
// it should be drawn as PBR? Otherwise a plain old model keeps its present path. glTF's factors default
// to metallic 1 and roughness 1, which is what a file that says nothing gives: both below 1 means that
// the exporter wrote them. Blender's untouched defaults (0 and 0.5) do not count.
bool has_pbr(const model::SurfaceMaterial& surface);

// A binary glTF of a mesh (static or skinned: positions, normals, UVs, joints/weights, materials
// with their texture file names as image uris, vertex colours, and optional skeletal animations).
Result<Bytes> write_glb(const model::Mesh& mesh, const ImportSettings& settings = {},
                        const model::SkeletalAnimationSet* animations = nullptr);

} // namespace oe::codec::gltf
