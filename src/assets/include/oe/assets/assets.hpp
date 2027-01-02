#pragma once
// Loading of game assets for drawing (oe-viewer, oe-editor), in two halves:
//
// - AssetLoader reads and parses files (models, textures, animations,
//   prototypes) into CPU data, on worker threads. Every file is loaded once and
//   shared; anything missing or broken is logged once and reported, never thrown.
// - GpuAssets (render thread) uploads that data to the renderer on first use,
//   and supplies placeholders: a checker texture for missing textures, a box for
//   models that cannot be drawn.
//
// It knows the legacy formats and the original game's lookup rules (where a
// model's textures are, which prototype property names the model).

#include "oe/model/collision.hpp"
#include "oe/model/compat.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/model/animation.hpp"
#include "oe/model/image.hpp"
#include "oe/model/light.hpp"
#include "oe/model/light_setup.hpp"
#include "oe/model/map.hpp"
#include "oe/model/mesh.hpp"
#include "oe/model/mesh_children.hpp"
#include "oe/model/property_tree.hpp"
#include "oe/model/surface_material.hpp"
#include "oe/model/texture.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/mesh.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/vfs/vfs.hpp"
#include "oe/model/fire_data.hpp"

#include <span>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace oe::assets {

// Local placement shared by the loader and the editor's unsaved preview.
Mat3 child_rotation(const model::PropertyNode& child);
Vec3 child_scale(const model::PropertyNode& child);
Mat4 child_transform(const model::PropertyNode& child);

std::vector<render::PartTrack> child_tracks(const model::PropertyNode& child);

// An answer found out once and shared by the loader's workers; copies carry it along.
struct KnownFlag {
    KnownFlag() = default;
    KnownFlag(const KnownFlag& other) : value(other.value.load(std::memory_order_relaxed)) {}
    KnownFlag& operator=(const KnownFlag& other) {
        value.store(other.value.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }
    std::atomic<int> value{-1}; // -1: not looked at yet
};

class AssetLoader;

// The pixels of a loaded texture: block-compressed or RGBA8, with their own mips. The large levels of
// one that comes from a file are dropped once the GPU has what it needs (AssetLoader::tidy) and read
// again by the loader's threads when the camera comes close.
class TexturePixels final : public render::TextureSource, public std::enable_shared_from_this<TexturePixels> {
  public:
    // The way back to the loader, which may be gone before its textures.
    struct Link {
        std::shared_mutex mutex;
        AssetLoader* loader = nullptr;
    };
    // `link` and `path`: where to read it again; without them it stays in memory.
    TexturePixels(std::shared_ptr<const model::Texture> all, std::shared_ptr<Link> link, std::string path);

    const model::Texture& shape() const override { return shape_; }
    std::shared_ptr<const model::Texture> small() const override { return small_; }
    void prepare() override;
    std::shared_ptr<const model::Texture> fetch(bool wait) override;
    // All levels, read again on this thread if they were dropped. Null only if that fails.
    std::shared_ptr<const model::Texture> all();
    // Does dropping the large levels free memory?
    bool droppable() const { return link_ != nullptr && small_->mip_levels != shape_.mip_levels && !mapped_; }
    void drop();
    std::size_t bytes() const { return static_cast<std::size_t>(render::texture_bytes_from(shape_, 0)); }
    // What stays in memory after drop().
    std::size_t kept_bytes() const {
        return droppable() ? static_cast<std::size_t>(render::texture_bytes_from(*small_, 0)) : mapped_ ? 0 : bytes();
    }

  private:
    void read(); // a worker's job

