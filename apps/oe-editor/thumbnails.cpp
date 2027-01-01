#include "thumbnails.hpp"

#include "material_io.hpp"
#include "scene.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/materials/ball.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>

namespace oe::editor_app {
namespace {

constexpr std::size_t kKeptPictures = 1024; // about 64 MB
constexpr std::size_t kLoaderLife = 48;     // prototypes before the loader is replaced
constexpr std::size_t kLoading = 4;         // prototypes asked of the loader at once
constexpr std::uint32_t kDrawSize = 256;    // drawn larger, then scaled down: smooth edges

std::optional<model::Image> texture_picture(const vfs::Vfs& files, const std::string& path) {
    const auto data = files.read(path);
    if (!data) {
        return std::nullopt;
    }
    if (vfs::fold_case(path).ends_with(".exr")) {
        const auto image = materials::read_picture(*data, true, 1024);
        return image ? std::optional(editor::fit_thumbnail(*image)) : std::nullopt;
    }
    if (codec::image::is_dds(*data)) {
        const auto texture = codec::image::read_dds(*data);
        if (!texture) {
            return std::nullopt;
        }
        const auto level = codec::image::decode_level(*texture, editor::kThumbnailSize);
        return level ? std::optional(editor::fit_thumbnail(*level)) : std::nullopt;
    }
    const auto image = codec::image::read_image(*data);
    return image ? std::optional(editor::fit_thumbnail(*image)) : std::nullopt;
}

std::optional<model::Image> material_picture(const vfs::Vfs& files, const std::string& path) {
    const auto material = load_material(files, path);
    if (!material) {
        return std::nullopt;
    }
    auto set = materials::convert(*material, file_reader(files), material_lookup(files), 256, 0, false);
    // A broken set still shows the material's values.
    const materials::TextureSet empty;
    return materials::draw_ball(*material, set ? *set : empty, editor::kThumbnailSize);
}

} // namespace

Thumbnails::Thumbnails(drivers::Renderer& renderer, const vfs::Vfs& files, editor::ThumbnailCache cache)
    : renderer_(renderer), files_(files), cache_(std::move(cache)) {
    thread_ = std::thread([this] { texture_worker(); });
    material_thread_ = std::thread([this] { material_worker(); });
}

Thumbnails::~Thumbnails() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
    material_thread_.join();
    for (const auto& [path, entry] : entries_) {
        if (entry.image) {
            renderer_.destroy_ui_image(entry.image);
        }
    }
}

void Thumbnails::texture_worker() {
    for (;;) {
        std::string path;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !textures_.empty(); });
            if (stop_) {
                return;
            }
            path = std::move(textures_.front());
            textures_.pop_front();
        }
        std::optional<model::Image> image;
        try {
            image = texture_picture(files_, path);
        } catch (const std::exception&) { // out of memory on a broken file
        }
        std::lock_guard lock(mutex_);
        ready_.push_back({std::move(path), std::move(image)});
    }
}

void Thumbnails::material_worker() {
    for (;;) {
        std::string path;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !materials_.empty(); });
            if (stop_) {
                return;
            }
            path = std::move(materials_.front());
            materials_.pop_front();
        }
        std::optional<model::Image> image;
        try {
            image = material_picture(files_, path);
        } catch (const std::exception&) { // out of memory on a huge picture
        }
        std::lock_guard lock(mutex_);
        ready_.push_back({std::move(path), std::move(image)});
    }
}

void Thumbnails::forget(const std::string& path) {
    for (const char* device : {"mod:", "base:"}) {
        const auto it = entries_.find(device + path);
        // One that is being made finishes first; its file's new time makes it again.
        if (it == entries_.end() || it->second.state == State::Working) {
            continue;
        }
        std::error_code error;
        if (!it->second.file.empty()) {
            std::filesystem::remove(it->second.file, error);
        }
        if (it->second.image) {
            renderer_.destroy_ui_image(it->second.image);
        }
        if (it->second.state == State::Wanted) {
            --busy_;
        }
        entries_.erase(it);
    }
}

