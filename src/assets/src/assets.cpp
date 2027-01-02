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
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/vmo.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/materials/convert.hpp"
#include "oe/render/lights.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/model_prepare.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/object_cards.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/roads/textures.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <exception>
#include <fstream>
#include <sstream>

namespace oe::assets {

// Defined below, with the loader's other questions about textures.
bool carries_shine_mask(const CpuTexture& t);
bool cut_out(const CpuTexture& t);

namespace {

using render::operator*;
using render::operator+;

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

// The loaded textures of a model's materials, as the material rules ask for them.
class LoadedTextures final : public render::MaterialTextures {
  public:
    explicit LoadedTextures(const CpuModel& model) : textures_(model.textures), surfaces_(model.surfaces) {}
    bool usable(std::size_t i) const override { return textures_[i] && textures_[i]->ok(); }
    bool cut_out(std::size_t i) const override { return assets::cut_out(*textures_[i]); }
    bool invisible(std::size_t i) const override {
        const auto& source = textures_[i]->pixels;
        if (!source || !render::invisible_placeholder(*source->small())) return false;
        // A small mip can lose a last visible texel. Confirm against the original.
        const auto all = source->all();
        return all && (all == source->small() || render::invisible_placeholder(*all));
    }
    bool shine_mask(std::size_t i) const override { return assets::carries_shine_mask(*textures_[i]); }
    bool reflection_mask(std::size_t i) const override {
        return textures_[i] && textures_[i]->reflection_mask;
    }
    const model::Texture* pixels(std::size_t i) const override {
        if (!textures_[i] || (i < surfaces_.size() && surfaces_[i])) {
            return nullptr;
        }
        held_.push_back(textures_[i]->texture());
        return held_.back().get();
    }

  private:
    const std::vector<std::shared_ptr<const CpuTexture>>& textures_;
    const std::vector<std::shared_ptr<const CpuMaterial>>& surfaces_;
    mutable std::vector<std::shared_ptr<const model::Texture>> held_; // what pixels() gave out
};

// "cache:<file>": a texture made from a material (AssetLoader::set_material_cache).
constexpr std::string_view kCachePrefix = "cache:";

std::filesystem::path cache_path(std::string_view path) {
    path.remove_prefix(kCachePrefix.size());
    return std::filesystem::path(std::u8string(path.begin(), path.end()));
}

std::string cache_name(const std::filesystem::path& file) {
    const auto text = file.u8string();
    return std::string(kCachePrefix) + std::string(text.begin(), text.end());
}

std::optional<Bytes> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return std::nullopt;
    }
    const auto size = in.tellg();
    if (size < 0) {
        return std::nullopt;
    }
    Bytes out(static_cast<std::size_t>(size));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(out.data()), size);
    return in ? std::optional<Bytes>(std::move(out)) : std::nullopt;
}

// Written under another name first: another program may read the cache, or this one may be stopped.
bool write_file(const std::filesystem::path& file, const Bytes& bytes) {
    std::filesystem::path part = file;
    part += "." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())) + ".part";
    std::error_code ec;
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            std::filesystem::remove(part, ec);
            return false;
        }
    }
    std::filesystem::rename(part, file, ec);
    if (ec) {
        std::filesystem::remove(part, ec);
        return false;
    }
    return true;
}

// Places a glTF or slot material's texture on the model's UVs. A vertex that surfaces with different
// transforms share keeps the first one's (modellers split UVs there anyway).
void transform_uvs(model::Mesh& mesh, const std::vector<std::optional<model::SurfaceMaterial>>& surfaces) {
    std::vector<bool> done(mesh.vertices.size(), false);
    for (const auto& t : mesh.triangles) {
        if (t.material >= surfaces.size() || !surfaces[t.material]) {
            continue;
        }
        const model::SurfaceMaterial& m = *surfaces[t.material];
        if (m.uv_scale == Vec2{1, 1} && m.uv_offset == Vec2{} && m.rotation == 0) {
            continue;
        }
        const float a = m.rotation * std::numbers::pi_v<float> / 180.0f, c = std::cos(a), s = std::sin(a);
        for (const std::uint32_t v : t.vertices) {
            if (v >= done.size() || done[v]) {
                continue;
            }
            done[v] = true;
            Vec2& uv = mesh.vertices[v].uv;
            const float x = uv.x * m.uv_scale.x, y = uv.y * m.uv_scale.y;
            uv = {c * x + s * y + m.uv_offset.x, c * y - s * x + m.uv_offset.y};
        }
    }
}

constexpr std::uint32_t kKeptSize = 256; // longer side of the largest level that stays in memory

} // namespace

TexturePixels::TexturePixels(std::shared_ptr<const model::Texture> all, std::shared_ptr<Link> link,
                             std::string path)
    : shape_{all->format, all->width, all->height, {}, all->mip_levels}, small_(all), link_(std::move(link)),
      path_(std::move(path)), mapped_(link_ && all->data.shared()), all_(std::move(all)) {
    std::uint32_t first = 0;
    while ((std::max(shape_.width, shape_.height) >> first) > kKeptSize) {
        ++first;
    }
    first = render::usable_texture_level(shape_, first);
    if (link_ && first > 0) {
        auto small = render::texture_from_level(all_, first);
        if (!small.data.empty()) {
            if (!mapped_) {
                small.data.edit(); // a copy of its own, or it would keep all levels
            }
            small_ = std::make_shared<const model::Texture>(std::move(small));
        }
    }
}

model::Image CpuTexture::picture() const {
    if (image) {
        return *image;
    }
    const auto all = texture();
    // An empty picture counts as valid(), so say that a pixel is missing.
    return all ? render::decode_texture(*all) : model::Image{1, 1, {}};
}

void TexturePixels::drop() {
    if (droppable()) {
        const std::scoped_lock lock(mutex_);
        last_ = all_;
        all_.reset();
    }
}

std::shared_ptr<const model::Texture> TexturePixels::all() {
    {
        const std::scoped_lock lock(mutex_);
        if (all_) {
            return all_;
        }
        if (auto held = last_.lock()) {
            return held;
        }
    }
    std::shared_ptr<const model::Texture> again;
    try {
        const std::shared_lock lock(link_->mutex);
        if (link_->loader) {
            again = link_->loader->read_texture(path_);
        }
    } catch (const std::bad_alloc&) {
        return {};
    }
    // The file may have been replaced since (live reload): the new one belongs to a new texture.
    if (again && (again->format != shape_.format || again->width != shape_.width ||
                  again->height != shape_.height || again->mip_levels != shape_.mip_levels)) {
        again.reset();
    }
    const std::scoped_lock lock(mutex_);
    last_ = again;
    return again;
}

void TexturePixels::read() {
    std::shared_ptr<const model::Texture> pixels = all();
    if (pixels && mapped_) {
        // Bring the pages in here, not on the render thread.
        volatile std::uint8_t sink = 0;
        for (std::size_t at = 0; at < pixels->data.size(); at += 4096) {
            sink = pixels->data[at];
        }
        (void)sink;
    }
    {
        const std::scoped_lock lock(mutex_);
        if (!all_) {
            all_ = std::move(pixels);
            once_ = true;
        }
        ready_ = true;
        reading_ = false;
    }
    done_.notify_all();
}

