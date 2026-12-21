#pragma once
// The supervisor window in the viewer (--sim): plays the clips the game asks for
// (sim::MessageKind::Supervisor: free-play events, mission comments, OEUI::ShowSupervisor) in
// ui::SupervisorWindow. A clip's video is decoded off the frame loop (codec::video::MpegPlayer), its
// picture goes to a streamed texture (Renderer::create_stream_texture) and its sound to the audio
// engine's voice bus. A still picture (an OpenEmery extension) shows for its seconds.

#include "assets.hpp"

#include "oe/audio/engine.hpp"
#include "oe/codec/video/mpeg_player.hpp"
#include "oe/drivers/renderer.hpp"
#include "oe/render/ui.hpp"
#include "oe/sim/interface_state.hpp"
#include "oe/ui/hud.hpp"
#include "oe/ui/supervisor.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace oe::viewer {

// One decoder per active material override, independent of HUD visibility.
class ScreenVideo {
  public:
    ScreenVideo(AssetLoader& loader, GpuAssets& assets, drivers::Renderer& renderer)
        : loader_(loader), assets_(assets), renderer_(renderer) {}
    ~ScreenVideo() { stop(); }
    // Returns a completed or failed request once, so the host can clear it.
    std::uint32_t update(const sim::ScreenClip& clip, double now);

  private:
    void stop();
    AssetLoader& loader_;
    GpuAssets& assets_;
    drivers::Renderer& renderer_;
    std::unique_ptr<codec::video::MpegPlayer> player_;
    codec::video::MpegPlayer::Reader read_;
    std::uint32_t request_ = 0, original_ = 0, stream_ = 0;
    std::uint64_t shown_ = ~0ull;
    double start_ = -1;
};

class SupervisorView {
  public:
    // Reads UI/Game/Supervisor/supervisor.xml (a mod's own first); `resources` are the HUD's and must
    // outlive this. Problems go to `warnings`; without the dialog the window stays off.
    SupervisorView(AssetLoader& loader, drivers::Renderer& renderer, ui::UiResources& resources,
                   std::vector<std::string>& warnings);
    ~SupervisorView();
    SupervisorView(const SupervisorView&) = delete;
    SupervisorView& operator=(const SupervisorView&) = delete;

    bool loaded() const { return window_ && !window_->empty(); }
    // The engine to play clips' sound through (null: silent).
    void set_audio(audio::Engine* engine);

    // A clip the game asked for (TextMessage of kind Supervisor).
    void play_movie(const std::string& path);
    bool movie_frame(render::UiDrawList& list, float width, float height, double time);
    void push(const std::string& name, float seconds);
    // Once per frame after the HUD's update: plays, places the window above the HUD's info bar and
    // handles the pointer. `time`: seconds of real time.
    void frame(const ui::HudInput& input, const ui::Hud& hud, float width, float height, double time);
    void draw(render::UiDrawList& list, double time) const;
    bool captures_mouse() const { return window_ && window_->captures_mouse(); }
    // What plays, for the debug overlay and logs: the file, or "".
    const std::string& playing() const { return file_; }

  private:
    class Resources;
    void start(const ui::SupervisorClip& clip);
    void stop();
    // The clip that plays has ended (or never could play).
    bool done() const;
    bool movie_ = false;
    void advance(double dt);
    void show_video();

    AssetLoader& loader_;
    drivers::Renderer& renderer_;
    std::unique_ptr<Resources> resources_;
    std::unique_ptr<ui::SupervisorWindow> window_;
    audio::Engine* audio_ = nullptr;

    // The clip that plays.
    std::string file_;
    std::unique_ptr<codec::video::MpegPlayer> player_;
    audio::VoiceId voice_;
    bool started_ = false;     // the video is ready and its clock runs
    double clock_ = 0;         // seconds since the clip started
    double picture_seconds_ = 0; // a still picture: how long it stays; a video: 0
    std::uint64_t shown_picture_ = ~0ull;
    double last_time_ = -1;

    // The streamed texture the video's pictures go to (remade when a clip's size differs).
    std::uint32_t texture_ = 0, texture_width_ = 0, texture_height_ = 0;
};

} // namespace oe::viewer