    model::Texture shape_;
    std::shared_ptr<const model::Texture> small_;
    std::shared_ptr<Link> link_;
    std::string path_;
    bool mapped_ = false; // in a mapped pack: `all_` costs nothing, but its pages may still be on the disk
    std::mutex mutex_;
    std::condition_variable done_;
    std::shared_ptr<const model::Texture> all_;
    std::weak_ptr<const model::Texture> last_; // still held by somebody
    bool reading_ = false, ready_ = false, once_ = false;
};

struct CpuTexture {
    std::string path;
    std::shared_ptr<TexturePixels> pixels;
    // All its levels, or null (see TexturePixels::all).
    std::shared_ptr<const model::Texture> texture() const { return pixels ? pixels->all() : nullptr; }
    // The largest level as a plain picture; not valid() if there is none.
    model::Image picture() const;
    std::optional<model::Image> image;     // decoded image; the GPU makes mips
    mutable KnownFlag cutouts;             // has it texels an alpha test discards
    mutable KnownFlag shine;               // is its alpha a shine mask
    std::shared_ptr<const CpuTexture> reflection_mask{}; // linear data from <stem>_refmask.*
    bool ok() const { return pixels != nullptr || image.has_value(); }
};

// A material of the editor (docs/formats/native-material.md) with its textures ready for the renderer.
struct CpuMaterial {
    std::string path;
    model::SurfaceMaterial source;
    std::shared_ptr<const CpuTexture> color, surface, response; // null: it has no such map
    bool emissive_layout = false; // surface and response of materials::convert's second layout
    bool ok = false;              // false: missing or broken; draw the checker
};

struct CpuModel {
    std::string path;
    model::Mesh mesh;
    render::RenderMesh render; // static vertices posed in the bind pose for skinned models
    // Per material: the texture, or null for none; a texture that is not ok() was
    // referenced but is missing or broken.
    std::vector<std::shared_ptr<const CpuTexture>> textures;
    // Per material: what it wears instead (a slot of `<model>.materials.toml`, or its own glTF material), or
    // null. Empty if no material does. Then `textures` has its base colour.
    std::vector<std::shared_ptr<const CpuMaterial>> surfaces;
    // Glass split off from a mixed surface still uses that surface's texture and editor slot.
    std::vector<std::uint32_t> glass_slots;
    std::vector<std::shared_ptr<const CpuModel>> nodes; // shared by every prototype using this model
    std::weak_ptr<const CpuModel> source;
    std::vector<std::uint32_t> node_slots; // compact material index -> original file slot
    std::uint32_t source_slot(std::uint32_t material) const {
        if (material < node_slots.size()) return node_slots[material];
        const auto first = render.materials.size() - glass_slots.size();
        return material >= first && material < render.materials.size() ? glass_slots[material - first] : material;
    }
    std::optional<model::Texture> cards; // the picture of the mesh's picture cards (render/object_cards.hpp)
    bool skinned = false;        // skinned on the GPU (render.skinned_vertices)
    std::vector<Mat4> bind_pose; // model-space bone transforms; empty if none was found
    std::vector<std::uint32_t> bone_order;
    std::shared_ptr<const model::SkeletalAnimationSet> own_animations; // embedded in glTF / .oemesh
    std::vector<const model::SkeletalAnimationSet*> animation_sets;    // most specific first
};

// A model placed relative to the prototype's origin.
struct PrototypePart {
    std::shared_ptr<const CpuModel> model;
    Mat4 transform;
    // Its models once fire has damaged it (paths); "" if the prototype names none.
    std::string half_burnt{}, full_burnt{};
    // A part of an entry of the prototype's own "Children" list (or of what that entry attaches)
    // that the prototype does not instantiate: the entry's ID and Instantiate. A placed map object
    // shows it only if it switches the child on (model::child_on_at_start). -1: not such a part.
    std::int64_t child = -1;
    bool child_instantiated = true;
    std::int32_t door = 0; // root door for picking, independent of child switches
    bool ceiling = false; // an open house's roof (its Ceiling list): not drawn while kRoofOff
    std::string attachment{}; // folded root child name, empty for the main mesh
    std::shared_ptr<const std::vector<render::PartTrack>> tracks{};
    std::uint8_t burn_states = 7; // normal, half burnt, fully burnt
    model::MeshChild mesh_child{}; // independent of the attachment that holds the model
    bool wheel = false; // attached through the prototype's Wheels list: spins (and steers) when drawn
    bool mounted = false; // includes unnamed attachments and those with no child ID
    bool own_mesh_child() const { return mesh_child.id != 0 && !mounted; }

