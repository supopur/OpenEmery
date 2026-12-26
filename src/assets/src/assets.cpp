#include "oe/assets/assets.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/vmo.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <exception>
#include <sstream>

namespace oe::assets {
namespace {

using render::operator*;
using render::operator+;

std::string file_name(const std::string& path) {
    const auto slash = path.find_last_of("/\\:");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string without_extension(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? path
                                                                                   : path.substr(0, dot);
}

std::string join(const std::string& dir, const std::string& rel) {
    return dir.empty() ? rel : dir + "/" + rel;
}

// Rotation stored as nine space-separated numbers, row by row.
std::optional<Mat3> parse_rotation(const std::string& s) {
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    Mat3 m;
    for (int i = 0; i < 9; ++i) {
        if (!(in >> m.m[static_cast<std::size_t>(i / 3)][static_cast<std::size_t>(i % 3)])) {
            return std::nullopt;
        }
    }
    return m;
}

// Runs `fn`; an exception (bad data that slipped past a codec, out of memory)
// becomes a warning instead of ending the program.
template <typename Fn> bool guarded(AssetLoader& loader, const std::string& what, Fn&& fn) {
    try {
        fn();
        return true;
    } catch (const std::exception& e) {
        loader.warn(what + ": " + e.what());
    } catch (...) {
        loader.warn(what + ": unknown error");
    }
    return false;
}

} // namespace

Mat3 child_rotation(const model::PropertyNode& child) {
    return parse_rotation(child.get_string("Rotation").value_or("")).value_or(Mat3{});
}

Vec3 child_scale(const model::PropertyNode& child) {
    return {child.get_float("ScaleX").value_or(1), child.get_float("ScaleY").value_or(1),
            child.get_float("ScaleZ").value_or(1)};
}

Mat4 child_transform(const model::PropertyNode& child) {
    const Vec3 pos{child.get_float("PosX").value_or(0), child.get_float("PosY").value_or(0),
                   child.get_float("PosZ").value_or(0)};
    return render::scaled_affine(child_rotation(child), pos, child_scale(child));
}

std::vector<render::PartTrack> child_tracks(const model::PropertyNode& child) {
    std::vector<render::PartTrack> tracks;
    for (const auto& motion : child.children) {
        if (motion.name != "Motion")
            continue;
        render::PartTrack track;
        track.channel = vfs::fold_case(motion.get_string("Channel").value_or(""));
        track.to_local = render::inverse_rigid(render::affine(child_rotation(motion), {}));
        if (track.channel.empty())
            continue;
        for (const auto& key : motion.children) {
            if (key.name != "Key")
                continue;
            const Vec3 at{key.get_float("PosX").value_or(0), key.get_float("PosY").value_or(0),
                          key.get_float("PosZ").value_or(0)};
            track.keys.push_back({render::affine(child_rotation(key), at), child_scale(key)});
        }
        if (!track.keys.empty())
            tracks.push_back(std::move(track));
    }
    return tracks;
}

std::optional<render::PartTrack> hinge_track(const model::PropertyNode& child, float max_degrees) {
    const auto* d = child.child("Door");
    if (!d || d->get_int("Type").value_or(0) != 0 || d->get_float("AxisZ").value_or(0) != 1) {
        return std::nullopt;
    }
    const float angle = std::clamp(d->get_float("OpenAngle").value_or(0), -max_degrees, max_degrees) *
                        (std::numbers::pi_v<float> / 180);
    if (!std::isfinite(angle) || angle == 0) {
        return std::nullopt;
    }
    const Vec3 hinge{child.get_float("PosX").value_or(0), child.get_float("PosY").value_or(0),
                     child.get_float("PosZ").value_or(0)};
    Mat3 turn;
    turn.m[0][0] = turn.m[1][1] = std::cos(angle);
    turn.m[1][0] = std::sin(angle);
    turn.m[0][1] = -turn.m[1][0];
    const Mat4 pivot = render::affine({}, hinge);
    return render::PartTrack{{}, {{pivot}, {render::affine(turn, hinge)}}, render::inverse_rigid(pivot)};
}

float door_swing_limit(std::span<const PrototypePart> parts) {
    constexpr float kCarDoor = 68; // degrees
    Vec3 low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (const PrototypePart& part : parts) {
        if (!part.model) continue;
        for (const auto& vertex : part.model->render.vertices) {
            const Vec3 p = render::transform_point(part.transform, vertex.position);
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
    }
    return high.x - low.x >= high.y - low.y ? kCarDoor : 180.0f;
}

std::string parent_path(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        return path.substr(0, slash);
    }
    const auto colon = path.find(':');
    return colon == std::string::npos ? std::string() : path.substr(0, colon + 1);
}

namespace {
// Half the size on each side (at least 1), a 2 x 2 box.
model::Image halved(const model::Image& in) {
    model::Image out;
    out.width = std::max(in.width / 2, 1u);
    out.height = std::max(in.height / 2, 1u);
    out.rgba.resize(std::size_t{out.width} * out.height * 4);
    for (std::uint32_t y = 0; y < out.height; ++y) {
        for (std::uint32_t x = 0; x < out.width; ++x) {
            const std::uint32_t x1 = std::min(x * 2 + 1, in.width - 1), y1 = std::min(y * 2 + 1, in.height - 1);
            for (std::size_t c = 0; c < 4; ++c) {
                const auto at = [&](std::uint32_t px, std::uint32_t py) {
                    return unsigned{in.rgba[(std::size_t{py} * in.width + px) * 4 + c]};
                };
                out.rgba[(std::size_t{y} * out.width + x) * 4 + c] = static_cast<std::uint8_t>(
                    (at(x * 2, y * 2) + at(x1, y * 2) + at(x * 2, y1) + at(x1, y1) + 2) / 4);
            }
        }
    }
    return out;
}
} // namespace

std::string asset_key(const std::string& path) {
    const vfs::ParsedPath p = vfs::parse(path);
    return (p.device == "base" ? "base:" : "") + vfs::fold_case(p.path);
}

// --- AssetLoader ----------------------------------------------------------------

template <typename T>
std::shared_ptr<AssetLoader::Slot<T>> AssetLoader::Cache<T>::slot(const std::string& key) {
    std::lock_guard lock(mutex_);
    auto& s = slots_[key];
    if (!s) {
        s = std::make_shared<Slot<T>>();
    }
    return s;
}

template <typename T> void AssetLoader::Cache<T>::erase(const std::string& key) {
    std::lock_guard lock(mutex_);
    slots_.erase(key);
}

void AssetLoader::invalidate_model(const std::string& path) {
    const std::string key = asset_key(path);
    models_.erase(key);
    models_.erase(key + "|reflective");
    prototypes_.erase(key);
}

void AssetLoader::invalidate_prototype(const std::string& path) {
    prototypes_.erase(asset_key(path));
}

AssetLoader::AssetLoader(const vfs::Vfs& vfs, unsigned threads) : vfs_(vfs) {
    // The compat rules, every mod's file over the engine's (the server reads and reports them too).
    auto& rules = compat_;
    rules = codec::native::built_in_compat();
    for (const vfs::LayerFile& layer : vfs.read_layers(std::string(codec::native::kCompatFile))) {
        if (!layer.data) continue;
        (void)codec::native::apply_compat(
            {reinterpret_cast<const char*>(layer.data->data()), layer.data->size()}, rules);
    }
    for (const std::string& folder : rules.lists["house_prototype_folders"]) {
        house_folders_.push_back("prototypes/" + vfs::fold_case(folder) + "/");
    }
    for (unsigned i = 0; i < std::max(1u, threads); ++i) {
        threads_.emplace_back([this] { worker(); });
    }
}

AssetLoader::~AssetLoader() {
    {
        std::lock_guard lock(queue_mutex_);
        stop_ = true;
    }
    queue_cv_.notify_all();
    for (auto& t : threads_) {
        t.join();
    }
}

void AssetLoader::worker() {
    for (;;) {
        std::string path;
        {
            std::unique_lock lock(queue_mutex_);
            queue_cv_.wait(lock, [&] { return stop_ || !queue_.empty(); });
            if (stop_) {
                return;
            }
            path = std::move(queue_.front());
            queue_.pop_front();
        }
        auto p = prototype(path);
        std::lock_guard lock(queue_mutex_);
        finished_.push_back(std::move(p));
    }
}

void AssetLoader::request(const std::string& path) {
    ++outstanding_;
    {
        std::lock_guard lock(queue_mutex_);
        queue_.push_back(path);
    }
    queue_cv_.notify_one();
}

void AssetLoader::take_finished(std::vector<std::shared_ptr<const Prototype>>& out) {
    std::lock_guard lock(queue_mutex_);
    outstanding_ -= finished_.size();
    for (auto& p : finished_) {
        out.push_back(std::move(p));
    }
    finished_.clear();
}

void AssetLoader::warn(const std::string& message) {
    std::lock_guard lock(warn_mutex_);
    if (warned_.emplace(message, true).second) {
        warnings_.push_back(message);
    }
}

std::vector<std::string> AssetLoader::warnings() const {
    std::lock_guard lock(warn_mutex_);
    return warnings_;
}

std::optional<Bytes> AssetLoader::read(const std::string& path) const {
    auto data = vfs_.read(path);
    if (!data) {
        return std::nullopt;
    }
    return std::move(*data);
}

std::optional<model::TerrainTexture> AssetLoader::floor_texture(const std::string& eft_path) {
    if (eft_path.empty()) {
        return std::nullopt;
    }
    auto native = codec::native::read_floor_beside(eft_path, [&](const std::string& path) { return read(path); });
    if (!native) {
        warn(native.error().message + " (the .eft is used)");
    } else if (*native) {
        return std::move(**native);
    }
    const auto data = read(eft_path);
    if (!data) {
        warn("floor texture not found: " + eft_path);
        return std::nullopt;
    }
    auto eft = codec::legacy::read_eft(*data);
    if (!eft) {
        warn(eft_path + ": " + eft.error().message);
        return std::nullopt;
    }
    return std::move(*eft);
}

std::shared_ptr<const MaterialImages> AssetLoader::material_images(const std::string& path) {
    const std::string key = asset_key(path);
    {
        const std::lock_guard lock(materials_mutex_);
        if (uploaded_materials_.contains(key)) {
            return nullptr;
        }
    }
    auto slot = materials_.slot(key);
    std::call_once(slot->once, [&] { slot->value = load_material_images(path); });
    return slot->value;
}

void AssetLoader::material_images_uploaded(const std::string& path) {
    const std::string key = asset_key(path);
    {
        const std::lock_guard lock(materials_mutex_);
        uploaded_materials_.emplace(key, true);
    }
    materials_.erase(key);
}

std::shared_ptr<const MaterialImages> AssetLoader::load_material_images(const std::string& path) {
    std::shared_ptr<MaterialImages> out;
    guarded(*this, path, [&] {
        const vfs::ParsedPath parsed = vfs::parse(path);
        const std::string base = vfs::fold_case(parsed.path);
        const std::string surface = base + ".surface.png", response = base + ".response.png";
        // The highest mount that has either: a pair is never put together from two mods.
        const std::string keys[] = {vfs::fold_case(vfs::normalize(surface)),
                                    vfs::fold_case(vfs::normalize(response))};
        const vfs::Mount* mount = vfs_.find_mount(keys, parsed.device == "base");
        if (!mount) {
            return;
        }
        const auto load = [&](const std::string& file) -> std::optional<model::Image> {
            const std::string key = vfs::fold_case(vfs::normalize(file));
            if (!mount->find(key)) {
                return std::nullopt;
            }
            const auto fail = [&](const std::string& why) -> std::optional<model::Image> {
                warn(mount->folder_name() + ": material map " + file + ": " + why);
                return std::nullopt;
            };
            constexpr std::size_t kMaxFile = std::size_t{256} << 20;
            const auto* folder = dynamic_cast<const vfs::DirectoryMount*>(mount);
            const auto data = folder ? folder->read_limited(key, kMaxFile) : mount->read_raw(key);
            if (!data) {
                return fail(data.error().message);
            }
            const auto size = codec::image::image_size(*data);
            if (!size) {
                return fail(size.error().message);
            }
            if (size->width > kMaxMapFileSide || size->height > kMaxMapFileSide) {
                return fail("larger than 8192 on a side");
            }
            std::uint32_t w = size->width, h = size->height;
            while (std::max(w, h) > kMaxMapSide) {
                w = std::max(w / 2, 1u);
                h = std::max(h / 2, 1u);
            }
            const std::uint64_t bytes = std::uint64_t{w} * h * 4 * 4 / 3;
            if (material_bytes_.fetch_add(bytes) + bytes > kMaterialBudget) {
                material_bytes_.fetch_sub(bytes);
                return fail("not loaded, material maps already use their 512 MB");
            }
            auto image = codec::image::read_image(*data);
            if (!image) {
                material_bytes_.fetch_sub(bytes);
                return fail(image.error().message);
            }
            while (std::max(image->width, image->height) > kMaxMapSide) {
                *image = halved(*image);
            }
            return std::move(*image);
        };
        auto maps = std::make_shared<MaterialImages>();
        maps->surface = load(surface);
        maps->response = load(response);
        if (maps->surface || maps->response) {
            out = std::move(maps);
        }
    });
    return out;
}

std::shared_ptr<const CpuTexture> AssetLoader::texture(const std::string& path) {
    auto slot = textures_.slot(asset_key(path));
    std::call_once(slot->once, [&] { slot->value = load_texture(path); });
    return slot->value;
}

std::shared_ptr<const CpuTexture> AssetLoader::load_texture(const std::string& path) {
    auto t = std::make_shared<CpuTexture>();
    t->path = path;
    guarded(*this, path, [&] {
        auto data = read(path);
        if (!data) {
            ++stats_.textures_missing;
            warn("texture not found: " + path);
            return;
        }
        if (codec::image::is_dds(*data)) {
            if (auto r = codec::image::read_dds(*data)) {
                t->texture = std::make_shared<model::Texture>(std::move(*r));
            } else {
                warn(path + ": " + r.error().message);
            }
        } else if (auto img = codec::image::read_image(*data)) {
            t->texture = std::make_shared<model::Texture>(render::with_mips(*img)); // here, on the worker: the GPU streams its levels
        } else {
            warn(path + ": " + img.error().message);
        }
    });
    if (t->ok()) {
        ++stats_.textures;
    } else if (vfs_.exists(path)) {
        ++stats_.textures_failed;
    }
    return t;
}

std::shared_ptr<const CpuTexture> AssetLoader::texture_for_model(const std::string& model_path,
                                                                 const std::string& reference) {
    if (reference.empty() || reference == "0") {
        return nullptr;
    }
    // Candidate paths: as a virtual path ("mod:..."), relative to the model's
    // folder, the bare file name in the model's folder (for absolute paths of the
    // author's machine), and the bare file name in the shared "basedata" folder
    // (base-game models use textures from there). Each with the given extension,
    // then the other image extensions: the original falls back to .dds when e.g. a
    // .tif is missing.
    const std::string dir = parent_path(model_path);
    std::string ref = reference;
    std::replace(ref.begin(), ref.end(), '\\', '/');
    std::vector<std::string> bases;
    if (ref.find(':') != std::string::npos && ref.find(':') > 1) {
        bases.push_back(ref);
    } else if (ref.size() < 2 || ref[1] != ':') {
        bases.push_back(join(dir, ref));
    }
    bases.push_back(join(dir, file_name(ref)));
    bases.push_back("basedata/" + file_name(ref));
    for (const auto& base : bases) {
        if (vfs_.exists(base)) {
            if (auto t = texture(base); t->ok()) {
                return t;
            }
        }
    }
    for (const auto& base : bases) {
        const std::string stem = without_extension(base);
        for (const char* ext : {".dds", ".png", ".tga", ".jpg", ".bmp"}) {
            if (vfs_.exists(stem + ext)) {
                if (auto t = texture(stem + ext); t->ok()) {
                    return t;
                }
            }
        }
    }
    // Missing: a shared entry per reference, so it is counted and logged once.
    auto slot = textures_.slot("missing:" + asset_key(join(dir, ref)));
    std::call_once(slot->once, [&] {
        ++stats_.textures_missing;
        warn("texture not found: " + reference + " (model " + model_path + ")");
        auto t = std::make_shared<CpuTexture>();
        t->path = reference;
        slot->value = std::move(t);
    });
    return slot->value;
}

const model::SkeletalAnimationSet* AssetLoader::animations(const std::string& path) {
    auto slot = animations_.slot(asset_key(path));
    std::call_once(slot->once, [&] {
        guarded(*this, path, [&] {
            if (auto data = read(path)) {
                if (auto r = codec::legacy::read_vmo(*data)) {
                    slot->value = std::make_shared<model::SkeletalAnimationSet>(std::move(*r));
                } else {
                    warn(path + ": " + r.error().message);
                }
            }
        });
    });
    return slot->value.get();
}

void AssetLoader::pose_bind(CpuModel& m) {
    // Embedded animations (glTF / .oemesh) come first, then a .vmo beside the model, then the
    // shared person animations for 20-bone people (docs/formats/vmo.md).
    if (m.own_animations && !m.own_animations->clips.empty()) {
        m.animation_sets.push_back(m.own_animations.get());
    }
    for (const char* ext : {".vmo", ".VMO"}) {
        const std::string own = without_extension(m.path) + ext;
        if (vfs_.exists(own)) {
            if (auto* a = animations(own)) {
                m.animation_sets.push_back(a);
                break;
            }
        }
    }
    if (m.mesh.bones.size() == 20) {
        if (auto* a = animations("mod:Models/Persons/adult_anim.vmo")) {
            m.animation_sets.push_back(a);
        }
    }
    m.bone_order = render::bone_order(m.mesh.bones);
    for (const auto* set : m.animation_sets) {
        if (set->clips.empty()) {
            continue;
        }
        const auto& clip = set->clips.front(); // the bind pose comes first
        const auto tracks = render::match_tracks(m.mesh.bones, clip);
        if (std::count(tracks.begin(), tracks.end(), -1) != 0) {
            continue;
        }
        std::vector<Mat4> local(m.mesh.bones.size());
        render::sample_clip(clip, tracks, 0, local);
        m.bind_pose.resize(m.mesh.bones.size());
        std::vector<std::uint8_t> scratch;
        render::pose_bones(m.mesh.bones, m.bone_order, local, m.bind_pose, scratch);
        render::skin(m.mesh, m.bind_pose, m.render.vertices);
        m.render.bounds = render::compute_bounds(m.render.vertices);
        return;
    }
    // A glTF skinned model without animation clips carries its rest local transforms on the bones.
    if (m.mesh.metadata.get_string("source").value_or("") == "glTF" && !m.mesh.bones.empty()) {
        std::vector<Mat4> local(m.mesh.bones.size());
        for (std::size_t i = 0; i < m.mesh.bones.size(); ++i) {
            local[i] = m.mesh.bones[i].transform;
        }
        m.bind_pose.resize(m.mesh.bones.size());
        std::vector<std::uint8_t> scratch;
        render::pose_bones(m.mesh.bones, m.bone_order, local, m.bind_pose, scratch);
        render::skin(m.mesh, m.bind_pose, m.render.vertices);
        m.render.bounds = render::compute_bounds(m.render.vertices);
        return;
    }
    ++stats_.skinned_unposed;
    warn("no bind pose for skinned model " + m.path);
}

// AlphaReflection reads a texture's alpha as the shine mask. One that is opaque everywhere (a
// JPEG, a picture without alpha) has none: it would light up whole, so it does not reflect.
bool carries_shine_mask(const CpuTexture& t) {
    const auto see_through = [](const std::uint8_t* rgba, std::size_t pixels) {
        for (std::size_t i = 0; i < pixels; ++i) {
            if (rgba[i * 4 + 3] != 255) {
                return true;
            }
        }
        return false;
    };
    if (t.image) {
        return t.image->valid() && see_through(t.image->rgba.data(), t.image->rgba.size() / 4);
    }
    if (!t.texture) {
        return false;
    }
    const model::Texture& x = *t.texture;
    const std::size_t level = std::min(x.data.size(), model::texture_level_size(x.format, x.width, x.height));
    switch (x.format) {
    case model::PixelFormat::Rgba8:
        return see_through(x.data.data(), level / 4);
    case model::PixelFormat::Bc2: // 8 bytes of 4-bit alpha, then the colours
        for (std::size_t at = 0; at + 16 <= level; at += 16) {
            for (std::size_t i = 0; i < 8; ++i) {
                if (x.data[at + i] != 0xff) {
                    return true;
                }
            }
        }
        return false;
    case model::PixelFormat::Bc3: // two alpha ends and 3-bit indices, then the colours
        for (std::size_t at = 0; at + 16 <= level; at += 16) {
            if (x.data[at] != 255 || x.data[at + 1] != 255) {
                return true;
            }
            std::uint64_t indices = 0;
            for (std::size_t i = 0; i < 6; ++i) {
                indices |= std::uint64_t{x.data[at + 2 + i]} << (8 * i);
            }
            for (std::size_t i = 0; i < 16; ++i) {
                if (((indices >> (3 * i)) & 7) == 6) { // with equal ends, 6 is transparent
                    return true;
                }
            }
        }
        return false;
    default:
        return false; // DXT1 has no alpha channel
    }
}

// The loader's workers ask for the same few textures again and again: the answer is kept in them.
bool cut_out(const CpuTexture& t) {
    int known = t.cutouts.value.load(std::memory_order_relaxed);
    if (known < 0) {
        if (t.image) {
            known = 0;
            for (std::size_t at = 3; at < t.image->rgba.size() && !known; at += 4) {
                known = t.image->rgba[at] < 128;
            }
        } else {
            known = !t.texture || render::has_cutouts(*t.texture);
        }
        t.cutouts.value.store(known, std::memory_order_relaxed);
    }
    return known != 0;
}

bool use_baked_mesh(const vfs::Vfs& files, std::string_view source, std::string_view baked) {
    // The layer a path comes from, counted from 1; 0: it is not there.
    const auto layer = [&](std::string_view path) -> std::size_t {
        if (!files.exists(path)) {
            return 0;
        }
        const std::string key = vfs::fold_case(vfs::parse(path).path);
        for (std::size_t i = files.mount_count(); i > 0; --i) {
            if (files.mount(i - 1).find(key)) {
                return i;
            }
        }
        return 0;
    };
    const std::size_t from_baked = layer(baked);
    return from_baked != 0 && from_baked >= layer(source);
}

std::shared_ptr<const CpuModel> AssetLoader::model(const std::string& path, bool reflective) {
    auto slot = models_.slot(asset_key(path) + (reflective ? "|reflective" : ""));
    std::call_once(slot->once, [&] { slot->value = load_model(path, reflective); });
    return slot->value;
}

std::shared_ptr<const CpuModel> AssetLoader::load_model(const std::string& path, bool reflective) {
    std::shared_ptr<CpuModel> m;
    guarded(*this, path, [&] {
        const std::string folded_path = vfs::fold_case(path);
        const bool is_gltf = folded_path.ends_with(".glb") || folded_path.ends_with(".gltf");
        const bool is_baked = folded_path.ends_with(".oemesh");
        const std::string baked_path = is_gltf ? codec::native::baked_mesh_path(path) : (is_baked ? path : "");
        std::vector<std::string> codec_warnings;
        model::Mesh loaded;
        std::shared_ptr<const model::SkeletalAnimationSet> own_anims;
        // A glTF / .oemesh model's own images (a .glb carries them), per material.
        std::vector<std::shared_ptr<const CpuTexture>> embedded;
        bool loaded_from_baked = false;
        const bool try_baked = is_baked ? vfs_.exists(baked_path)
                                        : !baked_path.empty() && use_baked_mesh(vfs_, path, baked_path);
        if (try_baked) {
            if (auto bdata = read(baked_path)) {
                if (auto bm = codec::native::read_baked_mesh(*bdata)) {
                    embedded.resize(bm->mesh.materials.size());
                    for (std::size_t i = 0; i < embedded.size() && i < bm->material_image.size(); ++i) {
                        const std::int32_t k = bm->material_image[i];
                        if (k < 0 || static_cast<std::size_t>(k) >= bm->images.size() ||
                            bm->images[static_cast<std::size_t>(k)].data.empty()) {
                            continue;
                        }
                        auto t = std::make_shared<CpuTexture>();
                        t->path = baked_path + "#" + bm->images[static_cast<std::size_t>(k)].name;
                        if (auto img = codec::image::read_image(bm->images[static_cast<std::size_t>(k)].data)) {
                            t->texture = std::make_shared<model::Texture>(render::with_mips(*img));
                            ++stats_.textures;
                        } else {
                            warn(t->path + ": " + img.error().message);
                            ++stats_.textures_failed;
                        }
                        embedded[i] = std::move(t);
                    }
                    if (!bm->animations.clips.empty()) {
                        own_anims = std::make_shared<model::SkeletalAnimationSet>(std::move(bm->animations));
                    }
                    loaded = std::move(bm->mesh);
                    loaded_from_baked = true;
                } else {
                    warn(baked_path + ": " + bm.error().message);
                    if (is_baked) {
                        return;
                    }
                }
            }
        }
        if (!loaded_from_baked) {
            auto data = read(path);
            if (!data) {
                warn("model not found: " + path);
                return;
            }
            if (is_gltf) {
                codec::gltf::ImportSettings settings;
                const std::string settings_path = without_extension(path) + ".import.toml";
                if (vfs_.exists(settings_path)) {
                    if (const auto text = read(settings_path)) {
                        if (auto parsed = codec::gltf::parse_import_settings(
                                std::string_view(reinterpret_cast<const char*>(text->data()), text->size()))) {
                            settings = *parsed;
                        } else {
                            warn(settings_path + ": " + parsed.error().message);
                        }
                    }
                }
                const std::string dir = parent_path(path);
                auto imported = codec::gltf::read_gltf(*data, settings, [&](const std::string& name) {
                    return read(join(dir, name));
                });
                if (!imported) {
                    warn(path + ": " + imported.error().message);
                    return;
                }
                for (const std::string& w : imported->warnings) {
                    warn(path + ": " + w);
                }
                embedded.resize(imported->mesh.materials.size());
                for (std::size_t i = 0; i < embedded.size() && i < imported->material_image.size(); ++i) {
                    const std::int32_t k = imported->material_image[i];
                    if (k < 0 || static_cast<std::size_t>(k) >= imported->images.size() ||
                        imported->images[static_cast<std::size_t>(k)].data.empty()) {
                        continue;
                    }
                    auto t = std::make_shared<CpuTexture>();
                    t->path = path + "#" + imported->images[static_cast<std::size_t>(k)].name;
                    if (auto img = codec::image::read_image(imported->images[static_cast<std::size_t>(k)].data)) {
                        t->texture = std::make_shared<model::Texture>(render::with_mips(*img));
                        ++stats_.textures;
                    } else {
                        warn(t->path + ": " + img.error().message);
                        ++stats_.textures_failed;
                    }
                    embedded[i] = std::move(t);
                }
                if (!imported->animations.clips.empty()) {
                    own_anims = std::make_shared<model::SkeletalAnimationSet>(std::move(imported->animations));
                }
                loaded = std::move(imported->mesh);
            } else {
                auto mesh = codec::legacy::read_v3o(*data, &codec_warnings);
                if (!mesh) {
                    warn(path + ": " + mesh.error().message);
                    return;
                }
                loaded = std::move(*mesh);
            }
        }
        auto out = std::make_shared<CpuModel>();
        out->path = path;
        out->mesh = std::move(loaded);
        out->own_animations = std::move(own_anims);
        out->render = render::build_render_mesh(out->mesh);
        out->textures.resize(out->render.materials.size());
        // Vertex colours take part in the alpha test.
        const bool faded = std::any_of(out->render.vertices.begin(), out->render.vertices.end(),
                                       [](const render::Vertex& v) { return (v.color >> 24) != 255; });
        for (std::size_t i = 0; i < out->mesh.materials.size() && i < out->render.materials.size(); ++i) {
            const auto& src = out->mesh.materials[i];
            out->textures[i] = i < embedded.size() && embedded[i] ? embedded[i] : texture_for_model(path, src.texture);
            // SRF field 7 = 2 marks alpha-tested surfaces (docs/formats/v3o.md); a glTF material says MASK.
            const bool tested = src.extra.get_int("srf7").value_or(0) == 2 ||
                                src.extra.get_string("alpha_mode").value_or("") == "MASK";
            const auto& texture = out->textures[i];
            // Most of the data's alpha-tested surfaces have solid textures. Testing them would cost the
            // depth pre-pass and early depth rejection, so only the ones with holes are tested.
            const bool holes = tested && (faded || !texture || !texture->ok() || cut_out(*texture));
            out->render.materials[i].alpha =
                !reflective && holes ? render::AlphaMode::Test : render::AlphaMode::Opaque;
            out->render.materials[i].matte = !reflective && tested && !holes;
            out->render.materials[i].reflective = reflective && texture && carries_shine_mask(*texture);
        }
        if (!reflective && out->mesh.skin.empty()) {
            for (const auto& sm : out->render.submeshes) {
                const auto i = sm.material;
                if (i >= out->mesh.materials.size() ||
                    !out->mesh.materials[i].extra.get_int("infer_opacity").value_or(0)) {
                    continue;
                }
                const auto& texture = out->textures[i];
                if (texture && texture->texture &&
                    render::samples_translucency(out->render, sm, *texture->texture)) {
                    auto& material = out->render.materials[i];
                    material.alpha = render::AlphaMode::Blend;
                    material.shading = render::Shading::Glass;
                }
            }
        }
        if (!out->mesh.skin.empty() && !out->mesh.bones.empty()) {
            std::size_t truncated = 0;
            out->render.skinned_vertices = render::build_skinned_vertices(out->mesh, &truncated);
            out->skinned = !out->render.skinned_vertices.empty();
            stats_.skin_influences_truncated += truncated;
            pose_bind(*out);
        }
        // Morphs rewrite the vertices in the order of the file.
        if (out->mesh.morph_animations.empty()) {
            render::prepare_mesh(out->render);
        }
        m = std::move(out);
    });
    if (m) {
        ++stats_.models;
        // Decode the materials' data maps here, on the worker, not when the render thread uploads.
        for (const auto& t : m->textures) {
            if (t) {
                (void)material_images(t->path);
            }
        }
        if (!m->path.empty()) {
            for (std::size_t i = 0; i < m->render.materials.size(); ++i) {
                (void)material_images(m->path + ".materials/" + std::to_string(i));
            }
        }
    } else {
        ++stats_.models_failed;
    }
    return m;
}

bool AssetLoader::collect_parts(const std::string& path, const Mat4& parent, int depth, Prototype& out,
                                std::int64_t child, bool child_instantiated, const std::string& attachment,
                                const std::string& scope, std::vector<std::string>* visiting,
                                model::LightSetup* merged_setup, bool wheel) {
    const std::string key = asset_key(codec::native::native_prototype_path(path));
    std::vector<std::string> local_visiting;
    if (!visiting) {
        visiting = &local_visiting;
    }
    if (std::find(visiting->begin(), visiting->end(), key) != visiting->end()) {
        warn("prototype child cycle: " + path);
        return false;
    }
    if (!vfs_.exists(path) && !vfs_.exists(codec::native::native_prototype_path(path)) &&
        !vfs_.exists(codec::native::baked_prototype_path(path))) {
        warn("prototype not found: " + path);
        return false;
    }
    visiting->push_back(key);
    struct Pop {
        std::vector<std::string>* v;
        ~Pop() { v->pop_back(); }
    } pop{visiting};
    auto source = codec::legacy::read_prototype_source([this](const std::string& p) { return read(p); }, path);
    if (!source) {
        warn(path + ": " + source.error().message);
        return false;
    }
    for (const std::string& w : source->warnings) {
        warn(source->file + ": " + w);
    }
    const model::PropertyNode* proto = source->tree.root.child("Prototype");
    if (!proto) {
        warn(path + ": no Prototype node");
        return false;
    }
    // Particle prototypes name a model but draw particles; skip them for now.
    if (proto->get_int("isparticle").value_or(0) != 0) {
        return true;
    }
    if (depth == 0) {
        out.casts_shadow = proto->get_int("CastShadow").value_or(1) != 0;
        if (!out.casts_shadow) {
            ++stats_.no_cast_shadow;
        }
        std::string folded = vfs::fold_case(path);
        std::replace(folded.begin(), folded.end(), '\\', '/');
        out.squad_member = proto->get_int("Role") == 2;
        out.vehicle = folded.find("prototypes/vehicles/") != std::string::npos;
        out.movable = out.vehicle || folded.find("prototypes/persons/") != std::string::npos;
        out.house = std::any_of(house_folders_.begin(), house_folders_.end(), [&](const std::string& folder) {
            return folded.find(folder) != std::string::npos;
        });
        out.collision = codec::legacy::collision_shapes(source->tree);
        for (auto& point : codec::legacy::fire_prototype(source->tree).children) {
            out.fire_stages.push_back(std::move(point.effects));
        }
    }
    // A legacy wheel supplies its mesh only. Some wheel files were made from
    // complete vehicles and still carry their old axles and light rigs.
    const bool wheel_mesh = wheel && !source->native;
    // Read light setup for root or child (native embedded or sidecar).
    std::optional<model::LightSetup> own_setup;
    if (source->native) {
        if (depth == 0) {
            out.native = true;
        }
        const model::LightSetup& setup = source->setup;
        if (!setup.empty() || !setup.patterns.empty() || setup.sync || !setup.blue_switch.empty()) {
            own_setup = setup;
        }
    } else {
        const std::string sidecar = codec::native::light_setup_path(path);
        if (vfs_.exists(sidecar)) {
            if (auto text = read(sidecar)) {
                auto file = codec::native::read_light_setup(
                    std::string_view(reinterpret_cast<const char*>(text->data()), text->size()));
                if (!file) {
                    warn(sidecar + ": " + file.error().message);
                } else {
                    for (const std::string& warning : file->warnings) {
                        warn(sidecar + ": " + warning);
                    }
                    own_setup = std::move(file->setup);
                }
            }
        }
    }
    if (!wheel_mesh && merged_setup && own_setup) {
        if (depth == 0) {
            *merged_setup = std::move(*own_setup);
        } else {
            model::merge_child_light_setup(*merged_setup, *own_setup, parent, scope, attachment, child_instantiated);
        }
    }
    if (!wheel_mesh && !source->lamps.empty()) {
        out.lights.push_back({std::move(source->lamps), parent, depth == 0, attachment, child_instantiated});
    }
    const std::string model_name = proto->get_string("ModelName").value_or("");
    if (!model_name.empty()) {
        if (auto m = model(model_name, proto->get_int("AlphaReflection").value_or(0) != 0)) {
            // The child setting scales the person's skeleton, even for adult crews in some mods.
            // Keep the shared mesh and the placement of independent attachments unchanged.
            Mat4 placement = parent;
            if (!m->mesh.bones.empty() && proto->find("Role") && proto->get_int("Gender") == 2) {
                constexpr Vec3 kChildScale{0.7f, 0.7f, 0.7f};
                placement = render::operator*(parent, render::scaled_affine({}, {}, kChildScale));
            }
            out.parts.push_back({std::move(m), placement,
                                 proto->get_string("HalfBurnedModelName").value_or(""),
                                 proto->get_string("FullBurnedModelName").value_or(""), child,
                                 child_instantiated});
        } else if (depth == 0) {
            return false; // the prototype's own model is missing: draw a placeholder
        }
    }
    if (wheel_mesh || depth >= 4) {
        return true;
    }
    // Attached prototypes: "Child" nodes in lists such as Children, Wheels, Doors
    // and Superstructures, each placed relative to this prototype. A broken child
    // is skipped (its warning is logged).
    std::size_t child_ordinal = 0;
    for (const auto& list : proto->children) {
        for (const auto& c : list.children) {
            const std::string file = c.name == "Child" ? c.get_string("Filename").value_or("") : "";
            if (file.empty()) {
                continue;
            }
            const std::size_t ord = child_ordinal++;
            // The map switches the entries of the prototype's own Children list on and off; what
            // they attach goes with them (docs/formats/e4m.md "Object children").
            std::int64_t id = child;
            bool instantiated = child_instantiated;
            std::string next_attachment = attachment;
            if (depth == 0) {
                next_attachment = vfs::fold_case(c.get_string("Name").value_or(""));
                if (vfs::fold_case(list.name) == "children") {
                    id = c.get_int("ID").value_or(-1);
                    instantiated = c.get_int("Instantiate").value_or(1) != 0;
                }
            }
            const std::string seg = "c" + std::to_string(ord);
            const std::string next_scope = scope.empty() ? seg : scope + "/" + seg;
            const std::size_t first_part = out.parts.size();
            const auto first_light = out.lights.size();
            collect_parts(file, render::operator*(parent, child_transform(c)), depth + 1, out, id,
                          instantiated, next_attachment, next_scope, visiting, merged_setup,
                          vfs::fold_case(list.name) == "wheels");
            // A nested part must pass every attachment mask on its way to the root.
            const auto mask = static_cast<std::uint8_t>(c.get_int("BurnStatus").value_or(7) & 7);
            for (auto k = first_part; k < out.parts.size(); ++k) {
                out.parts[k].burn_states &= mask;
            }
            for (auto k = first_light; k < out.lights.size(); ++k) {
                for (auto& light : out.lights[k].lights) {
                    light.states &= mask;
                }
            }
            if (depth == 0) {
                auto motion = child_tracks(c);
                if (vfs::fold_case(list.name) == "doors") {
                    const auto child_id = c.get_int("ID").value_or(0);
                    for (auto k = first_part; k < out.parts.size(); ++k)
                        out.parts[k].door = child_id;
                    // A hinged house door turns about the child origin. Keep authored tracks.
                    const std::span<const PrototypePart> leaf(out.parts.data() + first_part,
                                                              out.parts.size() - first_part);
                    const bool morphs = std::any_of(leaf.begin(), leaf.end(), [](const PrototypePart& part) {
                        return part.model && !part.model->mesh.morph_animations.empty();
                    });
                    if (motion.empty() && child_id > 0 && !(out.movable && morphs)) {
                        if (auto swing = hinge_track(c, out.movable ? door_swing_limit(leaf) : 180.0f)) {
                            swing->channel = (out.movable ? "door:" : "house:") + std::to_string(child_id);
                            motion.push_back(std::move(*swing));
                        }
                    }
                }
                if (!motion.empty()) {
                    auto tracks = std::make_shared<const std::vector<render::PartTrack>>(std::move(motion));
                    for (std::size_t k = first_part; k < out.parts.size(); ++k)
                        out.parts[k].tracks = tracks;
                }
                for (std::size_t k = first_part; k < out.parts.size(); ++k) {
                    out.parts[k].attachment = next_attachment;
                }
            }
            if (vfs::fold_case(list.name) == "ceiling") {
                for (std::size_t k = first_part; k < out.parts.size(); ++k) {
                    out.parts[k].ceiling = true;
                }
            }
            if (depth == 0 && vfs::fold_case(list.name) == "wheels") {
                for (std::size_t k = first_part; k < out.parts.size(); ++k) {
                    out.parts[k].wheel = true;
                }
            }
        }
    }
    return true;
}

std::shared_ptr<const Prototype> AssetLoader::prototype(const std::string& path) {
    auto slot = prototypes_.slot(asset_key(path));
    std::call_once(slot->once, [&] { slot->value = load_prototype(path); });
    return slot->value;
}

std::shared_ptr<const Prototype> AssetLoader::load_prototype(const std::string& path) {
    auto p = std::make_shared<Prototype>();
    p->path = path;
    const bool ok = guarded(*this, path, [&] {
        const std::string folded = vfs::fold_case(path);
        if (folded.ends_with(".v3o") || folded.ends_with(".glb") || folded.ends_with(".gltf") ||
            folded.ends_with(".oemesh")) {
            if (auto m = model(path)) {
                p->parts.push_back({std::move(m), Mat4{}});
            } else {
                p->status = Prototype::Status::Broken;
            }
            return;
        }
        ++stats_.prototypes;
        model::LightSetup merged;
        if (!collect_parts(path, Mat4{}, 0, *p, -1, true, {}, {}, nullptr, &merged)) {
            p->status = Prototype::Status::Broken;
            p->parts.clear();
        } else if (p->parts.empty()) {
            p->status = Prototype::Status::NoModel;
        }
        if (p->status != Prototype::Status::Broken &&
            (!merged.empty() || !merged.patterns.empty() || merged.sync || !merged.blue_switch.empty())) {
            p->light_setup = std::make_shared<const model::LightSetup>(std::move(merged));
        }
    });
    if (!ok) {
        p->status = Prototype::Status::Broken;
        p->parts.clear();
    }
    if (p->status == Prototype::Status::Broken) {
        ++stats_.prototypes_failed;
    } else if (p->status == Prototype::Status::NoModel) {
        ++stats_.prototypes_without_model;
    }
    return p;
}

// --- GpuAssets ------------------------------------------------------------------

GpuAssets::GpuAssets(drivers::Renderer& renderer, AssetLoader& loader)
    : renderer_(renderer), loader_(loader) {
    // Checker for missing textures: unmistakable, but not painful to look at.
    model::Image checker{64, 64, std::vector<std::uint8_t>(64 * 64 * 4)};
    for (std::uint32_t y = 0; y < 64; ++y) {
        for (std::uint32_t x = 0; x < 64; ++x) {
            const bool on = ((x / 8) + (y / 8)) % 2 == 0;
            std::uint8_t* px = &checker.rgba[(std::size_t{y} * 64 + x) * 4];
            px[0] = on ? 230 : 40;
            px[1] = on ? 60 : 40;
            px[2] = on ? 200 : 40;
            px[3] = 255;
        }
    }
    if (auto t = renderer_.create_texture(checker)) {
        checker_ = *t;
    }
    // Unit box around the origin, one face per side so the normals are flat.
    render::RenderMesh box;
    const Vec3 n[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (const Vec3& f : n) {
        const Vec3 u = f.z != 0 ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
        const Vec3 v = render::cross(f, u);
        const auto base = static_cast<std::uint32_t>(box.vertices.size());
        for (int i = 0; i < 4; ++i) {
            const float a = (i == 1 || i == 2) ? 0.5f : -0.5f;
            const float b = i >= 2 ? 0.5f : -0.5f;
            render::Vertex vert;
            vert.position = f * 0.5f + u * a + v * b;
            vert.normal = f;
            vert.uv = {a + 0.5f, b + 0.5f};
            box.vertices.push_back(vert);
        }
        box.indices.insert(box.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
    box.submeshes.push_back({0, static_cast<std::uint32_t>(box.indices.size()), 0});
    box.materials.push_back({checker_, render::AlphaMode::Opaque, false, false, {1, 1, 1, 1}});
    box.bounds = {{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
    if (auto m = renderer_.create_mesh(box)) {
        box_ = *m;
    }
}

GpuModel GpuAssets::placeholder(const Aabb& bounds) const {
    GpuModel g;
    g.mesh = box_;
    g.placeholder = true;
    g.bounds = {{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
    const Vec3 size{std::max(bounds.max.x - bounds.min.x, 1.0f), std::max(bounds.max.y - bounds.min.y, 1.0f),
                    std::max(bounds.max.z - bounds.min.z, 1.0f)};
    const Vec3 center = (bounds.min + bounds.max) * 0.5f;
    Mat3 scale;
    scale.m[0][0] = size.x;
    scale.m[1][1] = size.y;
    scale.m[2][2] = size.z;
    g.local = render::affine(scale, center);
    return g;
}

std::uint32_t GpuAssets::texture(const CpuTexture* t) {
    if (!t) {
        return render::kNoTexture;
    }
    if (auto it = textures_.find(t); it != textures_.end()) {
        return it->second;
    }
    std::uint32_t handle = checker_;
    if (t->ok()) {
        auto h = t->texture ? renderer_.create_streamed_texture(t->texture)
                            : renderer_.create_texture(*t->image);
        if (h) {
            handle = *h;
        } else {
            loader_.warn(t->path + ": " + h.error().message);
        }
    }
    textures_.emplace(t, handle);
    return handle;
}

render::MaterialMaps GpuAssets::material_maps(const std::string& path) {
    if (path.empty()) return {};
    const auto key = asset_key(path);
    if (auto it = maps_.find(key); it != maps_.end()) return it->second;
    render::MaterialMaps maps;
    if (const auto images = loader_.material_images(path)) {
        const auto upload = [&](const std::optional<model::Image>& image) {
            if (!image) {
                return render::kNoTexture;
            }
            const auto id = renderer_.create_texture(*image, false);
            if (!id) {
                loader_.warn(path + ": material map: " + id.error().message);
                return render::kNoTexture;
            }
            return *id;
        };
        maps.surface = upload(images->surface);
        maps.response = upload(images->response);
        loader_.material_images_uploaded(path);
    }
    maps_.emplace(key, maps);
    return maps;
}

void GpuAssets::bind_materials(render::RenderMesh& mesh, const CpuModel& model) {
    for (std::size_t i = 0; i < mesh.materials.size(); ++i) {
        auto& m = mesh.materials[i];
        if (i < model.textures.size()) {
            const auto* t = model.textures[i].get();
            m.texture = texture(t);
            if (t) m.maps = material_maps(t->path);
        }
        if (!model.path.empty()) {
            const auto local = material_maps(model.path + ".materials/" + std::to_string(i));
            if (local.surface != render::kNoTexture) m.maps.surface = local.surface;
            if (local.response != render::kNoTexture) m.maps.response = local.response;
        }
    }
}

const GpuModel& GpuAssets::model(const CpuModel& m) {
    if (auto it = models_.find(&m); it != models_.end()) {
        return it->second;
    }
    render::RenderMesh mesh = m.render; // materials get renderer texture handles
    bind_materials(mesh, m);
    GpuModel g;
    g.bounds = m.render.bounds;
    if (auto h = renderer_.create_mesh(mesh)) {
        g.mesh = *h;
        if (m.skinned) {
            const auto bones = static_cast<std::uint32_t>(m.mesh.bones.size());
            if (auto base = renderer_.allocate_bones(bones)) {
                g.bone_base = *base;
                if (!m.bind_pose.empty()) {
                    renderer_.update_bones(g.bone_base, m.bind_pose);
                }
            }
        }
    } else {
        loader_.warn(m.path + ": " + h.error().message);
        g = placeholder(m.render.bounds);
        ++placeholders;
    }
    return models_.emplace(&m, g).first->second;
}

} // namespace oe::assets
