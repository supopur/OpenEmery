#pragma once

#include "oe/model/image.hpp"
#include "oe/ui/modern/kit.hpp"

#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace oe::bugsquasher {

// Fonts and icons for the kit, as pictures for render::draw_ui.
class Assets final : public ui::modern::Assets {
  public:
    const render::UiFont* font(ui::modern::Face face, int pixels) override;
    std::uint32_t icons() override;
    const ui::UiImage* image(const std::string&) override { return nullptr; }

    std::uint32_t add(model::Image picture);
    const std::vector<model::Image>& textures() const { return textures_; }

  private:
    std::vector<model::Image> textures_{model::Image{}}; // 0 is white
    std::map<std::pair<ui::modern::Face, int>, std::unique_ptr<render::UiFont>> fonts_;
    std::uint32_t icons_ = 0;
};

} // namespace oe::bugsquasher
