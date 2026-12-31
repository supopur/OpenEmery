#pragma once
// The fonts and icons of the native interface (ui::modern::Kit) for what the viewer itself shows.

#include "oe/core/bytes.hpp"
#include "oe/render/ui.hpp"
#include "oe/ui/modern/kit.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>

namespace oe::drivers {
class Renderer;
}

namespace oe::viewer {

class UiAssets final : public ui::modern::Assets {
  public:
    void bind(drivers::Renderer& renderer); // what an older renderer held is forgotten
    void release();                         // gives everything back to the renderer
    const render::UiFont* font(ui::modern::Face face, int pixels) override;
    std::uint32_t icons() override;
    const ui::UiImage* image(const std::string& path) override; // none: null

  private:
    struct Font {
        std::unique_ptr<render::UiFont> font;
        std::uint32_t texture = 0;
    };
    drivers::Renderer* gpu_ = nullptr;
    std::array<Bytes, static_cast<std::size_t>(ui::modern::Face::Count)> faces_;
    std::map<std::pair<ui::modern::Face, int>, Font> fonts_;
    std::uint32_t icons_ = 0;
};

} // namespace oe::viewer