    // Named attachments below the root child, innermost first. Their transforms
    // wrap the node's own pose, even for models without named mesh nodes.
    std::vector<model::MeshChild> mounts{};
    bool scriptable() const { return mesh_child.id || !mounts.empty(); }
    bool initially_visible() const {
        for (const auto& mount : mounts)
            if (!mount.enabled)
                return false;
        return mesh_child.enabled;
    }
};

// Expand the body of a prototype, preserving its authored placement and material slots.
void append_model_parts(std::vector<PrototypePart>& parts, PrototypePart body, model::MeshChildNames& names);

// Assign the same qualified names to mounted parts and their light links.
void scope_mesh_children(std::span<PrototypePart> parts, model::MeshChildNames& names,
                         const std::string& prefix, std::span<model::GlowSurface> links);
const model::GlowSurface* mesh_light(const PrototypePart& part, const model::LightSetup& setup);

// The swing of a door without authored motion (an entry of the "Doors" list with a plain
// hinge about its Door AxisX/AxisY/AxisZ): from closed (phase 0) to its OpenAngle. Its channel is empty.
std::optional<render::PartTrack> hinge_track(const model::PropertyNode& child, float max_degrees = 180);
// How far a vehicle's plain hinged door opens: `parts` are its models, placed in the vehicle's space.
// A side door (Z-hinge running along the vehicle) stops at what a car door does; rear doors and
// non-vertical hinges (trunks/hatches) keep their own angle up to 180 degrees.
float door_swing_limit(std::span<const PrototypePart> parts);
float door_hinge_limit(const model::PropertyNode& child, std::span<const PrototypePart> parts, bool movable);

// The lights of the prototype or of one attached to it, placed like a part.
struct PrototypeLights {
    std::vector<model::Light> lights;
    Mat4 transform;
    bool own = false; // the prototype's own lamps, not those of a part
    std::string attachment{};
    bool default_enabled = true;
};

// An effect of the Emitters folder that a particle prototype (`isparticle`) plays, on the prototype
// itself or on one attached to it. Drawn by render::FireEffects, not as a model.
struct PrototypeParticles {
    std::string effect; // folded file name without folder and ending
    Mat4 transform;
    // As in PrototypePart: of an entry of the Children list, or -1.
    std::int64_t child = -1;
    bool child_instantiated = true;
    std::uint8_t burn_states = 7;
    bool fire_signal = false;
    std::vector<model::MeshChild> mounts{}; // nested attachment switches, as for model parts

    bool active(bool initial, bool burning, std::span<const std::int32_t> on,
                std::span<const std::int32_t> off) const;
};

struct Prototype {
    enum class Status : std::uint8_t {
        Ok,      // parts loaded (some parts may have been skipped with a warning)
        NoModel, // nothing to draw by design (e.g. logic objects, particles)
        Broken,  // missing or unreadable file, or its model cannot be loaded
    };
    std::string path;
    Status status = Status::Ok;
    std::vector<PrototypePart> parts;
    std::vector<model::FireStages> fire_stages;
    std::vector<PrototypeLights> lights;
    std::vector<PrototypeParticles> particles;
    std::vector<model::CollisionShape> collision; // what the pointer hits; empty: the models
    // From <name>.oelights.toml beside the prototype (docs/modding/vehicle-lights.md), or null.
    std::shared_ptr<const model::LightSetup> light_setup;
    // Vehicles and persons move in the game: their shadows are drawn every frame,
    // not cached. Taken from the prototype's folder until prototypes are typed.
    bool movable = false;
    bool vehicle = false; // under Prototypes/Vehicles
    bool squad_member = false; // optional equipment starts hidden on map-placed crews
    bool house = false;   // under a folder of the compat list house_prototype_folders
    bool casts_shadow = true; // the prototype's CastShadow (default 1)
    bool native = false;      // read from a native file (<name>.oeproto.toml): it holds its light setup
    std::optional<Vec3> light_peak; // compact fixture tip retained when streaming drops the mesh
};

struct AssetStats {
    std::atomic<std::size_t> models{0}, models_failed{0};
    std::atomic<std::size_t> textures{0}, textures_missing{0}, textures_failed{0};
    std::atomic<std::size_t> prototypes{0}, prototypes_failed{0}, prototypes_without_model{0};
    std::atomic<std::size_t> skinned_unposed{0}, skin_influences_truncated{0};
    std::atomic<std::size_t> no_cast_shadow{0}; // prototypes with CastShadow = 0
};

// Whether a model is read from its baked .oemesh: only if no layer above the baked file has its own
// source, so that a mod's .glb beats a .oemesh of a mod or game below.
bool use_baked_mesh(const vfs::Vfs& files, std::string_view source, std::string_view baked);

// A material's data maps (docs/modding/materials.md), decoded. Both come from the same mod.
struct MaterialImages {
    std::optional<model::Image> surface, response;
};
inline constexpr std::uint32_t kMaxMapFileSide = 8192; // larger files are refused before decoding
inline constexpr std::uint32_t kMaxMapSide = 4096;     // larger maps are halved
inline constexpr std::uint64_t kMaterialBudget = std::uint64_t{512} << 20; // of a loader, with mips

class AssetLoader {
  public:
    // `threads` workers (at least one).
    AssetLoader(const vfs::Vfs& vfs, unsigned threads);
    ~AssetLoader();
    AssetLoader(const AssetLoader&) = delete;
    AssetLoader& operator=(const AssetLoader&) = delete;

