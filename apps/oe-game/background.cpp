#include "background.hpp"
#include "oe/codec/audio/sound.hpp"

#include <algorithm>
#include <utility>

namespace oe::game {
namespace {
// The default output device playing `engine`; null if it cannot be opened.
std::unique_ptr<drivers::AudioDevice> open_device(audio::Engine& engine) {
    auto device = drivers::AudioDevice::open(
        {}, [&engine](float* out, std::size_t n) { engine.render(out, n); });
    return device ? std::move(*device) : nullptr;
}
} // namespace

Background::Background(Screen& screen) : screen_(screen) {}

Background::~Background() {
    if (texture_)
        screen_.gpu.destroy_texture(texture_);
}

void Background::stop_video() {
    video_.reset();
}

void Background::end_film() {
    film_device_.reset();
    film_engine_.reset();
    video_.reset();
    if (texture_)
        screen_.gpu.destroy_texture(texture_);
    texture_ = 0;
    frame_ = 0;
    film_.clear();
}

void Background::upload(double elapsed) {
    auto& gpu = screen_.gpu;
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
}

bool Background::film(const std::string& path) {
    using Player = codec::video::MpegPlayer;
    const auto& prefs = screen_.game.prefs;
    if (film_ != path) {
        end_film();
        // The menu's theme waits where it is until the film is over.
        resume_music_ = resume_music_ || music_device_ != nullptr;
        music_device_.reset();
        film_ = path;
        video_ = std::make_unique<Player>(
            [&files = screen_.game.files, path] { return files.read(path); }, prefs.audio);
        start_ = -1;
    }
    const auto size = ImGui::GetIO().DisplaySize;
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled({}, size, IM_COL32_BLACK);
    if (video_->state() == Player::State::Failed)
        return true;
    if (video_->state() == Player::State::Ready) {
        if (start_ < 0) {
            if (auto audio = video_->take_audio()) {
                film_engine_ = std::make_unique<audio::Engine>();
                audio::VoiceParams params;
                params.bus = audio::Bus::Voice;
                film_engine_->set_master_volume(prefs.master *
                                                prefs.volume[static_cast<std::size_t>(params.bus)]);
                film_engine_->play_stream(std::move(audio), params);
                film_device_ = open_device(*film_engine_);
            }
            start_ = ImGui::GetTime();
        }
        if (film_engine_)
            film_engine_->update();
        const double elapsed = ImGui::GetTime() - start_;
        upload(elapsed);
        if (texture_) {
            const float width = static_cast<float>(video_->width());
            const float height = static_cast<float>(video_->height());
            const float scale = std::min(size.x / width, size.y / height);
            const ImVec2 pad{(size.x - width * scale) / 2, (size.y - height * scale) / 2};
            draw->AddImage(screen_.gpu.stream_ui_image(texture_), pad, {size.x - pad.x, size.y - pad.y});
        }
        if (video_->finished(elapsed))
            return true;
    }
    return ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Space, false) ||
           screen_.pda_button("Skip", 844, 618, 100, 30);
}

void Background::update() {
    if (!film_.empty())
        end_film();
    if (std::exchange(resume_music_, false))
        music_device_ = open_device(*music_engine_);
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
        upload(elapsed);
        if (video_->finished(elapsed))
            video_.reset();
    }
    if (texture_)
        ImGui::GetBackgroundDrawList()->AddImage(gpu.stream_ui_image(texture_), {},
                                                 ImGui::GetIO().DisplaySize);
    const auto& prefs = game.prefs;
    if (!music_engine_ && prefs.audio) {
        music_engine_ = std::make_unique<audio::Engine>();
        if (auto data = game.files.read("base:Audio/Soundtracks/01_maintheme.ogg")) {
            if (auto stream = codec::audio::open_sound_stream(std::make_shared<Bytes>(std::move(*data)))) {
                audio::VoiceParams params;
                params.loop = true;
                params.bus = audio::Bus::Music;
                music_engine_->play_stream(std::move(*stream), params);
                music_device_ = open_device(*music_engine_);
            }
        }
    }
    if (music_device_) {
        music_engine_->set_master_volume(
            prefs.audio ? prefs.master * prefs.volume[static_cast<std::size_t>(audio::Bus::Music)] : 0);
        music_engine_->update();
    }
}

} // namespace oe::game
