#include "background.hpp"
#include "oe/codec/audio/sound.hpp"

namespace oe::game {

Background::Background(Screen& screen) : screen_(screen) {}

Background::~Background() {
    if (texture_)
        screen_.gpu.destroy_texture(texture_);
}

void Background::stop_video() {
    video_.reset();
}

void Background::update() {
    auto& game = screen_.game;
    if (game.page == Page::Setup) {
        video_.reset(); // Setup may replace the files the worker reads
        return;
    }
    using Player = codec::video::MpegPlayer;
    auto& gpu = screen_.gpu;
    if (!video_) {
        // Read on the player's thread. The menu stops the video before it replaces the files.
        video_ = std::make_unique<Player>(
            [&files = game.files] { return files.read("base:Video/video_background.mpg"); }, false);
        start_ = ImGui::GetTime();
        frame_ = 0;
    }
    if (video_->state() == Player::State::Ready) {
        double elapsed = ImGui::GetTime() - start_;
        auto picture = video_->picture(elapsed);
        if (picture.rgba && frame_ != picture.number + 1) {
            if (!texture_) {
                if (auto t = gpu.create_stream_texture(video_->width(), video_->height()))
                    texture_ = *t;
            }
            if (texture_)
                gpu.update_stream_texture(
                    texture_, {picture.rgba, std::size_t{video_->width()} * video_->height() * 4});
            frame_ = picture.number + 1;
        }
        if (video_->finished(elapsed))
            video_.reset();
    }
    if (texture_)
        ImGui::GetBackgroundDrawList()->AddImage(gpu.stream_ui_image(texture_), {},
                                                 ImGui::GetIO().DisplaySize);
    const auto& prefs = game.prefs;
    if (!engine_ && prefs.audio) {
        engine_ = std::make_unique<audio::Engine>();
        if (auto data = game.files.read("base:Audio/Soundtracks/01_maintheme.ogg")) {
            if (auto stream = codec::audio::open_sound_stream(std::make_shared<Bytes>(std::move(*data)))) {
                audio::VoiceParams params;
                params.loop = true;
                params.bus = audio::Bus::Music;
                engine_->play_stream(std::move(*stream), params);
                auto device = drivers::AudioDevice::open(
                    {}, [this](float* out, std::size_t n) { engine_->render(out, n); });
                if (device)
                    device_ = std::move(*device);
            }
        }
    }
    if (device_) {
        engine_->set_master_volume(
            prefs.audio ? prefs.master * prefs.volume[static_cast<std::size_t>(audio::Bus::Music)] : 0);
        engine_->update();
    }
}

} // namespace oe::game
