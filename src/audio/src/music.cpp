#include "oe/audio/music.hpp"

#include <cmath>

namespace oe::audio {
namespace {

constexpr float kSameLevel = 0.05f;
constexpr float kCutFade = 0.1f;   // seconds, out of a piece that is replaced at once
constexpr float kCrossFade = 1.5f; // seconds, for "fade_sync" (**likely**)

} // namespace

MusicPlayer::MusicPlayer(Engine& engine, Open open, std::vector<model::Soundtrack> soundtracks)
    : engine_(engine), open_(std::move(open)), soundtracks_(std::move(soundtracks)) {}

MusicPlayer::~MusicPlayer() {
    stop(kCutFade);
}

// The piece of this intensity, else the strongest one below it, else the first.
const model::MusicPiece* MusicPlayer::for_level(float level) const {
    if (!track_ || track_->pieces.empty()) {
        return nullptr;
    }
    const model::MusicPiece* best = nullptr;
    for (const auto& p : track_->pieces) {
        if (std::fabs(p.level - level) < kSameLevel) {
            return &p;
        }
        if (p.level < level && (!best || p.level > best->level)) {
            best = &p;
        }
    }
    return best ? best : &track_->pieces.front();
}

const model::MusicPiece* MusicPlayer::by_id(std::string_view id) const {
    for (const auto& p : track_->pieces) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

void MusicPlayer::stop(float fade) {
    engine_.stop(voice_, fade);
    voice_ = {};
}

void MusicPlayer::start(const model::MusicPiece* piece, float at_seconds, float fade_in) {
    if (piece_ && piece_ != piece) {
        previous_ = piece_;
    }
    piece_ = piece;
    voice_ = {};
    played_ = at_seconds;
    pending_ = false;
    if (!piece) {
        return;
    }
    // A file that is missing stays silent until something else is wanted.
    if (auto stream = open_(piece->file)) {
        VoiceParams p;
        p.bus = Bus::Music;
        p.priority = 255;
        p.start_seconds = at_seconds;
        p.fade_in_seconds = fade_in;
        voice_ = engine_.play_stream(std::move(stream), p);
    }
}

void MusicPlayer::update(const model::ScriptAudio& wanted, float dt) {
    played_ += dt;
    if (wanted.soundtrack_started != started_) {
        started_ = wanted.soundtrack_started;
        stop(kCrossFade);
        piece_ = previous_ = nullptr;
        track_ = nullptr;
        for (const auto& t : soundtracks_) {
            if (t.name == wanted.soundtrack) {
                track_ = &t;
            }
        }
        level_ = wanted.music_level;
        start(for_level(level_), 0, 0);
        return;
    }
    if (!track_) {
        level_ = wanted.music_level;
        return;
    }
    if (wanted.music_level != level_) {
        level_ = wanted.music_level;
        const model::MusicPiece* next = for_level(level_);
        if (!piece_) {
            start(next, 0, 0);
        } else if (next != piece_) {
            const model::MusicTransition* how = nullptr;
            for (const auto& t : piece_->transitions) {
                if (std::fabs(t.level - level_) < kSameLevel) {
                    how = &t;
                }
            }
            if (!how) {
                pending_ = true;
            } else if (how->fade_sync) {
                const float at = played_;
                stop(kCrossFade);
                start(next, at, kCrossFade);
            } else {
                stop(kCutFade);
                start(next, 0, 0);
            }
        } else {
            pending_ = false;
        }
        return;
    }
    if (!piece_ || !voice_.valid() || engine_.playing(voice_)) {
        return;
    }
    // The piece has ended.
    const model::MusicPiece* next = nullptr;
    if (pending_) {
        next = for_level(level_);
    } else if (piece_->next == "prev") {
        next = previous_ ? previous_ : for_level(level_);
    } else if (piece_->next == "2loop") {
        next = by_id("2");
    } else if (piece_->next != "stop") {
        next = by_id(piece_->next);
    }
    start(next, 0, 0);
}

} // namespace oe::audio
