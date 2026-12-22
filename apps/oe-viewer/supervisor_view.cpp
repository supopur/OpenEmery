// The supervisor window in the viewer (supervisor_view.hpp).
#include "supervisor_view.hpp"

#include "oe/codec/legacy/ui.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace oe::viewer {
namespace {

// The name under which the window's picture element finds the video's texture.
const std::string kVideoImage = "oe:supervisor-video";
// Language of the clips (US English: the only language of 911: First Responders; a mod's own
// language folder is found too, ui::find_supervisor_file).
constexpr const char* kLanguage = "us";
// A video whose sound or pictures never end stops after its length and this much more.
constexpr double kOvertime = 3;
constexpr double kLongest = 300;

// Reads on the player's thread: a clip is megabytes and must not stall a frame. The loader's VFS
// outlives every player and its reads are const (the asset workers read it too). A looping screen
// keeps the bytes of its first pass: each later player starts after the one before it has read.
codec::video::MpegPlayer::Reader movie_reader(AssetLoader& loader, const std::string& path, bool loop = false) {
    const vfs::Vfs* files = &loader.vfs();
    if (!loop) {
        return [files, path] { return files->read(path); };
    }
    auto kept = std::make_shared<std::optional<Result<Bytes>>>();
    return [files, path, kept]() -> Result<Bytes> {
        if (!*kept) kept->emplace(files->read(path));
        return **kept;
    };
}

} // namespace

void ScreenVideo::stop() {
    player_.reset();
    read_ = {};
    if (stream_) {
        renderer_.destroy_texture(stream_);
        stream_ = 0;
    }
}

std::uint32_t ScreenVideo::update(const sim::ScreenClip& clip, double now) {
    const auto open = [&] {
        start_ = -1;
        shown_ = ~0ull;
        player_ = std::make_unique<codec::video::MpegPlayer>(read_, false);
    };
    if (request_ != clip.request) {
        stop();
        request_ = clip.request;
        const auto texture = loader_.texture(clip.texture);
        if (!texture || !texture->ok()) return request_;
        original_ = assets_.texture(texture.get());
        if (original_ == assets_.checker_texture() || original_ == render::kNoTexture) return request_;
        read_ = movie_reader(loader_, clip.path, clip.loop);
        open();
    }
    using State = codec::video::MpegPlayer::State;
    if (!player_ || player_->state() == State::Opening) return 0;
    if (player_->state() == State::Failed) {
        loader_.warn(clip.path + ": " + player_->error());
        stop();
        return request_;
    }
    if (start_ < 0) start_ = now;
    const double elapsed = now - start_;
    if (player_->finished(elapsed)) {
        if (clip.loop && shown_ != ~0ull) {
            open();
            return 0;
        }
        stop();
        return request_;
    }
    const auto picture = player_->picture(elapsed);
    if (!picture.rgba || picture.number == shown_) return 0;
    const auto w = player_->width(), h = player_->height();
    if (!stream_) {
        auto made = renderer_.create_stream_texture(w, h, true);
        if (!made) {
            stop();
            return request_;
        }
        stream_ = *made;
        renderer_.set_movie_texture(original_, stream_);
    }
    renderer_.update_stream_texture(stream_, {picture.rgba, std::size_t{w} * h * 4});
    shown_ = picture.number;
    return 0;
}

// The HUD's pictures, fonts and texts, plus the video's texture under kVideoImage.
class SupervisorView::Resources final : public ui::UiResources {
  public:
    explicit Resources(ui::UiResources& base) : base_(base) {}
    const ui::UiImage* image(const std::string& path) override {
        if (path == kVideoImage) {
            return video.texture ? &video : nullptr;
        }
        return base_.image(path);
    }
    const render::UiFont* font(const std::string& path) override { return base_.font(path); }
    const model::StringTable& strings() override { return base_.strings(); }

    ui::UiImage video; // texture 0: none yet

