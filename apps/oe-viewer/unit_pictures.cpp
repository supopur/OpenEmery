#include "unit_pictures.hpp"

#include "loading_view.hpp"
#include "scene.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/drivers/paths.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <numbers>
#include <optional>
#include <string_view>
#include <unordered_set>

namespace oe::viewer {
namespace {

namespace fs = std::filesystem;

constexpr std::uint32_t kWidth = 1600, kHeight = 1000; // drawn at, then made smaller
constexpr std::uint32_t kVehicle[2] = {640, 400}, kPerson[2] = {320, 268};
constexpr std::size_t kBatch = 16; // units a renderer draws before its memory is given back
constexpr float kPi = std::numbers::pi_v<float>;
using render::operator+, render::operator-, render::operator*;
constexpr std::uint64_t kVersion = 4; // of how they are drawn

fs::path path_of(const std::string& s) {
    return std::u8string(s.begin(), s.end());
}
std::string utf8(const fs::path& p) {
    const auto u = p.u8string();
    return {u.begin(), u.end()};
}

struct Hash {
    std::uint64_t value = 14695981039346656037u + kVersion;
    template <typename Range> Hash& add(const Range& bytes) {
        for (const auto byte : bytes) {
            value = (value ^ static_cast<std::uint8_t>(byte)) * 1099511628211u;
        }
        return *this;
    }
    std::string text() const {
        char out[24];
        std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(value));
        return out;
    }
};

// Named by what is in the prototype, so that an edited one gets a new picture.
std::string kept_name(const AssetLoader& loader, const std::string& prototype) {
    Hash hash;
    hash.add(model::unit_prototype_key(prototype));
    if (const auto data = loader.read(prototype)) {
        hash.add(*data);
    }
    return hash.text() + ".png";
}

struct Pixel {
    float r = 0, g = 0, b = 0, a = 0; // colour times opacity
};

// The unit cut out: how much of the background shows through is what differs between the same picture on
// black and on white.
std::vector<Pixel> cut_out(const model::Image& black, const model::Image& white) {
    std::vector<Pixel> out(std::size_t{black.width} * black.height);
    const auto at = [](const model::Image& i, std::size_t p, std::size_t c) { return static_cast<float>(i.rgba[p * 4 + c]); };
    float range = 0;
    for (std::size_t c = 0; c < 3; ++c) {
        range += at(white, 0, c) - at(black, 0, c);
    }
    range = std::max(range, 1.0f);
    for (std::size_t p = 0; p < out.size(); ++p) {
        float through = 0;
        for (std::size_t c = 0; c < 3; ++c) {
            through += at(white, p, c) - at(black, p, c);
        }
        through = std::clamp(through / range, 0.0f, 1.0f);
        const auto colour = [&](std::size_t c) { return std::max(0.0f, at(black, p, c) - through * at(black, 0, c)); };
        out[p] = {colour(0), colour(1), colour(2), 1 - through};
    }
    return out;
}

struct Box {
    std::uint32_t left = kWidth, top = kHeight, right = 0, bottom = 0;
    float width() const { return static_cast<float>(right - left); }
    float height() const { return static_cast<float>(bottom - top); }
};

std::optional<Box> covered(const std::vector<Pixel>& pixels) {
    Box box;
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (pixels[std::size_t{y} * kWidth + x].a > 0.05f) {
                box.left = std::min(box.left, x);
                box.right = std::max(box.right, x + 1);
                box.top = std::min(box.top, y);
                box.bottom = std::max(box.bottom, y + 1);
            }
        }
    }
    return box.right > box.left ? std::optional(box) : std::nullopt;
}

