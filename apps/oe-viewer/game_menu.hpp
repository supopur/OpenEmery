#pragma once
// A front end's menu over the game (oe-game's Esc menu). The viewer opens it, asks for its picture every
// frame and lays that over the HUD. Without one the viewer shows the original's (HudView::exit_panel).

#include "oe/drivers/renderer.hpp"
#include "oe/model/image.hpp"
#include "oe/render/ui.hpp"

#include <cstdint>

namespace oe::viewer {

class GameMenu {
  public:
    enum class Choice : std::uint8_t { None, Continue, Menu, Desktop };
    virtual ~GameMenu() = default;
    virtual void open(drivers::Renderer& renderer, bool network) = 0; // network: the game goes on meanwhile
    virtual Choice frame(const drivers::InputFrame& input, std::uint32_t width, std::uint32_t height) = 0;
    virtual const render::UiDrawList& list() const = 0; // the last frame's
    virtual bool typing() const { return false; }  // a text field has the keyboard
    virtual bool in_page() const { return false; } // Escape goes back in the menu instead of closing it
    // It wants a picture of the game without the menu: the next frame is taken instead of shown. Empty: failed.
    virtual bool wants_picture() const { return false; }
    virtual void take_picture(model::Image picture) { (void)picture; }
    // Gives back what it holds of the renderer. Safe when it is not open.
    virtual void close() = 0;
};

} // namespace oe::viewer
