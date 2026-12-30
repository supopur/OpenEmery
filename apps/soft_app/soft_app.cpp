#include "soft_app.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/render/soft_ui.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <utility>

namespace oe::soft_app {

using ui::modern::Input;
using ui::modern::Kit;
using ui::modern::UiRect;

model::Image blank(int width, int height) {
    model::Image image{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), {}};
    image.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 255);
    return image;
}

Input input_of(const drivers::SoftInput& in) {
    using drivers::SoftKey;
    static constexpr std::pair<SoftKey, Input::Key> kKeys[] = {
        {SoftKey::Tab, Input::Next},         {SoftKey::BackTab, Input::Previous}, {SoftKey::Up, Input::Up},
        {SoftKey::Down, Input::Down},        {SoftKey::Left, Input::Left},        {SoftKey::Right, Input::Right},
        {SoftKey::Enter, Input::Enter},      {SoftKey::Space, Input::Space},      {SoftKey::Escape, Input::Escape},
        {SoftKey::Backspace, Input::Backspace}, {SoftKey::Delete, Input::Delete}, {SoftKey::Home, Input::Home},
        {SoftKey::End, Input::End},          {SoftKey::SelectAll, Input::SelectAll}, {SoftKey::Copy, Input::Copy},
        {SoftKey::Cut, Input::Cut},          {SoftKey::Paste, Input::Paste}};
    Input out;
    out.mouse_x = in.mouse_x;
    out.mouse_y = in.mouse_y;
    out.left_down = in.down;
    out.left_pressed = in.pressed;
    out.left_released = in.released;
    out.wheel = in.wheel;
    out.text = in.text;
    for (const SoftKey key : in.keys) {
        for (const auto& [from, to] : kKeys) {
            if (from == key) {
                out.keys[to] = true;
            }
        }
    }
    if (out.keys[Input::Paste]) {
        out.clipboard = drivers::clipboard_text();
    }
    return out;
}

void begin(Kit& kit, Assets& assets, const ui::modern::Input& input, int width, int height, double time) {
    const auto w = static_cast<float>(width), h = static_cast<float>(height);
    // The kit lays out for 1600 x 900 units and more; this window is smaller.
    const float wanted = std::min(w / static_cast<float>(kWidth), h / static_cast<float>(kHeight));
    kit.begin(assets, input, w, h, time, wanted / std::min(w / 1600, h / 900));
}

void show(drivers::SoftWindow& window, const Kit& kit, const Assets& assets, model::Image& picture, int width,
          int height) {
    if (static_cast<int>(picture.width) != width || static_cast<int>(picture.height) != height) {
        picture = blank(width, height);
    }
    render::draw_ui(kit.list(), assets.textures(), picture);
    window.show(picture);
}

int screenshot(const std::string& file, int scale, Assets& assets, const std::function<void(Kit&)>& draw) {
    Kit kit;
    const int w = kWidth * scale, h = kHeight * scale;
    const Input none;
    for (int i = 0; i < 2; ++i) { // the second knows how far things scroll
        begin(kit, assets, none, w, h, 0);
        draw(kit);
        kit.end();
    }
    model::Image picture = blank(w, h);
    render::draw_ui(kit.list(), assets.textures(), picture);
    const auto png = codec::image::write_png(picture);
    if (!png) {
        return 1;
    }
    std::ofstream out(std::filesystem::path(std::u8string(file.begin(), file.end())), std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
    return out ? 0 : 1;
}

void Tape::draw(Kit& kit, Assets& assets, const UiRect& r) {
    const UiRect p = kit.pixels(r);
    const int w = static_cast<int>(p.width()), h = static_cast<int>(p.height());
    if (w <= 0 || h <= 0) {
        return;
    }
    if (texture_ == 0 || width_ != w) {
        model::Image image{static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), {}};
        image.rgba.reserve(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
        const float period = 26 * kit.scale();
        const auto mix = [](std::uint32_t c, int shift) { return static_cast<float>((c >> shift) & 255u); };
        for (int py = 0; py < h; ++py) {
            for (int px = 0; px < w; ++px) {
                const float along = (static_cast<float>(px) + 0.5f) * 0.891f + (static_cast<float>(py) + 0.5f) * 0.454f;
                const float at = std::fmod(along, period);
                // Distance to the nearest edge, positive inside a stripe.
                const float inside = at < period / 2 ? std::min(at, period / 2 - at)
                                                     : -std::min(at - period / 2, period - at);
                const float inked = std::clamp(inside + 0.5f, 0.0f, 1.0f);
                for (const int shift : {0, 8, 16}) {
                    image.rgba.push_back(static_cast<std::uint8_t>(std::lround(
                        mix(ground_, shift) + (mix(stripe_, shift) - mix(ground_, shift)) * inked)));
                }
                image.rgba.push_back(255);
            }
        }
        texture_ = assets.add(std::move(image));
        width_ = w;
    }
    kit.texture(r, texture_);
}

} // namespace oe::soft_app
