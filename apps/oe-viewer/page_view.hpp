#pragma once
// The HTML pages of mods in the viewer (`OEUI::Document`): gives oe::webui the files, the GPU and the
// input, and sends what the pages ask for to the server. Nothing is set up until a page is opened.

#include "assets.hpp"
#include "game_link.hpp"

#include "oe/audio/engine.hpp"
#include "oe/audio/library.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/ui.hpp"
#include "oe/webui/page_host.hpp"

#include <atomic>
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
    // Null: no sound. Lets go of the engine it had.
    void set_audio(audio::Engine* engine);
    bool captures_mouse() const { return host_ && host_->captures_mouse(); }
    bool text_focused() const { return host_ && host_->text_focused(); }

  private:
    // A sound of a page, read by a worker and then played.
    struct Sound {
        struct File {
            std::shared_ptr<const model::SoundClip> clip;
            std::atomic<bool> ready{false};
        };
        std::uint32_t id = 0;
        float volume = 1;
        bool loop = false;
        std::shared_ptr<File> file; // until it plays
        audio::VoiceId voice;
    };

    void open();
    void play(std::uint32_t id, const std::string& path, float volume, bool loop);
    void stop(std::uint32_t id);
    void update_sounds();

    AssetLoader& loader_;
    drivers::Renderer& renderer_;
    std::unique_ptr<webui::PageHost> host_;
    std::vector<webui::PageAction> actions_;
    audio::Engine* audio_ = nullptr;
    std::shared_ptr<audio::SoundLibrary> library_; // shared with the workers
    std::vector<Sound> sounds_;
    std::vector<float> script_ms_, layout_ms_, draw_ms_; // per frame, only when verbose
    std::size_t script_bytes_ = 0, sounds_played_ = 0;
};

} // namespace oe::viewer