    // Loads a prototype (.e4p) or a lone model (.v3o) on the calling thread.
    std::shared_ptr<const Prototype> prototype(const std::string& path);
    // Queues a prototype or model for the workers; it appears in take_finished().
    void request(const std::string& path);
    // Moves prototypes finished since the last call into `out`.
    void take_finished(std::vector<std::shared_ptr<const Prototype>>& out);
    // Once a frame: some time after everything was loaded, drops the large levels of the textures
    // (TexturePixels). Pictures drawn from now on read back what they need.
    void tidy();
    // Runs `job` on a worker, before the queued prototypes.
    void run(std::function<void()> job);
    // The texture file with all its levels, read on the calling thread; null if it cannot be.
    std::shared_ptr<const model::Texture> read_texture(const std::string& path, std::string* error = nullptr);
    // Requests not yet taken out by take_finished.
    std::size_t outstanding() const { return outstanding_.load(); }

    // `reflective`: AlphaReflection uses texture alpha for shine on materials without a separate mask.
    std::shared_ptr<const CpuModel> model(const std::string& path, bool reflective = false);
    std::shared_ptr<const CpuTexture> texture(const std::string& path);
    // An .oemat.toml, converted on the calling thread (from the cache or a baked mod if it is there). Never
    // null; a problem is warned about once. `world_size_m`: materials::target_side.
    std::shared_ptr<const CpuMaterial> material(const std::string& path, float world_size_m = 0);
    // A material that is not a file: what a glTF model brings, or one being edited. `key` names it.
    std::shared_ptr<const CpuMaterial> material(const std::string& key, const model::SurfaceMaterial& source,
                                                float world_size_m = 0);
    void invalidate_material(const std::string& path);
    // Where converted textures are kept between runs; empty (the default): nowhere, only in memory.
    void set_material_cache(std::filesystem::path folder);
    // The maps beside `path`, or null when there are none (or material_maps_uploaded was called).
    // Workers load those of a model's materials with the model.
    std::shared_ptr<const MaterialImages> material_images(const std::string& path);
    // The GPU has them: the pixels are dropped and the path is not decoded again.
    void material_images_uploaded(const std::string& path);
    const model::SkeletalAnimationSet* animations(const std::string& path);
    // Drops cached entries so a live reimport in oe-editor reloads from disk.
    void invalidate_model(const std::string& path);
    void invalidate_prototype(const std::string& path);
    // Lets go of exactly this object if the cache still holds it: asked for again, its file is read again.
    // For streamed maps; whoever else has it keeps it.
    void forget(const Prototype& prototype);
    void forget(const CpuModel& model);
    void forget(const CpuTexture& texture);
    // The map is loaded and from now on models come and go: the large levels of textures are dropped as
    // they pile up, oldest first, not only once loading ends (tidy() would wait for that forever).
    void set_streaming(bool on) { streaming_.store(on); }

    std::optional<Bytes> read(const std::string& path) const;
    // The floor of a legacy map, by the path of its `.eft`: the native floor folder beside it
    // (`Maps/map.floor/`, D-127) if there is one, else the `.eft`. Its tiles may bring their own mip
    // levels (`mip_levels > 1`), which the `.eft`'s do not. Empty, with a warning, if neither can be read;
    // a broken folder warns and the `.eft` is used. Reads on the calling thread.
    std::optional<model::TerrainTexture> floor_texture(const std::string& eft_path);
    const vfs::Vfs& vfs() const { return vfs_; }
    const model::CompatRules& compat() const { return compat_; }

