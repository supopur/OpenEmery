#pragma once
// The HTML pages of mods in the viewer (`OEUI::Document`): gives oe::webui the files, the GPU and the
// input, and sends what the pages ask for to the server. Nothing is set up until a page is opened.

#include "assets.hpp"
#include "game_link.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/render/ui.hpp"
#include "oe/webui/page_host.hpp"

#include <memory>
#include <string>
#include <vector>

namespace oe::viewer {

class PageView {
  public:
    PageView(AssetLoader& loader, drivers::Renderer& renderer) : loader_(loader), renderer_(renderer) {}

    // `enabled`: nothing above the pages has the pointer or the keyboard. `scale`: screen pixels per CSS
    // pixel. `keys`: actions of OEInput pressed since the last frame.
    void frame(const std::shared_ptr<const model::ScriptUiView>& view, const drivers::InputFrame& input, bool enabled,
               float width, float height, float scale, std::vector<std::string> keys, GameLink* game);
    ~PageView(); // OE_VIEWER_VERBOSE=1: says what the pages cost
    void draw(render::UiDrawList& list);
    bool captures_mouse() const { return host_ && host_->captures_mouse(); }
    bool text_focused() const { return host_ && host_->text_focused(); }

  private:
    void open();

    AssetLoader& loader_;
    drivers::Renderer& renderer_;
    std::unique_ptr<webui::PageHost> host_;
    std::vector<webui::PageAction> actions_;
    std::vector<float> script_ms_, layout_ms_, draw_ms_; // per frame, only when verbose
    std::size_t script_bytes_ = 0;
};

} // namespace oe::viewer