  private:
    ui::UiResources& base_;
};

SupervisorView::SupervisorView(AssetLoader& loader, drivers::Renderer& renderer, ui::UiResources& resources,
                               std::vector<std::string>& warnings)
    : loader_(loader), renderer_(renderer), resources_(std::make_unique<Resources>(resources)) {
    const char* path = "mod:UI/Game/Supervisor/supervisor.xml";
    const auto bytes = loader.read(path);
    if (!bytes) {
        warnings.push_back(std::string(path) + ": not found");
        return;
    }
    const codec::legacy::FileReader read = [&loader](const std::string& p) { return loader.read(p); };
    auto dialog = codec::legacy::read_ui_dialog(*bytes, read);
    if (!dialog) {
        warnings.push_back(std::string(path) + ": " + dialog.error().message);
        return;
    }
    for (const auto& w : dialog->warnings) {
        warnings.push_back(std::string(path) + ": " + w);
    }
    window_ = std::make_unique<ui::SupervisorWindow>(std::move(*dialog), *resources_);
}

SupervisorView::~SupervisorView() {
    stop();
    if (texture_) {
        renderer_.destroy_texture(texture_);
    }
}

void SupervisorView::set_audio(audio::Engine* engine) {
    if (audio_ && voice_.valid()) {
        audio_->stop(voice_);
    }
    voice_ = {};
    audio_ = engine;
}

void SupervisorView::push(const std::string& name, float seconds) {
    if (window_) {
        window_->queue().push({name, seconds});
    }
}

bool SupervisorView::done() const {
    if (file_.empty()) {
        return true; // no file: the ticker shows the text alone
    }
    if (picture_seconds_ > 0) {
        return clock_ >= picture_seconds_;
    }
    if (!player_) {
        return true;
    }
    if (player_->state() == codec::video::MpegPlayer::State::Failed) {
        return true;
    }
    if (!started_) {
        return false;
    }
    const double limit = player_->duration() > 0 ? player_->duration() + kOvertime : kLongest;
    if (clock_ > limit) {
        return true;
    }
    const bool sound = audio_ && voice_.valid() && audio_->playing(voice_);
    return player_->finished(clock_) && !sound;
}

void SupervisorView::stop() {
    if (audio_ && voice_.valid()) {
        audio_->stop(voice_, 0.1f);
    }
    voice_ = {};
    player_.reset(); // joins its worker
    file_.clear();
    started_ = false;
    clock_ = 0;
    picture_seconds_ = 0;
    shown_picture_ = ~0ull;
    if (window_) {
        window_->show_picture({}, 0, 0);
    }
}

void SupervisorView::start(const ui::SupervisorClip& clip) {
    const vfs::Vfs* vfs = &loader_.vfs();
    file_ = ui::find_supervisor_file(clip.name, kLanguage, [vfs](const std::string& p) { return vfs->exists(p); });
    if (file_.empty()) {
        return;
    }
    if (ui::is_supervisor_picture(file_)) {
        const ui::UiImage* image = resources_->image(file_);
        if (!image || image->width <= 0 || image->height <= 0) {
            loader_.warn("supervisor: " + file_ + ": cannot be read");
            file_.clear();
            return;
        }
        picture_seconds_ = clip.seconds > 0 ? clip.seconds : 6.0;
        window_->show_picture(file_, image->width, image->height);
        return;
    }
    player_ = std::make_unique<codec::video::MpegPlayer>(movie_reader(loader_, file_), audio_ != nullptr);
}