void TexturePixels::prepare() {
    {
        const std::scoped_lock lock(mutex_);
        if (reading_ || (all_ && (!mapped_ || ready_))) {
            return;
        }
        reading_ = true;
    }
    {
        const std::shared_lock lock(link_->mutex);
        if (link_->loader) {
            link_->loader->run([self = shared_from_this()] { self->read(); });
            return;
        }
    }
    const std::scoped_lock lock(mutex_);
    reading_ = false;
}

std::shared_ptr<const model::Texture> TexturePixels::fetch(bool wait) {
    if (!wait) {
        prepare();
    }
    std::shared_ptr<const model::Texture> found;
    {
        std::unique_lock lock(mutex_);
        if (wait) {
            done_.wait(lock, [&] { return !reading_; });
        }
        if (!reading_ && all_) {
            found = all_;
            if (std::exchange(once_, false)) { // read for this call alone
                last_ = all_;
                all_.reset();
            }
        }
    }
    return found || !wait ? found : all();
}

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
    if (!d || d->get_int("Type").value_or(0) != 0) {
        return std::nullopt;
    }
    const Vec3 raw_axis{d->get_float("AxisX").value_or(0), d->get_float("AxisY").value_or(0),
                        d->get_float("AxisZ").value_or(0)};
    const Vec3 axis = render::normalize(raw_axis);
    if (render::length(axis) == 0) {
        return std::nullopt;
    }
    const float angle = std::clamp(d->get_float("OpenAngle").value_or(0), -max_degrees, max_degrees) *
                        (std::numbers::pi_v<float> / 180);
    if (!std::isfinite(angle) || angle == 0) {
        return std::nullopt;
    }
    const Vec3 hinge{child.get_float("PosX").value_or(0), child.get_float("PosY").value_or(0),
                     child.get_float("PosZ").value_or(0)};
    const render::Quat q = render::axis_angle(axis, angle);
    const Mat4 pivot = render::affine({}, hinge);
    return render::PartTrack{{}, {{pivot}, {render::matrix_from(q, hinge)}}, render::inverse_rigid(pivot)};
}

// Only a compact, single-piece fixture can have a candidate lens tip.
// A flat top has multiple distinct highest vertices, not a peak.
std::optional<Vec3> fixture_peak(const Prototype& prototype) {
    if (prototype.movable || prototype.vehicle || prototype.native || prototype.lights.empty() ||
        prototype.parts.size() != 1 || !prototype.parts.front().model) {
        return std::nullopt;
    }
    const auto& part = prototype.parts.front();
    const auto& bounds = part.model->render.bounds;
    using render::operator-;
    const Vec3 size = bounds.max - bounds.min;
    if (std::max({size.x, size.y, size.z}) > render::kUnitsPerMetre) {
        return std::nullopt;
    }
    std::optional<Vec3> tip;
    for (const auto& v : part.model->render.vertices) {
        const Vec3 p = v.position;
        if (std::abs(p.z - bounds.max.z) > 0.01f) continue;
        if (tip && (std::abs(tip->x - p.x) > 0.01f || std::abs(tip->y - p.y) > 0.01f)) {
            return std::nullopt;
        }
        tip = p;
    }
    if (tip) return render::transform_point(part.transform, *tip);
    return std::nullopt;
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

float door_hinge_limit(const model::PropertyNode& child, std::span<const PrototypePart> parts, bool movable) {
    if (!movable) return 180.0f;
    const auto* d = child.child("Door");
    const float az = std::abs(d ? d->get_float("AxisZ").value_or(0) : 0.0f);
    const float ax = std::abs(d ? d->get_float("AxisX").value_or(0) : 0.0f);
    const float ay = std::abs(d ? d->get_float("AxisY").value_or(0) : 0.0f);
    if (az < std::max(ax, ay)) return 180.0f;
    return door_swing_limit(parts);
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

template <typename T> void AssetLoader::Cache<T>::erase(const std::string& key, const T* only) {
    std::shared_ptr<Slot<T>> last; // goes after the lock
    std::lock_guard lock(mutex_);
    if (const auto it = slots_.find(key);
        it != slots_.end() && it->second->ready.load(std::memory_order_acquire) == only) {
        last = std::move(it->second);
        slots_.erase(it);
    }
}

void AssetLoader::forget(const Prototype& prototype) { prototypes_.erase(asset_key(prototype.path), &prototype); }

void AssetLoader::forget(const CpuModel& model) {
    const std::string key = asset_key(model.path);
    if (const auto source = model.source.lock()) {
        forget(*source);
        return;
    }
    models_.erase(key, &model);
    models_.erase(key + "|reflective", &model);
}

void AssetLoader::forget(const CpuTexture& texture) { textures_.erase(asset_key(texture.path), &texture); }

void AssetLoader::invalidate_model(const std::string& path) {
    const std::string key = asset_key(path);
    models_.erase(key);
    models_.erase(key + "|reflective");
    prototypes_.erase(key);
}

void AssetLoader::invalidate_material(const std::string& path) {
    surface_materials_.erase(asset_key(path));
}

void AssetLoader::set_material_cache(std::filesystem::path folder) {
    material_cache_ = std::move(folder);
    // The oldest go when it grows too large; they are only converted again.
    constexpr std::uintmax_t kMost = std::uintmax_t{4} << 30;
    struct Entry {
        std::filesystem::path path;
        std::filesystem::file_time_type time;
        std::uintmax_t size;
    };
    std::vector<Entry> entries;
    std::uintmax_t total = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(material_cache_, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code skip;
        const std::string name = it->path().filename().string();
        // Only what make_material wrote: folders named by a fingerprint.
        if (!it->is_directory(skip) || name.size() != 32 ||
            name.find_first_not_of("0123456789abcdef") != std::string::npos) {
            continue;
        }
        Entry e{it->path(), it->last_write_time(skip), 0};
        for (std::filesystem::directory_iterator f(it->path(), skip), last; !skip && f != last; f.increment(skip)) {
            std::error_code unknown;
            const auto size = f->file_size(unknown);
            e.size += unknown ? 0 : size;
        }
        total += e.size;
        entries.push_back(std::move(e));
    }
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.time < b.time; });
    for (const Entry& e : entries) {
        if (total <= kMost) {
            break;
        }
        std::error_code skip;
        std::filesystem::remove_all(e.path, skip);
        total -= e.size;
    }
}

Result<model::SurfaceMaterial> AssetLoader::read_material(const std::string& path) {
    std::vector<std::string> warnings;
    auto out = codec::native::read_material(
        path, [&](const std::string& file) { return vfs_.read(file); },
        [&](const std::string& file) { return vfs_.exists(file); }, &warnings);
    for (const auto& w : warnings) {
        warn(w);
    }
    return out;
}

std::shared_ptr<const CpuMaterial> AssetLoader::material(const std::string& path, float world_size_m) {
    return surface_materials_.slot(asset_key(path))->get([&]() -> std::shared_ptr<const CpuMaterial> {
        const auto source = read_material(path);
        if (!source) {
            warn("material " + path + ": " + source.error().message);
            auto broken = std::make_shared<CpuMaterial>();
            broken->path = path;
            return broken;
        }
        return make_material(path, *source, [&](const std::string& file) { return vfs_.read(file); }, world_size_m,
                             true);
    });
}