    // Logs a problem once per message (thread-safe).
    void warn(const std::string& message);
    std::vector<std::string> warnings() const;
    const AssetStats& stats() const { return stats_; }

  private:
    template <typename T> struct Slot {
        std::once_flag once;
        std::shared_ptr<const T> value;
        std::atomic<const T*> ready{nullptr}; // `value`, readable while another thread may still load it
        template <typename Load> const std::shared_ptr<const T>& get(Load&& load) {
            std::call_once(once, [&] {
                value = load();
                ready.store(value.get(), std::memory_order_release);
            });
            return value;
        }
    };
    template <typename T> class Cache {
      public:
        std::shared_ptr<Slot<T>> slot(const std::string& key);
        void erase(const std::string& key);
        void erase(const std::string& key, const T* only); // if that is what it holds

      private:
        std::mutex mutex_;
        std::unordered_map<std::string, std::shared_ptr<Slot<T>>> slots_;
    };

    std::shared_ptr<const CpuModel> load_model(const std::string& path, bool reflective);
    std::shared_ptr<const CpuTexture> load_texture(const std::string& path);
    // `read`: where its pictures are. `file`: it is a file of its own, which may have been baked.
    std::shared_ptr<const CpuMaterial> make_material(const std::string& key, const model::SurfaceMaterial& source,
                                                     const std::function<Result<Bytes>(const std::string&)>& read,
                                                     float world_size_m, bool file);
    Result<model::SurfaceMaterial> read_material(const std::string& path);
    // Pixels that no file of their own holds (a picture inside a model) stay in memory.
    std::shared_ptr<TexturePixels> hold(std::shared_ptr<const model::Texture> texture, std::string path = {});
    std::shared_ptr<const Prototype> load_prototype(const std::string& path);
    std::shared_ptr<const CpuTexture> texture_for_model(const std::string& model_path,
                                                        const std::string& reference);
    void pose_bind(CpuModel& m);
    struct PendingMount {
        std::string name;
        Vec3 origin;
        bool enabled;
        std::size_t first, end;
        std::size_t first_particle, end_particle;
    };
    // `child`, `child_instantiated`: the top-level Children entry the parts come from
    // (PrototypePart::child), -1 for the prototype's own parts and other lists.
    bool collect_parts(const std::string& path, const Mat4& parent, int depth, Prototype& out,
                       std::vector<PendingMount>& mounts, std::int64_t child, bool child_instantiated,
                       const std::string& attachment, const std::string& scope,
                       std::vector<std::string>* visiting = nullptr,
                       model::LightSetup* merged_setup = nullptr, bool wheel = false,
                       const std::string& parent_prefix = {});
    void worker();
    void limit_large(); // while loading: only so many bytes of large levels wait for tidy()

    const vfs::Vfs& vfs_;
    model::CompatRules compat_;
    std::vector<std::string> house_folders_; // compat data, case-folded; set by the constructor
    Cache<CpuModel> models_;
    Cache<CpuTexture> textures_;
    std::shared_ptr<const MaterialImages> load_material_images(const std::string& path);
    Cache<MaterialImages> materials_;
    std::mutex materials_mutex_;
    std::unordered_map<std::string, bool> uploaded_materials_;
    std::atomic<std::uint64_t> material_bytes_{0};
    Cache<CpuMaterial> surface_materials_;
    std::filesystem::path material_cache_;
    Cache<Prototype> prototypes_;
    Cache<model::SkeletalAnimationSet> animations_;
    AssetStats stats_;

    mutable std::mutex warn_mutex_;
    std::vector<std::string> warnings_;
    std::unordered_map<std::string, bool> warned_;

    std::mutex queue_mutex_;
    std::condition_variable queue_cv_;
    std::deque<std::string> queue_;
    std::deque<std::function<void()>> jobs_;
    std::shared_ptr<TexturePixels::Link> link_ = std::make_shared<TexturePixels::Link>();
    std::mutex large_mutex_;
    std::vector<std::weak_ptr<TexturePixels>> large_; // loaded and not dropped yet
    std::size_t large_bytes_ = 0;
    std::size_t large_seen_ = 0;
    std::atomic<bool> streaming_{false};
    unsigned quiet_frames_ = 0;
    std::vector<std::shared_ptr<const Prototype>> finished_;
    std::atomic<std::size_t> outstanding_{0};
    bool stop_ = false;
    std::vector<std::thread> threads_;
};

// What the renderer holds for a model.
struct GpuModel {
    std::uint32_t mesh = 0;
    std::uint32_t bone_base = 0; // bind-pose palette of skinned models
    Aabb bounds;                 // of the mesh, in model space
    Mat4 local;                  // placement of the mesh in the model (placeholders are scaled boxes)
    bool placeholder = false;
};

class GpuAssets {
  public:
    GpuAssets(drivers::Renderer& renderer, AssetLoader& loader);

