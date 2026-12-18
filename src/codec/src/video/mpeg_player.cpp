// A clip decoded ahead on a worker thread (oe/codec/video/mpeg_player.hpp, D-137).
#include "oe/codec/video/mpeg_player.hpp"

#include <algorithm>
#include <utility>

namespace oe::codec::video {

MpegPlayer::MpegPlayer(Reader read, bool with_audio, int ahead) : ahead_(std::max(ahead, 2)) {
    worker_ = std::thread([this, read = std::move(read), with_audio]() mutable { run(std::move(read), with_audio); });
}

MpegPlayer::~MpegPlayer() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::string MpegPlayer::error() const {
    const std::lock_guard lock(mutex_);
    return error_;
}

bool MpegPlayer::open(Reader& read, bool with_audio) {
    auto fail = [this](std::string why) {
        const std::lock_guard lock(mutex_);
        error_ = std::move(why);
        return false;
    };
    Result<Bytes> bytes = read ? read() : Result<Bytes>(make_error("nothing to read"));
    if (!bytes) {
        return fail(bytes.error().message);
    }
    auto data = std::make_shared<const Bytes>(std::move(*bytes));
    auto video = MpegVideo::open(data);
    if (!video) {
        return fail(video.error().message);
    }
    std::unique_ptr<model::SoundStream> audio;
    if (with_audio) {
        if (auto a = open_mpeg_audio(data)) {
            audio = std::move(*a);
        } // a clip without sound plays silent
    }
    const std::size_t bytes_per_picture = (*video)->frame_bytes();
    {
        const std::lock_guard lock(mutex_);
        slots_.resize(static_cast<std::size_t>(ahead_) + 1);
        for (Slot& s : slots_) {
            s.rgba.assign(bytes_per_picture, 0);
        }
        audio_ = std::move(audio);
    }
    width_ = (*video)->width();
    height_ = (*video)->height();
    frame_rate_ = (*video)->frame_rate();
    duration_ = (*video)->duration();
    video_ = std::move(*video);
    state_.store(State::Ready, std::memory_order_release);
    return true;
}

void MpegPlayer::run(Reader read, bool with_audio) {
    if (!open(read, with_audio)) {
        {
            const std::lock_guard lock(mutex_);
            ended_ = true;
        }
        state_.store(State::Failed, std::memory_order_release);
        return;
    }
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock, [this] { return stop_ || produced_ - base_ < slots_.size(); });
        if (stop_) {
            return;
        }
        // Not shown and not waiting to be: the caller reads only base_ .. produced_ - 1.
        Slot& slot = slots_[produced_ % slots_.size()];
        lock.unlock();
        const std::optional<double> when = video_->next(slot.rgba);
        lock.lock();
        if (!when) {
            ended_ = true;
            return;
        }
        slot.time = *when;
        last_time_ = *when;
        ++produced_;
    }
}

std::unique_ptr<model::SoundStream> MpegPlayer::take_audio() {
    if (state() != State::Ready) {
        return nullptr;
    }
    const std::lock_guard lock(mutex_);
    return std::move(audio_);
}

MpegPlayer::Picture MpegPlayer::picture(double seconds) {
    if (state() != State::Ready) {
        return {};
    }
    Picture out;
    bool freed = false;
    {
        const std::lock_guard lock(mutex_);
        const std::size_t n = slots_.size();
        while (base_ + 1 < produced_ && slots_[(base_ + 1) % n].time <= seconds) {
            ++base_;
            freed = true;
        }
        if (base_ >= produced_) {
            return {}; // the first picture is not decoded yet
        }
        out.rgba = slots_[base_ % n].rgba.data();
        out.number = base_;
    }
    if (freed) {
        wake_.notify_one();
    }
    return out;
}

bool MpegPlayer::finished(double seconds) const {
    const State s = state();
    if (s == State::Failed) {
        return true;
    }
    if (s != State::Ready) {
        return false;
    }
    const std::lock_guard lock(mutex_);
    return ended_ && base_ + 1 >= produced_ && seconds >= last_time_ + 1.0 / frame_rate_;
}

} // namespace oe::codec::video