std::shared_ptr<const CpuMaterial> AssetLoader::material(const std::string& key, const model::SurfaceMaterial& source,
                                                         float world_size_m) {
    return surface_materials_.slot(asset_key(key))->get([&] {
        return make_material(key, source, [&](const std::string& file) { return vfs_.read(file); }, world_size_m,
                             false);
    });
}

std::shared_ptr<const CpuMaterial>
AssetLoader::make_material(const std::string& key, const model::SurfaceMaterial& source,
                           const std::function<Result<Bytes>(const std::string&)>& read, float world_size_m,
                           bool file) {
    auto out = std::make_shared<CpuMaterial>();
    out->path = key;
    out->source = source;
    out->emissive_layout = materials::emissive_layout(source);
    guarded(*this, key, [&] {
        std::shared_ptr<const CpuTexture>* const parts[] = {&out->color, &out->surface, &out->response};
        constexpr materials::Part kParts[] = {materials::Part::Color, materials::Part::Surface,
                                              materials::Part::Response};
        constexpr const char* kNames[] = {"color.dds", "surface.dds", "response.dds"};
        // A baked mod has the textures, not the pictures.
        if (file) {
            bool baked = false;
            for (std::size_t i = 0; i < 3; ++i) {
                const std::string path = materials::baked_file(key, kParts[i]);
                if (use_baked_mesh(vfs_, key, path)) {
                    *parts[i] = texture(path);
                    baked = true;
                }
            }
            if (baked) {
                out->ok = true;
                return;
            }
        }
        const materials::MaterialLookup lookup = [&](const std::string& path) { return read_material(path); };
        std::filesystem::path folder;
        std::error_code ec;
        if (!material_cache_.empty()) {
            const std::string name = materials::fingerprint(source, read, lookup, world_size_m);
            if (!name.empty()) { // empty: a picture is missing; convert() says which
                folder = material_cache_ / name;
            }
        }
        // "done" is written last: a folder without it was left half full.
        if (!folder.empty() && std::filesystem::exists(folder / "done", ec)) {
            bool all = true;
            for (std::size_t i = 0; i < 3 && all; ++i) {
                if (!std::filesystem::exists(folder / kNames[i], ec)) {
                    continue;
                }
                const std::string path = cache_name(folder / kNames[i]);
                auto pixels = read_texture(path);
                all = pixels != nullptr;
                if (all) {
                    auto t = std::make_shared<CpuTexture>();
                    t->path = path;
                    t->pixels = hold(std::move(pixels), path);
                    *parts[i] = std::move(t);
                }
            }
            if (all) {
                out->ok = true;
                return;
            }
            out->color = out->surface = out->response = nullptr;
        }
        auto set = materials::convert(source, read, lookup, materials::kMaxSide, world_size_m);
        if (!set) {
            warn("material " + key + ": " + set.error().message);
            return;
        }
        for (const auto& w : set->warnings) {
            warn("material " + key + ": " + w);
        }
        if (!folder.empty()) {
            std::filesystem::create_directories(folder, ec);
        }
        bool stored = !folder.empty() && !ec;
        std::optional<model::Texture>* const made[] = {&set->color, &set->surface, &set->response};
        for (std::size_t i = 0; i < 3; ++i) {
            if (!*made[i]) {
                continue;
            }
            std::string path;
            if (stored) {
                const auto dds = codec::image::write_dds_bc(**made[i]);
                stored = dds && write_file(folder / kNames[i], *dds);
                path = stored ? cache_name(folder / kNames[i]) : std::string();
            }
            auto t = std::make_shared<CpuTexture>();
            t->path = path.empty() ? key + "#" + kNames[i] : path;
            t->pixels = hold(std::make_shared<const model::Texture>(std::move(**made[i])), path);
            *parts[i] = std::move(t);
        }
        if (stored) {
            (void)write_file(folder / "done", Bytes{'1'});
        }
        out->ok = true;
    });
    return out;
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
    link_->loader = this;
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
    const std::scoped_lock lock(link_->mutex);
    link_->loader = nullptr;
}

void AssetLoader::run(std::function<void()> job) {
    {
        std::lock_guard lock(queue_mutex_);
        jobs_.push_back(std::move(job));
    }
    queue_cv_.notify_one();
}

void AssetLoader::tidy() {
    constexpr unsigned kQuietFrames = 120; // by then the first views have what they need
    std::vector<std::weak_ptr<TexturePixels>> drop;
    {
        const std::scoped_lock lock(large_mutex_);
        if (large_.empty()) {
            return;
        }
        if (outstanding() > 0 || large_.size() != large_seen_) {
            large_seen_ = large_.size();
            quiet_frames_ = 0;
            return;
        }
        if (++quiet_frames_ < kQuietFrames) {
            return;
        }
        drop.swap(large_);
        large_bytes_ = 0;
        large_seen_ = 0;
        quiet_frames_ = 0;
    }
    // Giving gigabytes back takes a while: not on the render thread.
    run([drop = std::move(drop)] {
        for (const auto& texture : drop) {
            if (const auto pixels = texture.lock()) {
                pixels->drop();
            }
        }
    });
}

void AssetLoader::limit_large() {
    // What was asked for first is nearest to the camera, so the latest go. Somebody using one holds it.
    constexpr std::size_t kLimit = std::size_t{1536} << 20;
    constexpr std::size_t kStreamingLimit = std::size_t{256} << 20;
    std::vector<std::weak_ptr<TexturePixels>> drop;
    if (streaming_.load()) {
        const std::scoped_lock lock(large_mutex_);
        if (large_bytes_ <= kStreamingLimit) {
            return;
        }
        // The older half: by now the GPU has taken what it needed of them.
        const auto half = large_.begin() + static_cast<std::ptrdiff_t>((large_.size() + 1) / 2);
        drop.assign(std::make_move_iterator(large_.begin()), std::make_move_iterator(half));
        large_.erase(large_.begin(), half);
        large_bytes_ = 0;
        for (const auto& texture : large_) {
            if (const auto pixels = texture.lock()) {
                large_bytes_ += pixels->bytes();
            }
        }
    } else {
        const std::scoped_lock lock(large_mutex_);
        while (large_bytes_ > kLimit && !large_.empty()) {
            if (const auto pixels = large_.back().lock()) {
                large_bytes_ -= std::min(large_bytes_, pixels->bytes());
            }
            drop.push_back(std::move(large_.back()));
            large_.pop_back();
        }
        if (large_.empty()) {
            large_bytes_ = 0;
        }
    }
    for (const auto& texture : drop) {
        if (const auto pixels = texture.lock()) {
            pixels->drop();
        }
    }
}

std::shared_ptr<TexturePixels> AssetLoader::hold(std::shared_ptr<const model::Texture> texture,
                                                 std::string path) {
    auto pixels =
        std::make_shared<TexturePixels>(std::move(texture), path.empty() ? nullptr : link_, std::move(path));
    if (pixels->droppable()) {
        const std::scoped_lock lock(large_mutex_);
        large_.push_back(pixels);
        large_bytes_ += pixels->bytes();
    }
    return pixels;
}