    // Uploads on first use, and it stays. Never fails: problems give a placeholder.
    const GpuModel& model(const CpuModel& m);
    std::uint32_t texture(const CpuTexture* t); // kNoTexture for null, the checker if missing

    // Counted use, for streamed maps: a model that was only acquired, and its textures, leave the GPU
    // with the last release. model() and texture() make theirs stay for good.
    struct Freed {
        std::vector<std::uint32_t> meshes;
        std::vector<const CpuModel*> models; // no longer known here: the caller may let go of them
        std::vector<const CpuTexture*> textures;
    };
    const GpuModel& acquire(const CpuModel& m);
    void release(const CpuModel& m, Freed& freed);
    // One that is there (acquired or not), without a use of its own.
    const GpuModel& held(const CpuModel& m);
    // Memory of the models here and of the small levels of their textures, on the CPU and the GPU.
    std::uint64_t bytes() const { return bytes_; }
    static std::uint64_t bytes_of(const CpuModel& m); // without textures

    render::MaterialMaps material_maps(const std::string& path);
    // What the renderer draws for a material; its textures stay. A broken one gives the checker. The size of a
    // repeat is the caller's (material.source.size_m), because only it knows how its UVs are made.
    render::Material material(const std::shared_ptr<const CpuMaterial>& material);
    // Frees the textures of materials that material() has since been given anew (invalidate_material). Call
    // when everything that wore the old ones has been made again.
    void drop_replaced_materials();
    // Only the values (sliders): a new look for meshes that already wear the material.
    static void apply_values(render::Material& to, const model::SurfaceMaterial& from);
    void bind_materials(render::RenderMesh& mesh, const CpuModel& model); // its textures stay

    std::uint32_t checker_texture() const { return checker_; }
    // A box in place of something that cannot be drawn, fitted to `bounds`.
    GpuModel placeholder(const Aabb& bounds) const;
    // A dark box of size 1 around the origin, to be scaled into a cable.
    GpuModel cable();
    std::size_t placeholders = 0;

  private:
    drivers::Renderer& renderer_;
    AssetLoader& loader_;
    struct ModelEntry {
        GpuModel gpu;
        std::vector<const CpuTexture*> textures; // one use of each
        std::uint32_t cards = render::kNoTexture;
        std::uint32_t uses = 0;
        bool stays = false;
        std::uint64_t bytes = 0;
    };
    struct TextureEntry {
        std::uint32_t handle = 0;
        std::uint32_t uses = 0;
        bool stays = false;
        std::uint64_t bytes = 0;
    };
    ModelEntry& entry(const CpuModel& m);
    TextureEntry& entry(const CpuTexture& t, bool srgb = true);
    std::uint32_t use(const CpuTexture* t, bool srgb, std::vector<const CpuTexture*>* counted);
    void bind(render::RenderMesh& mesh, const CpuModel& model, std::vector<const CpuTexture*>* counted);

    std::unordered_map<const CpuModel*, ModelEntry> models_;
    std::unordered_map<const CpuTexture*, TextureEntry> textures_;
    std::uint64_t bytes_ = 0;
    std::unordered_map<std::string, render::MaterialMaps> maps_;
    std::unordered_map<std::string, std::shared_ptr<const CpuMaterial>> laid_; // given to material(), by path
    std::vector<std::shared_ptr<const CpuMaterial>> replaced_;
    std::uint32_t checker_ = render::kNoTexture;
    std::uint32_t box_ = 0, cable_ = 0;
};

// Directory part of a virtual path, without the trailing separator ("" for none).
std::string parent_path(const std::string& path);
// Lookup key: device prefix dropped, separators normalized, lower case.
std::string asset_key(const std::string& path);

} // namespace oe::assets
