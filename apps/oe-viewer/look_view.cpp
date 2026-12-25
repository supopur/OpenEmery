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
    compose(read_sources());
}

std::vector<LookView::Source> LookView::read_sources() {
    checked_ = now_seconds();
    std::vector<Source> sources{{"OpenEmery (built in)", std::string(codec::native::built_in_look_text())}};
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
    layers(codec::native::kLookFile);
    if (!map_look_.empty()) layers(map_look_);
    if (!extra_.empty()) {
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

void LookView::apply(render::FrameParams& frame, const render::LookMoment& moment, bool photographic,
                     bool enabled) {
    frame.look = {};
    if (!loader_) return;
    if (now_seconds() - checked_ > 1.0) {
        auto sources = read_sources();
        if (sources != sources_) {
            luts_.clear();
            compose(std::move(sources));
        }
    }
    const model::Look& look = photographic ? photographic_ : classic_;
    current_ = edit ? *edit : render::evaluate_look(look, moment);
    const render::LookLutMix lut = render::lut_at(look, moment.seconds);
    current_lut_ = std::string(lut.t < 0.5f ? lut.from : lut.to);
    if (!enabled) return;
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