void SupervisorView::show_video() {
    const std::uint32_t w = player_->width(), h = player_->height();
    if (!texture_ || texture_width_ != w || texture_height_ != h) {
        if (texture_) {
            renderer_.destroy_texture(texture_);
            texture_ = 0;
            resources_->video = {};
        }
        auto made = renderer_.create_stream_texture(w, h);
        if (!made) {
            loader_.warn("supervisor: " + made.error().message);
            return;
        }
        texture_ = *made;
        texture_width_ = w;
        texture_height_ = h;
        resources_->video.texture = texture_;
        resources_->video.width = static_cast<int>(w);
        resources_->video.height = static_cast<int>(h);
        resources_->video.opaque_x1 = static_cast<int>(w);
        resources_->video.opaque_y1 = static_cast<int>(h);
        shown_picture_ = ~0ull;
    }
    const codec::video::MpegPlayer::Picture picture = player_->picture(clock_);
    if (!picture.rgba) {
        return; // its first picture is still being decoded: the background shows
    }
    if (picture.number != shown_picture_) {
        renderer_.update_stream_texture(texture_, std::span<const std::uint8_t>(picture.rgba, std::size_t{w} * h * 4));
        shown_picture_ = picture.number;
    }
    if (!movie_) window_->show_picture(kVideoImage, static_cast<int>(w), static_cast<int>(h));
}

void SupervisorView::play_movie(const std::string& path) {
    stop();
    movie_ = true;
    file_ = path;
    player_ = std::make_unique<codec::video::MpegPlayer>(movie_reader(loader_, path), audio_ != nullptr);
}

bool SupervisorView::movie_frame(render::UiDrawList& list, float width, float height, double time) {
    if (!movie_) return false;
    if (done()) {
        stop();
        movie_ = false;
        return false;
    }
    advance(last_time_ < 0 ? 0.0 : std::clamp(time - last_time_, 0.0, 0.25));
    last_time_ = time;
    const render::UiRect screen{0, 0, width, height};
    list.quad(screen, {}, 0, 0xff000000u, screen);
    if (texture_ && shown_picture_ != ~0ull && texture_width_ && texture_height_) {
        const float w = static_cast<float>(texture_width_), h = static_cast<float>(texture_height_);
        const float scale = std::min(width / w, height / h);
        const float x = (width - w * scale) / 2, y = (height - h * scale) / 2;
        list.quad({x, y, width - x, height - y}, {0, 0, 1, 1}, texture_, 0xffffffffu, screen);
    }
    return true;
}

void SupervisorView::advance(double dt) {
    if (player_) {
        if (!started_ && player_->state() == codec::video::MpegPlayer::State::Ready) {
            // Sound and pictures start together, in this frame.
            started_ = true;
            clock_ = 0;
            if (audio_) {
                if (auto sound = player_->take_audio()) {
                    audio::VoiceParams params;
                    params.bus = audio::Bus::Voice;
                    params.priority = 250; // the dispatcher must not drop out under sirens and fire
                    voice_ = audio_->play_stream(std::move(sound), params);
                }
            }
        } else if (started_) {
            clock_ += dt;
        }
        if (started_) {
            show_video();
        }
    } else if (picture_seconds_ > 0) {
        clock_ += dt;
    }
}

void SupervisorView::frame(const ui::HudInput& input, const ui::Hud& hud, float width, float height, double time) {
    const double dt = last_time_ < 0 ? 0.0 : std::clamp(time - last_time_, 0.0, 0.25);
    last_time_ = time;
    if (!window_ || window_->empty()) {
        return;
    }
    // The clip that plays ends, or a newer one replaces it.
    const bool current = window_->queue().current() != nullptr;
    const bool finished = current && done();
    const std::optional<ui::SupervisorClip> next = window_->next(finished);
    if (finished || next) {
        stop();
    }
    if (next) {
        start(*next);
    }

    advance(dt);

    // Above the info bar at the right edge.
    const render::UiRect info = hud.screen_rect(ui::Hud::Part::Infobar);
    const float bottom = info.empty() ? height : info.y0;
    window_->update(input, hud.scale(), width, bottom);
}

void SupervisorView::draw(render::UiDrawList& list, double time) const {
    if (window_) {
        window_->draw(list, time);
    }
}

} // namespace oe::viewer