std::shared_ptr<const model::Texture> AssetLoader::read_texture(const std::string& path, std::string* error) {
    std::shared_ptr<const model::Texture> out;
    if (path.starts_with(kCachePrefix)) { // a converted material's texture, a file outside the game
        guarded(*this, path, [&] {
            if (const auto bytes = read_file(cache_path(path))) {
                if (auto r = codec::image::read_dds(*bytes)) {
                    out = std::make_shared<const model::Texture>(std::move(*r));
                } else if (error) {
                    *error = r.error().message;
                }
            }
        });
        return out;
    }
    guarded(*this, path, [&] {
        // From a pack: the levels stay where they are in the mapped file.
        const auto shared = vfs_.share(path);
        std::optional<Bytes> data;
        if (!shared && !(data = read(path))) {
            return;
        }
        const ByteView bytes = shared ? shared->bytes : ByteView(*data);
        if (codec::image::is_dds(bytes)) {
            if (auto r = codec::image::read_dds(bytes, shared ? shared->owner : nullptr)) {
                out = std::make_shared<const model::Texture>(std::move(*r));
            } else if (error) {
                *error = r.error().message;
            }
        } else if (auto img = codec::image::read_image(bytes)) {
            // The mips here, on the worker: the GPU streams its levels.
            const bool mask = without_extension(asset_key(path)).ends_with("_refmask");
            out = std::make_shared<const model::Texture>(render::with_mips(*img, !mask));
        } else if (error) {
            *error = img.error().message;
        }
    });
    return out;
}

