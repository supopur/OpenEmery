#include "ui_assets.hpp"

#include "engine_data.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/image/truetype.hpp"
#include "oe/drivers/renderer.hpp"

#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>

namespace oe::viewer {

void UiAssets::bind(drivers::Renderer& renderer) {
    fonts_.clear();
    icons_ = 0;
    gpu_ = &renderer;
}

void UiAssets::release() {
    if (!gpu_) {
        return;
    }
    for (const auto& [key, font] : fonts_) {
        if (font.texture) {
            gpu_->destroy_texture(font.texture);
        }
    }
    if (icons_) {
        gpu_->destroy_texture(icons_);
    }
    fonts_.clear();
    icons_ = 0;
    gpu_ = nullptr;
}

const render::UiFont* UiAssets::font(ui::modern::Face face, int pixels) {
    const auto [it, fresh] = fonts_.try_emplace({face, pixels});
    if (!fresh || !gpu_) {
        return it->second.font.get();
    }
    static constexpr const char* kFiles[] = {"SofiaSansSemiCondensed-Regular.ttf",
                                             "SofiaSansSemiCondensed-SemiBold.ttf",
                                             "SofiaSansExtraCondensed-Bold.ttf"};
    static_assert(std::size(kFiles) == static_cast<std::size_t>(ui::modern::Face::Count));
    const auto index = static_cast<std::size_t>(face);
    if (faces_[index].empty()) {
        faces_[index] = engine_file(std::string("OpenEmery/UI/Fonts/") + kFiles[index]);
        if (faces_[index].empty()) {
            std::fprintf(stderr, "Photo mode: font %s is missing from the engine's data folder\n",
                         kFiles[index]);
            return nullptr;
        }
    }
    // Sofia Sans: ascent 0.9, descent 0.3 and capitals 0.655 of the em.
    const auto em = static_cast<float>(pixels);
    codec::image::TrueTypeCells cells;
    cells.height = static_cast<std::uint32_t>(std::ceil(em * 1.2f));
    cells.baseline = std::round(em * 0.9f);
    cells.cap_height = em * 0.655f;
    cells.padding = 2;
    auto baked = codec::image::read_truetype(faces_[index], cells);
    if (!baked || !baked->atlas) {
        return nullptr;
    }
    const auto width = baked->atlas->width, height = baked->atlas->height;
    const auto texture = gpu_->create_texture(*baked->atlas, false);
    if (!texture) {
        return nullptr;
    }
    baked->atlas.reset();
    it->second.texture = *texture;
    it->second.font = std::make_unique<render::UiFont>(std::move(*baked), *texture, width, height);
    return it->second.font.get();
}

std::uint32_t UiAssets::icons() {
    if (!icons_ && gpu_) {
        const auto file = engine_file("OpenEmery/UI/icons.png");
        if (!file.empty()) {
            if (const auto atlas = codec::image::read_image(file)) {
                if (const auto texture = gpu_->create_texture(*atlas, false)) {
                    icons_ = *texture;
                }
            }
        }
    }
    return icons_;
}

const ui::UiImage* UiAssets::image(const std::string&) {
    return nullptr; // photo mode shows no pictures
}

} // namespace oe::viewer
