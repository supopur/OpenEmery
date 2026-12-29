#include "oe/render/soft_ui.hpp"

#include <doctest/doctest.h>

using namespace oe;

namespace {
std::uint32_t at(const model::Image& image, std::uint32_t x, std::uint32_t y) {
    const auto* p = image.rgba.data() + (y * image.width + x) * 4;
    return static_cast<std::uint32_t>(p[0] | p[1] << 8 | p[2] << 16);
}
model::Image black(std::uint32_t size) {
    model::Image image{size, size, {}};
    image.rgba.assign(std::size_t{size} * size * 4, 0);
    return image;
}
} // namespace

TEST_CASE("soft ui: rectangles, blending and the edge of the picture") {
    const render::UiRect all{0, 0, 8, 8};
    render::UiDrawList list;
    list.quad({2, 2, 6, 6}, {}, 0, 0xff0000ffu, all);   // red
    list.quad({4, 2, 20, 6}, {}, 0, 0x80ff0000u, {-50, -50, 50, 50}); // half blue, past the right edge
    model::Image target = black(8);
    render::draw_ui(list, {}, target);
    CHECK(at(target, 1, 3) == 0);
    CHECK(at(target, 2, 2) == 0x0000ff);
    CHECK(at(target, 6, 1) == 0);
    CHECK((at(target, 7, 5) >> 16) >= 0x7f);
    CHECK((at(target, 7, 5) >> 16) <= 0x81);
    CHECK((at(target, 4, 3) & 0xff) >= 0x7e); // what is left of the red
    CHECK((at(target, 4, 3) & 0xff) <= 0x81);
}

TEST_CASE("soft ui: a picture is drawn upright") {
    model::Image picture{2, 2, {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255}};
    const model::Image textures[] = {{}, picture};
    render::UiDrawList list;
    list.quad({0, 0, 8, 8}, {0, 0, 1, 1}, 1, 0xffffffffu, {0, 0, 8, 8});
    list.quad({0, 0, 8, 8}, {0, 0, 1, 1}, 9, 0x00ffffffu, {0, 0, 8, 8}); // no such picture, invisible
    model::Image target = black(8);
    render::draw_ui(list, textures, target);
    CHECK(at(target, 0, 0) == 0x0000ff);
    CHECK(at(target, 7, 0) == 0x00ff00);
    CHECK(at(target, 0, 7) == 0xff0000);
    CHECK(at(target, 7, 7) == 0xffffff);
}