void AssetLoader::worker() {
    for (;;) {
        std::string path;
        std::function<void()> job;
        {
            std::unique_lock lock(queue_mutex_);
            queue_cv_.wait(lock, [&] { return stop_ || !queue_.empty() || !jobs_.empty(); });
            if (stop_) {
                return;
            }
            if (!jobs_.empty()) {
                job = std::move(jobs_.front());
                jobs_.pop_front();
            } else {
                path = std::move(queue_.front());
                queue_.pop_front();
            }
        }
        if (job) {
            job();
            continue;
        }
        auto p = prototype(path);
        limit_large();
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
            const auto data = mount->read_limited(key, kMaxFile);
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
    const auto key = asset_key(path);
    // Several original emitters refer to the default sprite by its old directory.
    if (key == "base:textures/particles/default.dds" && !vfs_.exists(path) &&
        vfs_.exists("base:Emitters/default.dds")) {
        return texture("base:Emitters/default.dds");
    }
    auto slot = textures_.slot(key);
    return slot->get([&] { return load_texture(path); });
}

std::shared_ptr<const CpuTexture> AssetLoader::load_texture(const std::string& path) {
    auto t = std::make_shared<CpuTexture>();
    t->path = path;
    std::string problem;
    if (roads::is_road_texture(path)) { // a mod's picture, else our plain colour
        for (const std::string& file : roads::texture_files(path)) {
            if (vfs_.exists(file)) {
                if (auto own = texture(file); own->ok()) {
                    return own;
                }
            }
        }
        if (const auto plain = roads::texture(path)) {
            t->pixels = hold(std::make_shared<model::Texture>(render::with_mips(*plain)));
        }
    } else if (!vfs_.exists(path)) {
        ++stats_.textures_missing;
        warn("texture not found: " + path);
    } else if (auto read = read_texture(path, &problem)) {
        t->pixels = hold(std::move(read), path);
        // Search all image extensions within each mount before moving down the stack.
        // A mask cannot itself request a mask, so concurrent cache loads never form a cycle.
        const auto parsed = vfs::parse(path);
        const auto stem = without_extension(vfs::fold_case(parsed.path));
        if (!stem.ends_with("_refmask")) {
            std::array<std::string, std::size(render::kReflectionMaskExtensions)> keys;
            for (std::size_t i = 0; i < keys.size(); ++i) {
                keys[i] = stem + "_refmask" + render::kReflectionMaskExtensions[i];
            }
            const bool base = parsed.device == "base";
            if (const auto* mount = vfs_.find_mount(keys, base)) {
                for (const auto& key : keys) {
                    if (mount->find(key)) {
                        if (auto mask = texture(base ? "base:" + key : key); mask->ok()) {
                            t->reflection_mask = std::move(mask);
                            break;
                        }
                    }
                }
            }
        }
    } else if (!problem.empty()) {
        warn(path + ": " + problem);
    }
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
    for (const auto& candidate : render::model_texture_candidates(model_path, reference)) {
        if (vfs_.exists(candidate)) {
            if (auto t = texture(candidate); t->ok()) {
                return t;
            }
        }
    }
    const std::string dir = parent_path(model_path);
    std::string ref = reference;
    std::replace(ref.begin(), ref.end(), '\\', '/');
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
    if (t.image) {
        if (!t.image->valid()) {
            return false;
        }
        for (std::size_t at = 3; at < t.image->rgba.size(); at += 4) {
            if (t.image->rgba[at] != 255) {
                return true;
            }
        }
        return false;
    }
    int known = t.shine.value.load(std::memory_order_relaxed);
    if (known < 0) {
        const auto all = t.texture();
        known = all && render::carries_shine_mask(*all);
        t.shine.value.store(known, std::memory_order_relaxed);
    }
    return known != 0;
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
            const auto all = t.texture();
            known = !all || render::has_cutouts(*all);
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
    return slot->get([&] { return load_model(path, reflective); });
}

// Split before mesh optimisation reorders triangles. Remap only the vertices and materials used
// by this occurrence. The textures, material conversions and animation clips remain shared.
static void split_nodes(const std::shared_ptr<CpuModel>& source) {
    using render::operator-;
    const auto& mesh = source->mesh;
    if (mesh.nodes.size() <= 1)
        return;
    std::unordered_map<std::uint32_t, std::uint32_t> vertices, slots;
    for (const auto& node : mesh.nodes) {
        auto part = std::make_shared<CpuModel>();
        part->path = source->path;
        part->source = source;
        auto& dst = part->mesh;
        vertices.clear();
        slots.clear();
        for (auto tri : std::span(mesh.triangles).subspan(node.first, node.count)) {
            const auto slot = tri.material;
            if (slot >= mesh.materials.size())
                continue;
            const auto [at, fresh] = slots.try_emplace(slot, static_cast<std::uint32_t>(slots.size()));
            if (fresh) {
                part->node_slots.push_back(slot);
                dst.materials.push_back(mesh.materials[slot]);
                part->textures.push_back(source->textures[slot]);
                if (!source->surfaces.empty())
                    part->surfaces.push_back(source->surfaces[slot]);
            }
            tri.material = at->second;
            for (auto& index : tri.vertices) {
                const auto [v, added] =
                    vertices.try_emplace(index, static_cast<std::uint32_t>(vertices.size()));
                if (added) {
                    dst.vertices.push_back(mesh.vertices[index]);
                    if (!mesh.vertex_colors.empty())
                        dst.vertex_colors.push_back(mesh.vertex_colors[index]);
                    if (!mesh.skin.empty())
                        dst.skin.push_back(mesh.skin[index]);
                }
                index = v->second;
            }
            dst.triangles.push_back(tri);
        }
        part->render = render::build_render_mesh(dst);
        for (std::size_t i = 0; i < part->node_slots.size(); ++i)
            part->render.materials[i] = source->render.materials[part->node_slots[i]];
        if (source->skinned) {
            dst.bones = mesh.bones;
            part->skinned = true;
            part->bind_pose = source->bind_pose;
            part->bone_order = source->bone_order;
            part->own_animations = source->own_animations;
            part->animation_sets = source->animation_sets;
            part->render.skinned_vertices = render::build_skinned_vertices(dst);
            for (const auto& [from, to] : vertices)
                part->render.vertices[to] = source->render.vertices[from];
            part->render.bounds = render::compute_bounds(part->render.vertices);
        }
        dst.bounds = part->render.bounds;
        dst.sphere_center = (dst.bounds.min + dst.bounds.max) * 0.5f;
        dst.sphere_radius = render::length(dst.bounds.max - dst.sphere_center);
        render::prepare_mesh(part->render);
        source->nodes.push_back(std::move(part));
    }
}

const model::GlowSurface* mesh_light(const PrototypePart& part, const model::LightSetup& setup) {
    if (setup.surfaces.empty())
        return nullptr;
    const auto name = vfs::fold_case(part.mesh_child.name);
    for (const auto& link : setup.surfaces) {
        if (link.mesh.empty() || !link.model.empty())
            continue;
        const auto key = vfs::fold_case(link.mesh);
        if (key == name || key == part.attachment ||
            std::ranges::any_of(part.mounts, [&](const auto& mount) {
                return key == vfs::fold_case(mount.name);
            }))
            return &link;
    }
    return nullptr;
}

void scope_mesh_children(std::span<PrototypePart> parts, model::MeshChildNames& names,
                         const std::string& prefix, std::span<model::GlowSurface> links) {
    std::unordered_map<std::string, std::string> renamed;
    for (auto& part : parts) {
        part.mounted = true;
        auto& node = part.mesh_child;
        if (!node.id)
            continue;
        auto next = names.add(prefix + node.name, node.origin, node.enabled);
        if (!links.empty())
            renamed.emplace(vfs::fold_case(node.name), next.name);
        node = std::move(next);
    }
    for (auto& link : links) {
        const auto it = renamed.find(vfs::fold_case(link.mesh));
        link.mesh = it == renamed.end() ? prefix + link.mesh : it->second;
    }
}

void append_model_parts(std::vector<PrototypePart>& parts, PrototypePart body, model::MeshChildNames& names) {
    const auto& model = *body.model;
    if (model.mesh.nodes.empty()) {
        parts.push_back(std::move(body));
        return;
    }
    for (std::size_t i = 0; i < model.mesh.nodes.size(); ++i) {
        const auto& node = model.mesh.nodes[i];
        auto& part = parts.emplace_back(body);
        if (!model.nodes.empty())
            part.model = model.nodes[i];
        part.mesh_child = names.add(node.name, render::transform_point(body.transform, node.origin));
        // A replacement burnt model covers the whole body once.
        if (i > 0) {
            if (!body.half_burnt.empty())
                part.burn_states &= 1;
            if (!body.full_burnt.empty())
                part.burn_states &= 3;
            part.half_burnt.clear();
            part.full_burnt.clear();
        }
    }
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
        // The materials its surfaces wear, and where each finds its pictures.
        std::vector<std::optional<model::SurfaceMaterial>> worn;
        std::vector<std::string> worn_files; // empty: the glTF's own
        std::vector<codec::gltf::Image> own_images;
        bool loaded_from_baked = false;
        const bool try_baked = is_baked ? vfs_.exists(baked_path)
                                        : !baked_path.empty() && use_baked_mesh(vfs_, path, baked_path);
        if (try_baked) {
            if (auto bdata = read(baked_path)) {
                // An older bake has no node table. Recover the children from the source if available.
                if (auto bm = codec::native::read_baked_mesh(*bdata);
                    bm && !(is_gltf && bm->mesh.nodes.empty() && vfs_.exists(path))) {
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
                            t->pixels = hold(std::make_shared<model::Texture>(render::with_mips(*img)));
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
                    if (!bm) warn(baked_path + ": " + bm.error().message);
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
                        t->pixels = hold(std::make_shared<model::Texture>(render::with_mips(*img)));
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
                worn.resize(imported->mesh.materials.size());
                for (std::size_t i = 0; i < worn.size() && i < imported->surfaces.size(); ++i) {
                    if (codec::gltf::has_pbr(imported->surfaces[i])) {
                        worn[i] = imported->surfaces[i];
                    }
                }
                own_images = std::move(imported->images);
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
        if (const std::string slots_path = path + std::string(codec::native::kSlotsSuffix); vfs_.exists(slots_path)) {
            const auto text = read(slots_path);
            const auto slots = text ? codec::native::read_material_slots(*text)
                                    : Result<std::vector<codec::native::MaterialSlot>>(make_error("cannot be read"));
            if (!slots) {
                warn(slots_path + ": " + slots.error().message);
            } else {
                worn.resize(loaded.materials.size());
                worn_files.resize(loaded.materials.size());
                for (std::size_t i = 0; i < loaded.materials.size(); ++i) {
                    const std::string file = codec::native::slot_material(*slots, loaded.materials[i].name, i);
                    if (file.empty()) {
                        continue;
                    }
                    if (auto source = read_material(file)) {
                        worn[i] = std::move(*source);
                        worn_files[i] = file;
                    } else {
                        warn("material " + file + ": " + source.error().message);
                    }
                }
            }
        }
        if (!worn.empty()) {
            transform_uvs(loaded, worn);
        }
        auto out = std::make_shared<CpuModel>();
        out->path = path;
        out->mesh = std::move(loaded);
        out->own_animations = std::move(own_anims);
        out->render = render::build_render_mesh(out->mesh);
        out->textures.resize(out->render.materials.size());
        for (std::size_t i = 0; i < out->mesh.materials.size() && i < out->render.materials.size(); ++i) {
            out->textures[i] = i < embedded.size() && embedded[i]
                                   ? embedded[i]
                                   : texture_for_model(path, out->mesh.materials[i].texture);
        }
        for (std::size_t i = 0; i < worn.size() && i < out->render.materials.size(); ++i) {
            if (!worn[i]) {
                continue;
            }
            // How much of the world one repeat covers decides how large its textures need to be.
            float across = 0;
            for (const auto& sm : out->render.submeshes) {
                if (sm.material == i) {
                    across = std::max(across, render::texture_world_size(out->render, sm) / render::kUnitsPerMetre);
                }
            }
            std::shared_ptr<const CpuMaterial> made;
            if (i < worn_files.size() && !worn_files[i].empty()) {
                made = material(worn_files[i], across);
            } else {
                const std::string key = path + "#material/" + std::to_string(i);
                made = surface_materials_.slot(asset_key(key))->get([&] {
                    const std::string dir = parent_path(path);
                    return make_material(
                        key, *worn[i],
                        [&](const std::string& name) -> Result<Bytes> {
                            if (!name.starts_with('#')) {
                                return vfs_.read(join(dir, name));
                            }
                            std::size_t k = 0;
                            for (const char c : std::string_view(name).substr(1)) {
                                if (c < '0' || c > '9' || k > own_images.size()) {
                                    return make_error("no such picture");
                                }
                                k = k * 10 + static_cast<std::size_t>(c - '0');
                            }
                            return k < own_images.size() && !own_images[k].data.empty()
                                       ? Result<Bytes>(own_images[k].data)
                                       : Result<Bytes>(make_error("no such picture"));
                        },
                        across, false);
                });
            }
            if (!made->ok) {
                continue; // warned about: it keeps the look it had
            }
            out->surfaces.resize(out->render.materials.size());
            out->textures[i] = made->color;
            out->surfaces[i] = std::move(made);
        }
        out->glass_slots = render::apply_material_rules(out->mesh, out->render, reflective, LoadedTextures(*out));
        for (const auto slot : out->glass_slots) {
            out->textures.push_back(out->textures[slot]);
        }
        for (std::size_t i = 0; i < out->surfaces.size(); ++i) {
            if (out->surfaces[i]) {
                out->render.materials[i] = render::Material{};
                GpuAssets::apply_values(out->render.materials[i], out->surfaces[i]->source);
            }
        }
        if (!out->mesh.skin.empty() && !out->mesh.bones.empty()) {
            std::size_t truncated = 0;
            out->render.skinned_vertices = render::build_skinned_vertices(out->mesh, &truncated);
            out->skinned = !out->render.skinned_vertices.empty();
            stats_.skin_influences_truncated += truncated;
            pose_bind(*out);
        }
        split_nodes(out);
        // Morphs rewrite the vertices in the order of the file.
        if (out->mesh.morph_animations.empty()) {
            // A baked mod stores the finished result beside the model; used only if it was made from
            // exactly this geometry and these materials.
            const std::string stored = (loaded_from_baked ? baked_path : path) + ".oelod";
            bool ready = false;
            if (render::prepared_mesh_storable(out->render) && vfs_.exists(stored)) {
                if (const auto bytes = read(stored)) {
                    ready = render::read_prepared_mesh(*bytes, render::hash_prepare_inputs(out->render),
                                                       out->render);
                }
            }
            if (!ready) {
                render::prepare_mesh(out->render);
            }
        } else if (out->render.skinned_vertices.empty() && !out->render.indices.empty() &&
                   render::whole_triangles(out->render)) {
            // Plants that sway: the levels alone, which stand still.
            out->render.lods = std::make_shared<const render::MeshLods>(
                render::build_mesh_lods(out->render, render::casts_whole(out->render)));
        }
        out->render.ground = codec::legacy::is_open_house_floor(path);
        out->cards = render::add_object_cards(out->render, [&](std::size_t material) {
            const auto* t = out->textures[material].get();
            if (!t || !t->ok()) {
                return model::Image{};
            }
            if (!t->pixels) {
                return *t->image;
            }
            const auto small = t->pixels->small();
            std::uint32_t level = 0;
            while ((std::max(small->width, small->height) >> level) > 64 && level + 1 < small->mip_levels) {
                ++level;
            }
            return render::decode_texture(
                render::texture_from_level(small, render::usable_texture_level(*small, level)));
        });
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

bool PrototypeParticles::active(bool initial, bool burning, std::span<const std::int32_t> on,
                                std::span<const std::int32_t> off) const {
    if (fire_signal && !burning) return false;
    const auto enabled = [&](std::int32_t id, bool by_default) {
        return (by_default || std::ranges::find(on, id) != on.end()) &&
               std::ranges::find(off, id) == off.end();
    };
    if (child < 0 && !initial) return false;
    if (child >= 0 && !enabled(static_cast<std::int32_t>(child), initial)) return false;
    return std::ranges::all_of(mounts, [&](const auto& mount) { return enabled(mount.id, mount.enabled); });
}

bool AssetLoader::collect_parts(const std::string& path, const Mat4& parent, int depth, Prototype& out,
                                std::vector<PendingMount>& mounts, std::int64_t child,
                                bool child_instantiated, const std::string& attachment,
                                const std::string& scope, std::vector<std::string>* visiting,
                                model::LightSetup* merged_setup, bool wheel,
                                const std::string& parent_prefix) {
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
    // Particle prototypes name an effect where others name a model.
    if (proto->get_int("isparticle").value_or(0) != 0) {
        std::string effect = vfs::fold_case(proto->get_string("ModelName").value_or(""));
        effect.erase(0, effect.find_last_of("/\\") + 1);
        if (effect.ends_with(".xml")) {
            effect.resize(effect.size() - 4);
        }
        if (!effect.empty()) {
            auto& particle = out.particles.emplace_back(std::move(effect), parent, child, child_instantiated);
            const auto signals = compat_.lists.find("fire_signal_children");
            if (signals != compat_.lists.end() && !attachment.empty())
                particle.fire_signal =
                    std::ranges::find(signals->second, attachment) != signals->second.end();
        }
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
    // Scene::place shows a vehicle's direct model attachments even with Instantiate off.
    // Give their lamps the same default; explicit script switches still take precedence.
    const std::string model_name = proto->get_string("ModelName").value_or("");
    const bool lights_on = child_instantiated || (out.vehicle && depth == 1 && !model_name.empty());
    if (!wheel_mesh && merged_setup && own_setup) {
        if (depth == 0) {
            *merged_setup = std::move(*own_setup);
        } else {
            model::merge_child_light_setup(*merged_setup, *own_setup, parent, scope, attachment,
                                           lights_on, parent_prefix);
        }
    }
    if (!wheel_mesh && !source->lamps.empty()) {
        out.lights.push_back({std::move(source->lamps), parent, depth == 0, attachment, lights_on});
    }
    model::MeshChildNames names(*proto);
    if (!model_name.empty()) {
        if (auto m = model(model_name, proto->get_int("AlphaReflection").value_or(0) != 0)) {
            // The child setting scales the person's skeleton, even for adult crews in some mods.
            // Keep the shared mesh and the placement of independent attachments unchanged.
            Mat4 placement = parent;
            if (!m->mesh.bones.empty() && proto->find("Role") && proto->get_int("Gender") == 2) {
                constexpr Vec3 kChildScale{0.7f, 0.7f, 0.7f};
                placement = render::operator*(parent, render::scaled_affine({}, {}, kChildScale));
            }
            append_model_parts(out.parts, {std::move(m), placement,
                                 proto->get_string("HalfBurnedModelName").value_or(""),
                                 proto->get_string("FullBurnedModelName").value_or(""), child,
                                 child_instantiated}, names);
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
    int door_ordinal = 0;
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
            const auto first_surface = merged_setup ? merged_setup->surfaces.size() : 0;
            const auto first_light = out.lights.size();
            const auto first_particles = out.particles.size();
            const auto prefix = model::MeshChildNames::prefix(c, ord);
            const auto placement = render::operator*(parent, child_transform(c));
            const auto path_prefix = parent_prefix + prefix;
            const bool loaded = collect_parts(file, placement, depth + 1, out, mounts, id, instantiated,
                                              next_attachment, next_scope, visiting, merged_setup,
                                              vfs::fold_case(list.name) == "wheels", path_prefix);
            // A nested part must pass every attachment mask on its way to the root.
            // Earlier versions of our editor wrote BurnStatus 0 for new parts.
            auto mask = static_cast<std::uint8_t>(c.get_int("BurnStatus").value_or(7) & 7);
            if (mask == 0) mask = 7;
            if (loaded && depth > 0 && vfs::fold_case(list.name) == "children") {
                const bool enabled = c.get_int("Instantiate").value_or(1) != 0;
                if (!c.get_string("Name").value_or("").empty()) {
                    mounts.push_back({path_prefix.substr(0, path_prefix.size() - 1),
                                      render::transform_point(placement, {}), enabled, first_part,
                                      out.parts.size(), first_particles, out.particles.size()});
                } else if (!enabled) {
                    // Neither a map placement nor a script can enable an unnamed nested child.
                    // Hide the entire branch in every state, preserving pending mount ranges.
                    mask = 0;
                }
            }
            for (auto k = first_part; k < out.parts.size(); ++k) {
                auto& part = out.parts[k];
                part.burn_states &= mask;
            }
            std::span<model::GlowSurface> links;
            if (merged_setup)
                links = std::span(merged_setup->surfaces).subspan(first_surface);
            scope_mesh_children(std::span(out.parts).subspan(first_part), names, prefix, links);
            for (auto k = first_particles; k < out.particles.size(); ++k) {
                out.particles[k].burn_states &= mask;
            }
            for (auto k = first_light; k < out.lights.size(); ++k) {
                for (auto& light : out.lights[k].lights) {
                    light.states &= mask;
                }
            }
            if (depth == 0) {
                auto motion = child_tracks(c);
                if (vfs::fold_case(list.name) == "doors") {
                    if (c.child("Door")) {
                        ++door_ordinal;
                    }
                    const auto child_id = c.get_int("ID").value_or(door_ordinal);
                    for (auto k = first_part; k < out.parts.size(); ++k)
                        out.parts[k].door = child_id;
                    // A hinged house door turns about the child origin. Keep authored tracks.
                    const std::span<const PrototypePart> leaf(out.parts.data() + first_part,
                                                              out.parts.size() - first_part);
                    const bool morphs = std::any_of(leaf.begin(), leaf.end(), [](const PrototypePart& part) {
                        return part.model && !part.model->mesh.morph_animations.empty();
                    });
                    if (motion.empty() && child_id > 0 && !(out.movable && morphs)) {
                        if (auto swing = hinge_track(c, door_hinge_limit(c, leaf, out.movable))) {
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
    // Append after the mesh nodes so their IDs stay stable. The server uses
    // the same post-order traversal, including empty named attachments.
    if (depth == 0) {
        for (auto& mount : mounts) {
            const auto node = names.add(std::move(mount.name), mount.origin, mount.enabled);
            for (auto i = mount.first; i < mount.end; ++i)
                out.parts[i].mounts.push_back(node);
            for (auto i = mount.first_particle; i < mount.end_particle; ++i)
                out.particles[i].mounts.push_back(node);
        }
        std::erase_if(out.particles, [](const auto& p) { return !p.burn_states; });
    }
    return true;
}

std::shared_ptr<const Prototype> AssetLoader::prototype(const std::string& path) {
    auto slot = prototypes_.slot(asset_key(path));
    return slot->get([&] { return load_prototype(path); });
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
        std::vector<PendingMount> mounts;
        if (!collect_parts(path, Mat4{}, 0, *p, mounts, -1, true, {}, {}, nullptr, &merged)) {
            p->status = Prototype::Status::Broken;
            p->parts.clear();
        } else if (p->parts.empty()) {
            p->status = Prototype::Status::NoModel;
        } else {
            p->light_peak = fixture_peak(*p);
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
    box.materials.front().texture = render::kNoTexture;
    box.materials.front().color = {0.06f, 0.06f, 0.065f, 1};
    if (auto m = renderer_.create_mesh(box)) {
        cable_ = *m;
    }
}

GpuModel GpuAssets::cable() {
    GpuModel g;
    g.mesh = cable_;
    g.bounds = {{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}};
    return g;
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

GpuAssets::TextureEntry& GpuAssets::entry(const CpuTexture& t, bool srgb) {
    const auto [it, fresh] = textures_.try_emplace(&t);
    TextureEntry& e = it->second;
    if (fresh) {
        e.handle = checker_;
        if (t.ok()) {
            auto h = t.pixels ? renderer_.create_streamed_texture(t.pixels, srgb)
                              : renderer_.create_texture(*t.image, srgb);
            if (h) {
                e.handle = *h;
            } else {
                loader_.warn(t.path + ": " + h.error().message);
            }
            // Its small levels, here and on the GPU. The large ones have a budget of their own there.
            e.bytes = 2 * (t.pixels ? t.pixels->kept_bytes() : t.image->rgba.size());
        }
        bytes_ += e.bytes;
    }
    return e;
}

std::uint32_t GpuAssets::texture(const CpuTexture* t) {
    if (!t) {
        return render::kNoTexture;
    }
    TextureEntry& e = entry(*t);
    e.stays = true;
    return e.handle;
}

std::uint32_t GpuAssets::use(const CpuTexture* t, bool srgb, std::vector<const CpuTexture*>* counted) {
    if (!t || !t->ok()) {
        return render::kNoTexture;
    }
    TextureEntry& e = entry(*t, srgb);
    if (counted) {
        ++e.uses;
        counted->push_back(t);
    } else {
        e.stays = true;
    }
    return e.handle;
}

void GpuAssets::apply_values(render::Material& to, const model::SurfaceMaterial& from) {
    const model::SurfaceMaterial m = materials::drawn_values(from);
    const auto linear = [](float v) {
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    const bool glass = m.type == model::MaterialType::Glass;
    const bool leaves = m.type == model::MaterialType::Foliage;
    const auto alpha = glass                                                      ? model::MaterialAlpha::Blend
                       : leaves && m.alpha_mode == model::MaterialAlpha::Opaque ? model::MaterialAlpha::Cutout
                                                                                  : m.alpha_mode;
    to.color = {linear(m.color.x), linear(m.color.y), linear(m.color.z),
                alpha == model::MaterialAlpha::Opaque ? 1.0f : m.color.w};
    to.alpha = alpha == model::MaterialAlpha::Blend    ? render::AlphaMode::Blend
               : alpha == model::MaterialAlpha::Cutout ? render::AlphaMode::Test
                                                       : render::AlphaMode::Opaque;
    to.shading = alpha == model::MaterialAlpha::Blend ? render::Shading::Glass : render::Shading::Surface;
    to.maps.pbr = true;
    render::SurfaceValues& v = to.maps.values;
    v.roughness_min = m.roughness.empty() ? m.roughness_value : m.roughness_min;
    v.roughness_max = m.roughness.empty() ? m.roughness_value : m.roughness_max;
    v.metallic = m.metallic_value;
    v.occlusion = m.occlusion_strength;
    v.normal_strength = m.normal_strength;
    v.height_level = m.height_level;
    v.depth = m.height.empty() ? 0.0f : std::min(m.height_cm * 0.01f / std::max(m.size_m[0], 0.02f), 0.2f);
    const float f = (m.ior - 1) / (m.ior + 1);
    v.f0 = f * f;
    v.emission = Vec3{linear(m.emission_color.x), linear(m.emission_color.y), linear(m.emission_color.z)} *
                 m.emission_strength;
    v.coat = m.type == model::MaterialType::CarPaint && m.coat == 0 ? 1.0f : m.coat;
    v.coat_roughness = m.coat_roughness;
    v.flakes = m.flakes;
    v.translucency = leaves && m.translucency == 0 ? 0.5f : m.translucency;
    v.absorbs = m.absorbs;
    v.edge_blend = m.edge_blend;
    v.cutoff = m.alpha_cutoff;
    v.break_up = static_cast<std::uint8_t>(m.break_up);
    v.emissive_layout = materials::emissive_layout(m);
}

render::Material GpuAssets::material(const std::shared_ptr<const CpuMaterial>& made) {
    // Textures are known by their address, so what is here must stay alive: a new picture could get the
    // place in memory of a freed one, and would be drawn as that.
    auto& kept = laid_[asset_key(made->path)];
    if (kept != made) {
        if (kept) {
            replaced_.push_back(std::move(kept));
        }
        kept = made;
    }
    const CpuMaterial& material = *made;
    render::Material out;
    if (!material.ok) {
        out.texture = checker_;
        return out;
    }
    apply_values(out, material.source);
    out.texture = use(material.color.get(), true, nullptr);
    out.maps.surface = use(material.surface.get(), false, nullptr);
    out.maps.response = use(material.response.get(), false, nullptr);
    return out;
}

void GpuAssets::drop_replaced_materials() {
    const auto worn = [&](const CpuTexture* t) {
        return std::any_of(laid_.begin(), laid_.end(), [&](const auto& l) {
            const CpuMaterial& m = *l.second;
            return m.color.get() == t || m.surface.get() == t || m.response.get() == t;
        });
    };
    std::erase_if(replaced_, [&](const std::shared_ptr<const CpuMaterial>& old) {
        if (old.use_count() > 1) {
            return false; // a model wears it still
        }
        for (const auto* part : {&old->color, &old->surface, &old->response}) {
            const auto at = textures_.find(part->get());
            if (at == textures_.end() || at->second.uses > 0 || worn(at->first)) {
                continue;
            }
            if (at->second.handle != checker_) {
                renderer_.destroy_texture(at->second.handle);
            }
            bytes_ -= at->second.bytes;
            textures_.erase(at);
        }
        return true;
    });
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

void GpuAssets::bind_materials(render::RenderMesh& mesh, const CpuModel& model) { bind(mesh, model, nullptr); }

void GpuAssets::bind(render::RenderMesh& mesh, const CpuModel& model, std::vector<const CpuTexture*>* counted) {
    for (std::size_t i = 0; i < mesh.materials.size(); ++i) {
        auto& m = mesh.materials[i];
        if (i < model.surfaces.size() && model.surfaces[i]) {
            const CpuMaterial& own = *model.surfaces[i];
            m.texture = use(own.color.get(), true, counted);
            m.maps.surface = use(own.surface.get(), false, counted);
            m.maps.response = use(own.response.get(), false, counted);
            continue;
        }
        if (i < model.textures.size()) {
            const auto* t = model.textures[i].get();
            if (t && counted) {
                TextureEntry& e = entry(*t);
                ++e.uses;
                counted->push_back(t);
                m.texture = e.handle;
            } else {
                m.texture = texture(t);
            }
            if (t) m.maps = material_maps(t->path);
        }
        if (!model.path.empty()) {
            const auto slot = model.source_slot(static_cast<std::uint32_t>(i));
            const auto local = material_maps(model.path + ".materials/" + std::to_string(slot));
            if (local.surface != render::kNoTexture) m.maps.surface = local.surface;
            if (local.response != render::kNoTexture) m.maps.response = local.response;
        }
        if (i < model.textures.size() && model.textures[i] && model.textures[i]->reflection_mask) {
            // An authored material map takes precedence. Never fall back to reading opacity as shine.
            m.reflective = false;
            if (!m.maps.used()) {
                const auto handle = use(model.textures[i]->reflection_mask.get(), false, counted);
                if (handle != checker_ && handle != render::kNoTexture) {
                    m.maps.surface = handle;
                    m.maps.reflection_mask = true;
                    m.reflective = true;
                }
            }
        }
    }
}

std::uint64_t GpuAssets::bytes_of(const CpuModel& m) {
    const render::RenderMesh& r = m.render;
    std::uint64_t mesh = r.vertices.size() * sizeof(render::Vertex) + r.indices.size() * sizeof(std::uint32_t);
    if (r.lods) {
        mesh += r.lods->extra.vertices.size() * sizeof(render::Vertex) +
                r.lods->extra.indices.size() * sizeof(std::uint32_t);
    }
    return 2 * mesh + r.skinned_vertices.size() * 2 * sizeof(render::SkinnedVertex) +
           m.mesh.vertices.size() * sizeof(model::MeshVertex) + m.mesh.triangles.size() * sizeof(model::MeshTriangle) +
           m.mesh.vertex_colors.size() * sizeof(std::uint32_t) + (m.cards ? 2 * m.cards->data.size() : 0);
}

GpuAssets::ModelEntry& GpuAssets::entry(const CpuModel& m) {
    if (const auto it = models_.find(&m); it != models_.end()) {
        return it->second;
    }
    ModelEntry e;
    render::RenderMesh mesh = m.render; // materials get renderer texture handles
    bind(mesh, m, &e.textures);
    if (m.cards) {
        auto picture = renderer_.create_texture(*m.cards);
        if (!picture) { // no block compression here
            picture = renderer_.create_texture(render::decode_texture(*m.cards));
        }
        if (picture) { // without its material the renderer leaves the cards out
            e.cards = *picture;
            mesh.materials.push_back(render::card_material(*picture));
        }
    }
    GpuModel& g = e.gpu;
    g.bounds = m.render.bounds;
    if (auto h = renderer_.create_mesh(mesh)) {
        g.mesh = *h;
        if (m.skinned) {
            e.stays = true; // bone palettes are never given back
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
    e.bytes = bytes_of(m);
    bytes_ += e.bytes;
    return models_.emplace(&m, std::move(e)).first->second;
}

const GpuModel& GpuAssets::model(const CpuModel& m) {
    ModelEntry& e = entry(m);
    e.stays = true;
    return e.gpu;
}

const GpuModel& GpuAssets::acquire(const CpuModel& m) {
    ModelEntry& e = entry(m);
    ++e.uses;
    return e.gpu;
}

const GpuModel& GpuAssets::held(const CpuModel& m) {
    const auto it = models_.find(&m);
    return it != models_.end() ? it->second.gpu : model(m);
}

void GpuAssets::release(const CpuModel& m, Freed& freed) {
    const auto it = models_.find(&m);
    if (it == models_.end() || it->second.uses == 0 || --it->second.uses > 0 || it->second.stays) {
        return;
    }
    const ModelEntry& e = it->second;
    if (!e.gpu.placeholder) {
        renderer_.destroy_mesh(e.gpu.mesh);
        freed.meshes.push_back(e.gpu.mesh);
    }
    if (e.cards != render::kNoTexture) {
        renderer_.destroy_texture(e.cards);
    }
    for (const CpuTexture* t : e.textures) {
        const auto at = textures_.find(t);
        if (at == textures_.end() || --at->second.uses > 0 || at->second.stays) {
            continue;
        }
        if (at->second.handle != checker_) {
            renderer_.destroy_texture(at->second.handle);
        }
        bytes_ -= at->second.bytes;
        freed.textures.push_back(t);
        textures_.erase(at);
    }
    bytes_ -= e.bytes;
    freed.models.push_back(&m);
    models_.erase(it);
}

} // namespace oe::assets
