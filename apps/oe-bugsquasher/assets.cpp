#include "assets.hpp"

#include "embedded.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/image/truetype.hpp"

#include <cmath>

namespace oe::bugsquasher {

std::uint32_t Assets::add(model::Image picture) {
    textures_.push_back(std::move(picture));
    return static_cast<std::uint32_t>(textures_.size() - 1);
}

const render::UiFont* Assets::font(ui::modern::Face face, int pixels) {
    const auto [it, fresh] = fonts_.try_emplace({face, pixels});
    if (!fresh) {
        return it->second.get();
    }
    // The cells of oe-game's menus (FrontendAssets::font), so that text sits the same.
    const auto em = static_cast<float>(pixels);
    codec::image::TrueTypeCells cells;
    cells.height = static_cast<std::uint32_t>(std::ceil(em * 1.2f));
    cells.baseline = std::round(em * 0.9f);
    cells.cap_height = em * 0.655f;
    cells.padding = 2;
    auto baked = codec::image::read_truetype(kEmbedded[static_cast<std::size_t>(face)], cells);
    if (!baked || !baked->atlas) {
        return nullptr;
    }
    const auto width = baked->atlas->width, height = baked->atlas->height;
    const auto texture = add(std::move(*baked->atlas));
    baked->atlas.reset();
    it->second = std::make_unique<render::UiFont>(std::move(*baked), texture, width, height);
    return it->second.get();
}

std::uint32_t Assets::icons() {
    if (icons_ == 0) {
        if (auto atlas = codec::image::read_image(kEmbedded[3])) {
            icons_ = add(std::move(*atlas));
        }
    }
    return icons_;
}

} // namespace oe::bugsquasher
