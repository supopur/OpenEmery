#include "look_view.hpp"


#include "oe/codec/image/image.hpp"
#include "oe/codec/native/look.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/frame.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>

namespace oe::viewer {

namespace {

double now_seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// "mod:Maps/freeplay.e4m" -> "Maps/freeplay.look.toml".
std::string map_look_of(std::string path) {
    if (path.empty()) return {};
    if (const auto colon = path.find(':'); colon != std::string::npos && colon > 1) {
        path.erase(0, colon + 1);
    }
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.rfind('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        path.erase(dot);
    }
    return path + ".look.toml";
}

constexpr std::size_t kMaxLutSide = 64;

} // namespace

void LookView::load(AssetLoader& loader, drivers::Renderer& renderer, const std::string& map_path) {
    loader_ = &loader;
    renderer_ = &renderer;
    map_look_ = map_look_of(map_path);
    reload();
}

void LookView::set_extra_file(std::filesystem::path file) {
    extra_ = std::move(file);
    if (loader_) reload();
}

void LookView::reload() {
    luts_.clear(); // their textures stay with the renderer until it goes
    skies_.clear();
    compose(read_sources());
}

std::vector<LookView::Source> LookView::read_sources() {
    checked_ = now_seconds();
    std::vector<Source> sources;
    sources.push_back({"OpenEmery sky (built in)", std::string(codec::native::built_in_sky_text())});
    if (enabled_)
        sources.push_back({"OpenEmery (built in)", std::string(codec::native::built_in_look_text())});
    const auto layers = [&](std::string_view path) {
        for (const vfs::LayerFile& layer : loader_->vfs().read_layers(path)) {
            if (!layer.data) continue;
            Source s{layer.folder + "/" + std::string(path),
                     std::string(reinterpret_cast<const char*>(layer.data->data()), layer.data->size())};
            if (s.text != codec::native::built_in_look_text()) { // the engine's data folder
                sources.push_back(std::move(s));
            }
        }
    };
    if (enabled_) {
        layers(codec::native::kLookFile);
        if (!map_look_.empty())
            layers(map_look_);
    }
    if (!preset_.empty())
        sources.push_back({"Colour preset", std::string(preset_)});
    if (enabled_ && !extra_.empty()) {
        std::ifstream in(extra_, std::ios::binary);
        if (in) {
            const auto name = extra_.u8string();
            sources.push_back({std::string(name.begin(), name.end()),
                               std::string(std::istreambuf_iterator<char>(in), {})});
        }
    }
    return sources;
}

void LookView::compose(std::vector<Source> sources) {
    sources_ = std::move(sources);
    classic_ = {};
    photographic_ = {};
    files_.clear();
    warnings_.clear();
    for (const Source& source : sources_) {
        const auto file = codec::native::read_look(source.text);
        if (!file) {
            warnings_.push_back(source.name + " is skipped: " + file.error().message);
            continue;
        }
        files_.push_back(source.name);
        for (const std::string& w : file->warnings) {
            warnings_.push_back(source.name + ": " + w);
        }
        using codec::native::LookStyle;
        if (file->style != LookStyle::Photographic) codec::native::apply_look_layer(file->look, classic_);
        if (file->style != LookStyle::Classic) codec::native::apply_look_layer(file->look, photographic_);
    }
    for (const std::string& w : warnings_) {
        loader_->warn(w);
    }
}

std::uint32_t LookView::lut_texture(std::string_view path) {
    if (path.empty() || !renderer_) return 0xffffffff;
    for (const Lut& l : luts_) {
        if (l.path == path) return l.texture;
    }
    Lut lut{std::string(path)};
    const auto bytes = loader_->vfs().read(path);
    if (bytes) {
        const auto image = codec::image::read_image(*bytes);
        if (image && image->height >= 2 && image->height <= kMaxLutSide &&
            image->width == image->height * image->height) {
            if (const auto texture = renderer_->create_texture(*image, false)) {
                lut.texture = *texture;
            }
        }
    }
    if (lut.texture == 0xffffffff) {
        const std::string text = "lookup table " + lut.path + " is not a readable N*N x N strip image";
        loader_->warn(text);
        warnings_.push_back(text);
    }
    luts_.push_back(lut);
    return lut.texture;
}

const render::SkyImage* LookView::sky_image(std::string_view path) {
    if (path.empty() || !renderer_)
        return nullptr;
    for (const Sky& s : skies_) {
        if (s.path == path)
            return &s.image;
    }
    // Pictures come from mods: their size is looked at before they are decoded.
    constexpr std::uint32_t kMaxWidth = 4096;
    Sky sky{std::string(path), {}};
    if (const auto bytes = loader_->vfs().read(path)) {
        const auto size = codec::image::image_size(*bytes);
        if (size && size->width <= kMaxWidth && size->height <= kMaxWidth / 2) {
            if (const auto picture = codec::image::read_float_image(*bytes)) {
                const auto stored = render::encode_sky_image(*picture, sky.image.mean);
                if (stored.width > 0) {
                    if (const auto texture = renderer_->create_texture(stored, false)) {
                        sky.image.texture = *texture;
                    }
                }
            }
        }
    }
    if (sky.image.texture == 0xffffffff) {
        const std::string text =
            "sky picture " + sky.path + " is not a readable panorama of at most 4096 x 2048";
        loader_->warn(text);
        warnings_.push_back(text);
    }
    skies_.push_back(std::move(sky));
    return &skies_.back().image;
}

void LookView::apply(render::FrameParams& frame, render::LookMoment moment, bool photographic, bool enabled,
                     std::string_view preset, render::SkyQuality sky, const model::DayCycle& cycle) {
    frame.look = {};
    if (!loader_) return;
    const std::string_view text = codec::native::look_preset_text(preset);
    if (text != preset_ || enabled != enabled_) {
        preset_ = text;
        enabled_ = enabled;
        reload();
    }
    if (!enabled)
        moment.overrides = {}; // scripts change nothing for a player who turned looks off
    if (now_seconds() - checked_ > 1.0) {
        auto sources = read_sources();
        if (sources != sources_) {
            luts_.clear();
            skies_.clear();
            compose(std::move(sources));
        }
    }
    const model::Look& look = photographic ? photographic_ : classic_;
    current_ = edit ? *edit : render::evaluate_look(look, moment);
    if (enabled || !preset_.empty())
        apply_look(frame, look, moment.seconds);

    if (sky == render::SkyQuality::Off)
        return;
    // Every picture the files name is loaded at once, so that none stalls the game at dusk or in rain.
    skies_.reserve(look.sky_images.size() + model::kLookWeathers);
    for (const model::LookLut& image : look.sky_images)
        sky_image(image.path);
    for (const auto& image : look.weather_sky_images) {
        if (image)
            sky_image(*image);
    }
    const render::SkyImageMix images = render::sky_images_at(look, moment);
    current_sky_ = std::string(images.t < 0.5f ? images.from : images.to);
    render::SkyInput input;
    input.seconds = moment.seconds;
    input.cycle = cycle;
    input.quality = sky;
    input.image_from = sky_image(images.from);
    input.image_to = sky_image(images.to);
    input.image_mix = images.t;
    render::apply_sky(current_, frame, input, sky_cache_);
}

void LookView::apply_look(render::FrameParams& frame, const model::Look& look, double seconds) {
    const render::LookLutMix lut = render::lut_at(look, seconds);
    current_lut_ = std::string(lut.t < 0.5f ? lut.from : lut.to);
    render::apply_look(current_, frame);
    if (look.luts.empty()) return;
    // A lookup table without grading values still shows: the block's defaults change nothing.
    if (!frame.look.enabled) {
        model::LookValues with = current_;
        with.at(model::LookParam::LutStrength) = {0.999999f, 0.999999f, 0.999999f};
        render::apply_look(with, frame);
    }
    const std::uint32_t from = lut_texture(lut.from), to = lut_texture(lut.to);
    if (from == 0xffffffff && to == 0xffffffff) return;
    frame.look.lut_from = from != 0xffffffff ? from : to;
    frame.look.lut_to = to != 0xffffffff ? to : from;
    frame.look.block[5][3] = current_.number(model::LookParam::LutStrength);
    frame.look.block[7][3] = lut.t;
}

} // namespace oe::viewer
