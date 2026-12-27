#pragma once

#include "oe/codec/native/map.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/mesh.hpp"

namespace oe::codec::native {

struct BakedMeshImage {
    std::string name;
    std::string uri;
    Bytes data;

    bool operator==(const BakedMeshImage&) const = default;
};

struct BakedMesh {
    model::Mesh mesh;
    model::SkeletalAnimationSet animations;
    std::vector<BakedMeshImage> images;
    std::vector<std::int32_t> material_image;

    bool operator==(const BakedMesh&) const = default;
};

// Whether `bytes` start as a baked container of that kind. The legacy readers accept one under the
// legacy name: a baked mod keeps the names its maps and scripts use (docs/formats/baked.md).
bool is_baked_map(ByteView bytes) noexcept;
bool is_baked_prototype(ByteView bytes) noexcept;
bool is_baked_mesh(ByteView bytes) noexcept;

// Each map file has its own compressed range. A previous bake is only a cache, never authoritative.
Result<Bytes> bake_map(const FileSet& files, ByteView previous = {}, std::size_t* reused = nullptr,
                       NativeMap* decoded = nullptr);
Result<NativeMap> read_baked_map(ByteView bytes);
Result<Bytes> bake_prototype(const model::PrototypeDefinition& resolved, ByteView previous = {},
                             std::size_t* reused = nullptr);
Result<Table> read_baked_prototype(ByteView bytes);
std::string baked_prototype_path(std::string_view path);

Result<Bytes> bake_mesh(const BakedMesh& mesh, ByteView previous = {}, std::size_t* reused = nullptr);
Result<BakedMesh> read_baked_mesh(ByteView bytes);
std::string baked_mesh_path(std::string_view path);

} // namespace oe::codec::native
