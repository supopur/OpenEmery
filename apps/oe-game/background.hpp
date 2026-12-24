#pragma once

#include "game.hpp"
#include "oe/codec/video/mpeg_player.hpp"
#include "oe/drivers/audio_device.hpp"

#include <cstdint>
#include <memory>

namespace oe::game {

// The menu background movie fills the window while the logo overlay and PDA stay in layout coordinates.
class Background {
    Screen& screen_;
    std::unique_ptr<codec::video::MpegPlayer> video_;
    double start_ = 0;
    std::uint64_t frame_ = 0;
    std::uint32_t texture_ = 0;
    // Each engine is declared before its device: the device stops calling it first.
    std::unique_ptr<audio::Engine> music_engine_; // the menu's theme, kept while a film plays
    std::unique_ptr<drivers::AudioDevice> music_device_;
    std::unique_ptr<audio::Engine> film_engine_;
    std::unique_ptr<drivers::AudioDevice> film_device_;
    bool resume_music_ = false; // a film closed the music's device

  public:
    explicit Background(Screen& screen);
    ~Background();
    void stop_video();
    void update();
    // Call once per frame until the clip ends or the player skips it.
    bool film(const std::string& path);

  private:
    std::string film_;
    void end_film();
    void upload(double elapsed);
};

} // namespace oe::game