void Thumbnails::new_frame() {
    ++frame_;
    std::size_t pictures = 0;
    for (const auto& [path, entry] : entries_) {
        pictures += entry.image != 0;
    }
    if (pictures <= kKeptPictures) {
        return;
    }
    // Drop what was not shown lately; it is read from disk if it comes back.
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->second.state == State::Done && it->second.used + 120 < frame_) {
            if (it->second.image) {
                renderer_.destroy_ui_image(it->second.image);
            }
            it = entries_.erase(it);
        } else {
            ++it;
        }
    }
}

std::uint64_t Thumbnails::get(const editor::AssetIndex& index, std::size_t asset) {
    const editor::Asset& a = index.assets()[asset];
    if (a.kind == model::AssetKind::Sound || a.kind == model::AssetKind::Map) {
        return 0;
    }
    const std::string path = (a.mod ? "mod:" : "base:") + a.path;
    auto [it, added] = entries_.try_emplace(path);
    if (!added && a.kind == model::AssetKind::Material && it->second.state == State::Done &&
        it->second.modified != a.modified) {
        if (it->second.image) {
            renderer_.destroy_ui_image(it->second.image);
        }
        it->second = Entry{};
        added = true;
    }
    Entry& entry = it->second;
    if (added) {
        entry.kind = a.kind;
        entry.modified = a.modified;
        entry.file = cache_.file_for(index, asset);
        ++busy_;
        wanted_.push_back(path);
    } else if (entry.state == State::Wanted && entry.used != frame_) {
        wanted_.push_back(path); // asked for again: to the front of the line
    }
    entry.used = frame_;
    return entry.image;
}

void Thumbnails::start(const std::string& path, Entry& entry) {
    if (const auto kept = editor::load_thumbnail(entry.file)) {
        entry.file.clear(); // nothing to store
        finish(path, kept);
        return;
    }
    entry.state = State::Working;
    if (entry.kind == model::AssetKind::Material) {
        {
            std::lock_guard lock(mutex_);
            materials_.push_back(path);
        }
        wake_.notify_all(); // the two threads share it
    } else if (entry.kind == model::AssetKind::Texture) {
        {
            std::lock_guard lock(mutex_);
            textures_.push_back(path);
        }
        wake_.notify_all();
    } else {
        if (!loader_) {
            loader_ = std::make_unique<assets::AssetLoader>(files_, 2);
        }
        loader_->request(path);
    }
}

void Thumbnails::finish(const std::string& path, const std::optional<model::Image>& image) {
    const auto it = entries_.find(path);
    if (it == entries_.end() || it->second.state == State::Done) {
        return;
    }
    Entry& entry = it->second;
    entry.state = State::Done;
    --busy_;
    if (image) {
        editor::store_thumbnail(entry.file, *image);
        if (auto ui = renderer_.create_ui_image(*image)) {
            entry.image = *ui;
        }
    }
}

