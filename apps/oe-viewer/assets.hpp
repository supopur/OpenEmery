#pragma once
// Loading of original game assets for the viewer: models with their textures and
// animations, prototypes and their parts.
//
// This is the only part of the viewer that knows the legacy formats and the
// original game's lookup rules (where a model's textures are, which prototype
// property names the model). It will move into an `assets` layer later.

#include "oe/drivers/renderer.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/mesh.hpp"
#include "oe/render/mesh.hpp"
#include "oe/vfs/vfs.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::viewer {

struct Model {
    std::string path;
    model::Mesh mesh;
    render::RenderMesh render; // posed (bind pose) for skinned meshes
    std::uint32_t gpu_mesh = 0;
    bool skinned = false;
    bool posed = false; // skinned and a bind pose was found
};

// A model placed relative to the prototype's origin.
struct PrototypePart {
    const Model* model = nullptr;
    Mat4 transform;
};

struct AssetStats {
    std::size_t models = 0, models_failed = 0;
    std::size_t textures = 0, textures_missing = 0, textures_failed = 0;
    std::size_t prototypes = 0, prototypes_failed = 0, prototypes_without_model = 0;
    std::size_t skinned_unposed = 0;
};

class Assets {
  public:
    Assets(const vfs::Vfs& vfs, drivers::Renderer& renderer) : vfs_(vfs), renderer_(renderer) {}

    // Loads and uploads a .v3o model (cached). Skinned models are posed in their
    // bind pose unless `dynamic`, in which case the caller animates them.
    const Model* model(const std::string& path, bool dynamic = false);

    // The models of a prototype (.e4p): its own model and those of child
    // prototypes, with their placement. Cached; empty if nothing can be drawn.
    const std::vector<PrototypePart>& prototype(const std::string& path);

    // Animation file (.vmo), cached; nullptr if missing or unreadable.
    const model::SkeletalAnimationSet* animations(const std::string& path);

    // Animation sets that can pose a skinned model, most specific first: the .vmo
    // next to the model, then the shared person animations for 20-bone people.
    std::vector<const model::SkeletalAnimationSet*> animations_for(const Model& m);

    // Texture referenced from a model, resolved by the original game's rules; the
    // handle of a plain white texture if it cannot be found.
    std::uint32_t texture_for_model(const std::string& model_path, const std::string& reference);
    // Texture by full virtual path; nullopt if missing.
    std::optional<std::uint32_t> texture(const std::string& path);

    // Reads a file; nullopt if missing.
    std::optional<Bytes> read(const std::string& path) const;

    const AssetStats& stats() const { return stats_; }
    std::vector<std::string> warnings;

  private:
    void pose_bind(Model& m);
    void collect_parts(const std::string& path, const Mat4& parent, int depth,
                       std::vector<PrototypePart>& out);

    const vfs::Vfs& vfs_;
    drivers::Renderer& renderer_;
    std::map<std::string, std::unique_ptr<Model>> models_;
    std::map<std::string, std::vector<PrototypePart>> prototypes_;
    std::map<std::string, std::optional<model::SkeletalAnimationSet>> animations_;
    std::map<std::string, std::optional<std::uint32_t>> textures_;
    AssetStats stats_;
};

// Directory part of a virtual path, without the trailing separator ("" for none).
std::string parent_path(const std::string& path);
// Lookup key: device prefix dropped, separators normalized, lower case.
std::string asset_key(const std::string& path);

} // namespace oe::viewer
