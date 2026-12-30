#pragma once
// The parts of a small window drawn without a GPU, in the installer's design.

#include "soft_app/assets.hpp"

#include "oe/drivers/soft_window.hpp"

#include <functional>
#include <string>

namespace oe::soft_app {

inline constexpr int kWidth = 860, kHeight = 504; // layout units, without the title bar

ui::modern::Input input_of(const drivers::SoftInput& in);
model::Image blank(int width, int height);

// Makes the kit's layout units those of this window. `width` and `height` are pixels.
void begin(ui::modern::Kit& kit, Assets& assets, const ui::modern::Input& input, int width, int height, double time);

// Draws the finished page into `picture`, w x h pixels, and shows it.
void show(drivers::SoftWindow& window, const ui::modern::Kit& kit, const Assets& assets, model::Image& picture,
          int width, int height);

// The page as a picture, for checking its look. 0 or an exit code.
int screenshot(const std::string& file, int scale, Assets& assets,
               const std::function<void(ui::modern::Kit&)>& draw);

// Warning tape in two colours, leaning like that of the disk image.
class Tape {
  public:
    explicit Tape(std::uint32_t stripe = ui::modern::color::kSignal,
                  std::uint32_t ground = ui::modern::color::kFront)
        : stripe_(stripe), ground_(ground) {}
    void draw(ui::modern::Kit& kit, Assets& assets, const ui::modern::UiRect& r);

  private:
    std::uint32_t stripe_, ground_;
    std::uint32_t texture_ = 0;
    int width_ = 0;
};

} // namespace oe::soft_app