// `size` pixels of the drawing around x, y (its middle), `scale` drawn pixels to one.
model::Image shrink(const std::vector<Pixel>& from, float x, float y, float scale, const std::uint32_t (&size)[2]) {
    model::Image out;
    out.width = size[0];
    out.height = size[1];
    out.rgba.resize(std::size_t{size[0]} * size[1] * 4);
    const int steps = std::clamp(static_cast<int>(std::ceil(scale)), 1, 8);
    for (std::uint32_t oy = 0; oy < size[1]; ++oy) {
        for (std::uint32_t ox = 0; ox < size[0]; ++ox) {
            Pixel sum;
            for (int i = 0; i < steps * steps; ++i) {
                const float dx = (static_cast<float>(i % steps) + 0.5f) / static_cast<float>(steps);
                const float dy = (static_cast<float>(i / steps) + 0.5f) / static_cast<float>(steps);
                const float px = x + (static_cast<float>(ox) + dx - static_cast<float>(size[0]) / 2) * scale;
                const float py = y + (static_cast<float>(oy) + dy - static_cast<float>(size[1]) / 2) * scale;
                if (px < 0 || py < 0 || px >= static_cast<float>(kWidth) || py >= static_cast<float>(kHeight)) {
                    continue;
                }
                const Pixel& p = from[static_cast<std::size_t>(py) * kWidth + static_cast<std::size_t>(px)];
                sum.r += p.r;
                sum.g += p.g;
                sum.b += p.b;
                sum.a += p.a;
            }
            const float count = static_cast<float>(steps * steps);
            const auto byte = [](float v) { return static_cast<std::uint8_t>(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
            std::uint8_t* to = &out.rgba[(std::size_t{oy} * size[0] + ox) * 4];
            if (sum.a > 0) {
                to[0] = byte(sum.r / sum.a);
                to[1] = byte(sum.g / sum.a);
                to[2] = byte(sum.b / sum.a);
            }
            to[3] = byte(sum.a / count * 255);
        }
    }
    return out;
}

render::FrameParams studio_frame(const Scene& scene, float aspect) {
    auto p = scene.frame(aspect);
    const Vec3 ahead = scene.camera.forward(), right = scene.camera.right();
    p.light_count = 2;
    p.lights[0].direction = render::normalize(ahead * 0.8f + right * 0.55f + Vec3{0, 0, -0.75f});
    p.lights[0].color = {1.45f, 1.41f, 1.33f};
    p.lights[1].direction = render::normalize(ahead * 0.7f - right * 0.8f + Vec3{0, 0, -0.1f});
    p.lights[1].color = {0.42f, 0.46f, 0.52f};
    p.sky_ambient = {0.5f, 0.53f, 0.58f};
    p.ground_ambient = {0.26f, 0.26f, 0.27f};
    p.fog_start = 1e9f;
    p.fog_end = 2e9f;
    p.bloom = 0;
    return p;
}

Result<model::Image> draw(AssetLoader& loader, GpuAssets& gpu, drivers::Renderer& renderer, const std::string& prototype,
                          bool vehicle) {
    auto shape = loader.prototype(prototype);
    if (shape->status != Prototype::Status::Ok || shape->parts.empty()) {
        return make_error("no model");
    }
    if (vehicle) {
        shape = as_driven(shape);
    } else { // without what scripts put in the hands
        auto body = std::make_shared<Prototype>(*shape);
        body->parts.resize(1);
        shape = std::move(body);
    }
    Scene scene;
    ViewOptions view;
    view.daylight = false;
    view.ground = false;
    view.clip = vehicle ? "" : "idle";
    if (auto loaded = load_prototype_view(loader, gpu, renderer, shape, prototype, view, scene); !loaded) {
        return loaded.error();
    }
    scene.update(renderer, 0);
    const Aabb& b = scene.world_bounds;
    const Vec3 room = b.max - b.min;
    const bool low = room.z < std::max(room.x, room.y) * 0.8f; // a dog, say
    const float radius = std::max(1.0f, render::length(room) * 0.5f);
    scene.camera.pivot = (b.min + b.max) * 0.5f;
    scene.camera.fov = 0.25f; // a long lens: little perspective, as in a catalogue
    scene.camera.look_along(vehicle || low ? -0.62f : -0.5f * kPi + 0.3f, vehicle ? 0.2f : 0.04f); // its front, from its right
    scene.camera.distance = radius / std::sin(0.125f) * 1.05f;

    constexpr float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
    auto p = studio_frame(scene, aspect);
    const render::DrawList& list = scene.visible(aspect);
    p.background = {0, 0, 0};
    const auto black = renderer.draw_to_image(p, list, kWidth, kHeight);
    if (!black) {
        return black.error();
    }
    p.background = {1, 1, 1};
    const auto white = renderer.draw_to_image(p, list, kWidth, kHeight);
    if (!white) {
        return white.error();
    }
    const auto pixels = cut_out(*black, *white);
    const auto box = covered(pixels);
    if (!box) {
        return make_error("nothing to see");
    }
    const float middle = static_cast<float>(box->left + box->right) / 2;
    if (!vehicle && box->height() > box->width() * 1.3f && !low) { // upright: head and chest
        const float tall = box->height() * 0.4f;
        return shrink(pixels, middle, static_cast<float>(box->top) + tall * 0.48f,
                      tall / static_cast<float>(kPerson[1]), kPerson);
    }
    const auto& size = vehicle ? kVehicle : kPerson;
    const float scale = std::max(box->width() / (static_cast<float>(size[0]) * 0.97f),
                                 box->height() / (static_cast<float>(size[1]) * 0.97f));
    return shrink(pixels, middle, static_cast<float>(box->top + box->bottom) / 2, scale, size);
}

struct Unit {
    std::string prototype;
    bool vehicle = false;
};

// What the bar can show: the prototypes of the unit files first, then those that share their pictures.
std::vector<Unit> units_of(const AssetLoader& loader, const model::UnitCatalog& catalog) {
    std::vector<Unit> out;
    std::unordered_set<std::string> seen;
    const auto add = [&](const std::string& prototype, bool vehicle) {
        if (!prototype.empty() && seen.insert(model::unit_prototype_key(prototype)).second &&
            loader.vfs().exists(prototype)) {
            out.push_back({prototype, vehicle});
        }
    };
    for (const auto& u : catalog.units) {
        add(u.prototype, u.vehicle);
    }
    std::vector<std::pair<std::string, bool>> others;
    for (const auto& [key, portrait] : catalog.portraits) {
        if (const auto* u = catalog.for_prototype(key)) {
            others.emplace_back(key, u->vehicle);
        }
    }
    std::sort(others.begin(), others.end());
    for (const auto& [key, vehicle] : others) {
        add("mod:" + key, vehicle);
    }
    return out;
}

// A picture of a mod's own: Units/.../<unit>/picture.png, picture_<variant>.png for one look of a person.
std::string own_picture(const AssetLoader& loader, const model::UnitCatalog& catalog, const std::string& prototype) {
    std::string variant;
    const auto* unit = catalog.for_prototype(prototype, &variant);
    if (!unit) {
        return {};
    }
    const std::string base = "mod:" + unit->folder + "/picture";
    if (!variant.empty() && loader.vfs().exists(base + "_" + variant + ".png")) {
        return base + "_" + variant + ".png";
    }
    return loader.vfs().exists(base + ".png") ? base + ".png" : std::string();
}

bool save(const fs::path& file, const Bytes& data) {
    fs::path part = file;
    part += ".part";
    {
        std::ofstream out(part, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!out) {
            return false;
        }
    }
    std::error_code ec;
    fs::rename(part, file, ec);
    return !ec;
}

} // namespace

VehiclePreview::VehiclePreview(AssetLoader& loader, GpuAssets& assets, drivers::Renderer& renderer, bool interactive)
    : loader_(loader), assets_(assets), renderer_(renderer), interactive_(interactive) {}

VehiclePreview::~VehiclePreview() { clear(); }

void VehiclePreview::clear() {
    scene_.reset();
    if (!vehicle_) return;
    GpuAssets::Freed freed;
    for (const auto& part : vehicle_->parts) assets_.release(*part.model, freed);
    // Drop preview-only assets just like the map streamer. Models in the map stay acquired.
    for (const auto* texture : freed.textures) loader_.forget(*texture);
    for (const auto* model : freed.models) loader_.forget(*model);
    if (!freed.models.empty()) loader_.forget(*source_);
    vehicle_.reset();
    loader_.run([last = std::move(source_)] {});
}

std::uint32_t VehiclePreview::draw(const std::string& path, float aspect, double seconds) {
    constexpr auto view = drivers::Renderer::kViews - 1;
    std::shared_ptr<const Prototype> shape;
    if (loading_.valid()) {
        // Only one read in flight. If the player switched again, skip stale results.
        if (loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return 0;
        if (auto loaded = loading_.get(); path == path_) shape = std::move(loaded);
    }
    if (path != path_) {
        clear();
        path_ = path;
        if (path.empty()) return 0;
        if (interactive_) {
            auto result = std::make_shared<std::promise<std::shared_ptr<const Prototype>>>();
            loading_ = result->get_future();
            loader_.run([loader = &loader_, path, result] { result->set_value(loader->prototype(path)); });
            return 0;
        }
        shape = loader_.prototype(path); // single-frame screenshots
    }
    if (shape) {
        if (shape->status != Prototype::Status::Ok || shape->parts.empty()) return 0;
        scene_ = std::make_unique<Scene>();
        source_ = shape;
        vehicle_ = as_driven(shape, &scene_->world_bounds);
        bool missing = false;
        for (const auto& part : vehicle_->parts) {
            if (assets_.acquire(*part.model).placeholder) missing = true;
        }
        if (missing) {
            clear();
            return 0;
        }
        scene_->place(assets_, *vehicle_, Mat4{}, false, nullptr, nullptr, true);
        start_ = seconds;
        last_ = -1;
    }
    if (!scene_) return 0; // keep the portrait on failure, without retrying every frame
    if (aspect == aspect_ && seconds >= last_ && seconds - last_ < 1.0 / 30.0) {
        return drivers::Renderer::view_texture(view);
    }
    aspect_ = aspect;
    last_ = seconds;
    const auto& box = scene_->world_bounds;
    const Vec3 size = box.max - box.min;
    const float diameter = std::hypot(size.x, size.y);
    if (!(diameter > 0 && size.z >= 0 && aspect >= 0.25f && aspect <= 4.f) ||
        !std::isfinite(diameter + size.z)) {
        clear();
        return 0;
    }
    // Fit every heading at one distance so the model never zooms while turning.
    constexpr float pitch = 0.26f;
    auto& camera = scene_->camera;
    camera.pivot = (box.min + box.max) * 0.5f;
    camera.fov = 0.25f;
    camera.look_along(-0.88f + static_cast<float>(seconds - start_) * kPi / 8, pitch);
    const float height = size.z * std::cos(pitch) + diameter * std::sin(pitch);
    camera.distance = std::max(height, diameter / aspect) * 0.53f / std::tan(camera.fov / 2) +
                      render::length(size) * 0.5f;
    auto frame = studio_frame(*scene_, aspect);
    frame.background = {0.016f, 0.054f, 0.085f};
    constexpr std::uint32_t width = 384;
    const auto rows = static_cast<std::uint32_t>(std::round(static_cast<float>(width) / aspect));
    const auto& visible = scene_->visible(aspect);
    if (visible.instances.empty() || !renderer_.draw_to_view(view, frame, visible, width, rows)) {
        clear();
        return 0;
    }
    return drivers::Renderer::view_texture(view);
}

int draw_unit_pictures(const vfs::Vfs& files, const drivers::RendererConfig& config, unsigned threads,
                       const fs::path& folder, bool own) {
    std::error_code ec;
    fs::create_directories(folder, ec);
    std::vector<std::pair<Unit, fs::path>> todo;
    {
        AssetLoader loader(files, 1);
        const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
        const auto catalog = codec::legacy::load_unit_catalog(files.list(), read, nullptr, 0);
        for (auto& unit : units_of(loader, catalog)) {
            const std::string shipped = codec::native::unit_picture_path(unit.prototype);
            if (!own_picture(loader, catalog, unit.prototype).empty() || files.exists(shipped)) {
                continue;
            }
            if (own) {
                const std::string key = model::unit_prototype_key(unit.prototype);
                const std::string native = key.substr(0, key.rfind('.')) + ".oeproto.toml";
                const auto& mod = files.mount(files.mount_count() - 1);
                if (!mod.find(key) && !mod.find(native)) {
                    continue;
                }
            }
            const fs::path file = folder / path_of(own ? shipped.substr(shipped.rfind('/') + 1)
                                                       : kept_name(loader, unit.prototype));
            if (!fs::exists(file, ec)) {
                todo.emplace_back(std::move(unit), file);
            }
        }
    }
    std::size_t failed = 0;
    for (std::size_t at = 0; at < todo.size(); at += kBatch) {
        auto renderer = drivers::Renderer::create(config);
        if (!renderer) {
            std::fprintf(stderr, "cannot start the renderer: %s\n", renderer.error().message.c_str());
            return 1;
        }
        AssetLoader loader(files, threads);
        GpuAssets gpu(**renderer, loader);
        const std::size_t end = std::min(todo.size(), at + kBatch);
        for (std::size_t i = at; i < end; ++i) {
            loader.request(todo[i].first.prototype); // read ahead
        }
        for (std::size_t i = at; i < end; ++i) {
            const auto& [unit, file] = todo[i];
            const auto image = draw(loader, gpu, **renderer, unit.prototype, unit.vehicle);
            const auto png = image ? codec::image::write_png(*image) : Result<Bytes>(image.error());
            if (!png) {
                std::fprintf(stderr, "no picture of %s: %s\n", unit.prototype.c_str(), png.error().message.c_str());
                ++failed;
            }
            // An empty file: not to be tried again. A bake ships none.
            if ((png || !own) && !save(file, png ? *png : Bytes{})) {
                std::fprintf(stderr, "cannot write %s\n", utf8(file).c_str());
                return 1;
            }
        }
    }
    std::fprintf(stderr, "unit pictures: %zu drawn, %zu without a model\n", todo.size() - failed, failed);
    return 0;
}

UnitPictures::UnitPictures(AssetLoader& loader, const model::UnitCatalog& catalog,
                           const std::vector<std::string>& folders, std::string program)
    : loader_(loader), catalog_(catalog), folders_(folders), program_(std::move(program)) {
    if (const auto preferences = drivers::preferences_folder("oe-game")) {
        Hash hash;
        for (const auto& folder : folders_) {
            hash.add(folder).add(std::string_view("|"));
        }
        folder_ = path_of(*preferences) / "units" / hash.text();
    }
}

std::string UnitPictures::look(const std::string& prototype) const {
    if (auto own = own_picture(loader_, catalog_, prototype); !own.empty()) {
        return own;
    }
    if (auto shipped = "mod:" + codec::native::unit_picture_path(prototype); loader_.vfs().exists(shipped)) {
        return shipped;
    }
    const std::string name = kept_name(loader_, prototype);
    std::error_code ec;
    return !folder_.empty() && fs::file_size(folder_ / name, ec) > 0 && !ec ? "unit:" + name : std::string();
}

const std::string& UnitPictures::find(const std::string& prototype) {
    const auto [it, fresh] = found_.try_emplace(prototype);
    if (fresh) {
        it->second = look(prototype);
        if (it->second.empty()) {
            missing_.push_back(prototype);
        }
    }
    return it->second;
}

bool UnitPictures::update(double now) {
    if (missing_.empty() || now < next_) {
        return false;
    }
    next_ = now + 1;
    if (!started_) {
        started_ = true;
        if (!program_.empty() && !folder_.empty()) {
            std::vector<std::string> args{program_};
            if (utf8(path_of(program_).stem()) != "oe-viewer") {
                args.emplace_back("--render"); // oe-game as oe-viewer
            }
            args.insert(args.end(), {"--unit-pictures", utf8(folder_)});
            args.insert(args.end(), folders_.begin(), folders_.end());
            if (auto helper = drivers::BackgroundProcess::start(args)) {
                helper_ = std::move(*helper);
            } else {
                std::fprintf(stderr, "no unit pictures: %s\n", helper.error().message.c_str());
            }
        }
    }
    if (!helper_) {
        return false;
    }
    const bool over = helper_->exit_code().has_value();
    bool arrived = false;
    std::erase_if(missing_, [&](const std::string& prototype) {
        std::string path = look(prototype);
        const bool there = !path.empty();
        if (there) {
            found_[prototype] = std::move(path);
            arrived = true;
        }
        return there || over; // those that are not there now have no model
    });
    if (over) {
        helper_.reset();
    }
    return arrived;
}

} // namespace oe::viewer