std::optional<model::Image> Thumbnails::draw(const assets::Prototype& p) {
    if (p.status != assets::Prototype::Status::Ok || p.parts.empty()) {
        return std::nullopt;
    }
    viewer::Scene scene;
    viewer::ViewOptions view;
    view.shadows = render::ShadowQuality::Off;
    view.daylight = false;
    view.sun_azimuth = 250;
    view.sun_elevation = 50;
    scene.apply_view_options(view);
    scene.lighting.background = {0.055f, 0.06f, 0.07f};
    scene.lighting.exposure = 1.7f; // the shaded sides must be readable in a small picture

    std::vector<std::uint32_t> meshes;
    std::unordered_map<const assets::CpuTexture*, std::uint32_t> textures;
    Vec3 low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    // As the object looks when it is first put on a map: no optional children.
    const auto kind = p.movable && !p.vehicle ? model::MapObjectKind::Person : model::MapObjectKind::Object;
    const auto left_off = viewer::children_left_off(p, kind, {});
    for (std::size_t k = 0; k < p.parts.size(); ++k) {
        const assets::PrototypePart& part = p.parts[k];
        if (!part.initially_visible() || (!left_off.empty() && left_off[k]) || !(part.burn_states & 1)) {
            continue;
        }
        const assets::CpuModel& m = *part.model;
        render::RenderMesh mesh = m.render;
        mesh.skinned_vertices.clear(); // the vertices are already in the bind pose
        for (std::size_t i = 0; i < mesh.materials.size(); ++i) {
            const assets::CpuTexture* t = i < m.textures.size() ? m.textures[i].get() : nullptr;
            std::uint32_t handle = render::kNoTexture;
            if (t && t->ok()) {
                const auto [at, added] = textures.try_emplace(t, render::kNoTexture);
                if (added) {
                    const auto all = t->texture();
                    const auto h = all ? renderer_.create_texture(*all) : renderer_.create_texture(t->picture());
                    if (h) {
                        at->second = *h;
                    }
                }
                handle = at->second;
            }
            mesh.materials[i].texture = handle;
            mesh.materials[i].reflective = false;
        }
        const auto id = renderer_.create_mesh(mesh, true); // of its own: freed below
        if (!id) {
            continue;
        }
        meshes.push_back(*id);
        scene.instances.add(*id, part.transform, mesh.bounds, 0, render::Mobility::Static, false);
        const Vec4 sphere = scene.instances.sphere(static_cast<render::InstanceSet::Id>(meshes.size() - 1));
        low = {std::min(low.x, sphere.x - sphere.w), std::min(low.y, sphere.y - sphere.w),
               std::min(low.z, sphere.z - sphere.w)};
        high = {std::max(high.x, sphere.x + sphere.w), std::max(high.y, sphere.y + sphere.w),
                std::max(high.z, sphere.z + sphere.w)};
    }
    std::optional<model::Image> out;
    if (!meshes.empty()) {
        const Vec3 center{(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
        // The spheres of the parts are generous: a little closer than their box would give.
        const float x = high.x - low.x, y = high.y - low.y, z = high.z - low.z;
        scene.camera.look_along(0.61f, 0.35f); // from the front left, a little above
        scene.camera.frame_sphere(center, std::max(0.5f, std::sqrt(x * x + y * y + z * z) / 2 * 0.62f));
        const auto params = scene.frame(1);
        if (auto image = renderer_.draw_to_image(params, scene.visible(1), kDrawSize, kDrawSize)) {
            for (std::size_t i = 3; i < image->rgba.size(); i += 4) {
                image->rgba[i] = 255;
            }
            out = editor::fit_thumbnail(*image);
        }
    }
    for (const std::uint32_t mesh : meshes) {
        renderer_.destroy_mesh(mesh);
    }
    for (const auto& [texture, handle] : textures) {
        if (handle != render::kNoTexture) {
            renderer_.destroy_texture(handle);
        }
    }
    return out;
}

void Thumbnails::update(double budget_ms) {
    const auto from = std::chrono::steady_clock::now();
    const auto spent = [from] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    };
    // Start what was asked for last: that is what is on screen.
    std::size_t loading = loader_ ? loader_->outstanding() : 0;
    while (!wanted_.empty() && spent() < budget_ms) {
        const std::string path = std::move(wanted_.back());
        const auto it = entries_.find(path);
        if (it != entries_.end() && it->second.state == State::Wanted) {
            const bool model = it->second.kind != model::AssetKind::Texture &&
                               it->second.kind != model::AssetKind::Material;
            if (model && (loading >= kLoading || loaded_ >= kLoaderLife)) {
                break;
            }
            wanted_.pop_back();
            start(path, it->second);
            loading += model && it->second.state == State::Working;
            continue;
        }
        wanted_.pop_back();
    }
    // Textures from the worker.
    for (;;) {
        Ready ready;
        {
            std::lock_guard lock(mutex_);
            if (ready_.empty()) {
                break;
            }
            ready = std::move(ready_.front());
            ready_.pop_front();
        }
        finish(ready.path, ready.image);
        if (spent() >= budget_ms) {
            break;
        }
    }
    // Models and prototypes: draw those that have loaded.
    if (loader_) {
        loader_->take_finished(prototypes_);
    }
    while (!prototypes_.empty() && spent() < budget_ms) {
        const auto p = std::move(prototypes_.back());
        prototypes_.pop_back();
        ++loaded_;
        finish(p->path, draw(*p));
    }
    if (loader_ && loaded_ >= kLoaderLife && loader_->outstanding() == 0 && prototypes_.empty()) {
        loader_.reset();
        loaded_ = 0;
    }
}

} // namespace oe::editor_app
