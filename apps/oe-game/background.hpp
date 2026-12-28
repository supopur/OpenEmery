#pragma once

#include "game.hpp"
#include "oe/codec/video/mpeg_player.hpp"
#include "oe/drivers/audio_device.hpp"

#include <cstdint>
#include <memory>

namespace oe::game {

// The menus' music, the original's background movie (--legacy-ui) and the briefing films. It draws
// nothing: texture() is the picture to show.
class Background {
    Game& game_;
    drivers::Renderer& gpu_;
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
    Background(Game& game, drivers::Renderer& gpu) : game_(game), gpu_(gpu) {}
    ~Background();
    void stop_video();
    // Once a frame outside films, before anything draws texture(). `movie`: the video that runs behind
    // the menu, over and over; empty: none. `now` in seconds.
    void update(double now, const std::string& movie);
    bool shows_movie() const { return texture_ != 0 && film_.empty() && !movie_.empty(); }
    bool movie_failed() const; // the video cannot be shown
    // Once a frame instead of update() until it returns true: the film is over or cannot be shown.
    bool film(const std::string& path, double now);
    std::uint32_t texture() const { return texture_; } // a stream texture; 0: no picture yet
    float width() const { return video_ ? static_cast<float>(video_->width()) : 1; }
    float height() const { return video_ ? static_cast<float>(video_->height()) : 1; }

  private:
    std::string film_, movie_;
    bool stopped_ = false; // the movie's picture is still there
    void end_film();
    void upload(double elapsed);
};

} // namespace oe::game
