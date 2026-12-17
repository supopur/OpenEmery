#include "oe/audio/thunder.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace oe::audio {

ThunderSoundSet load_thunder_sounds(const vfs::Vfs& game, SoundLibrary& game_library,
                                    const vfs::Vfs* engine_assets, SoundLibrary* engine_library,
                                    const SoundLibrary::Log& log) {
    ThunderSoundSet set;
    // The file as the engine names it (.ogg), or the same name as .wav: a mod may bring either.
    const auto find = [](const vfs::Vfs& vfs, SoundLibrary& library, const std::string& ogg) {
        std::shared_ptr<const model::SoundClip> clip;
        if (vfs.exists(ogg)) {
            clip = library.clip(ogg); // a broken file is logged by the library
        }
        const std::string wav = ogg.substr(0, ogg.size() - 4) + ".wav";
        if (!clip && vfs.exists(wav)) {
            clip = library.clip(wav);
        }
        return clip;
    };
    for (std::size_t i = 0; i < kThunderPaths.size(); ++i) {
        const std::string path(kThunderPaths[i]);
        auto clip = find(game, game_library, path);
        if (!clip && engine_assets && engine_library) {
            clip = find(*engine_assets, *engine_library, path);
        }
        if (clip) {
            (i < kThunderNear ? set.close : set.distant).push_back(std::move(clip));
        }
    }
    if (set.empty()) {
        const std::string message = "audio: no thunder recordings found at " + std::string(kThunderPaths[0]) +
                                    " and its siblings (engine data folder not found?): thunder is silent";
        if (log) {
            log(message);
        } else {
            std::fprintf(stderr, "%s\n", message.c_str());
        }
    }
    return set;
}

ThunderSounds::ThunderSounds(Engine& engine, ThunderSoundSet sounds, ThunderSettings settings)
    : engine_(engine), sounds_(std::move(sounds)), settings_(settings) {}

void ThunderSounds::strike(Vec3 position, float distance, float loudness, std::uint32_t seed, float delay) {
    ++stats_.strikes;
    const bool is_close = distance < settings_.near_distance;
    // A mod may bring only one kind: use the other one rather than nothing.
    const auto& list = (is_close ? !sounds_.close.empty() : sounds_.distant.empty()) ? sounds_.close : sounds_.distant;
    if (list.empty() || distance >= settings_.attenuation.max_distance) {
        ++stats_.silent;
        return;
    }
    const bool is_close_list = &list == &sounds_.close;
    VoiceParams p;
    p.bus = Bus::Ambience;
    p.positional = true;
    p.position = position;
    p.attenuation = settings_.attenuation;
    p.priority = settings_.priority;
    p.spread = is_close ? 0.2f : 0.7f; // a far rumble comes from all around
    const float jitter = 0.94f + 0.12f * static_cast<float>((seed >> 4) & 0xFFu) / 255.0f;
    p.pitch = jitter * (is_close_list ? 1.0f : settings_.far_pitch);
    p.volume = std::clamp(loudness, 0.2f, 1.0f) * (is_close_list ? 1.0f : settings_.far_volume) * settings_.volume;
    const float wait = std::max(delay, 0.0f) + std::max(distance, 0.0f) / std::max(settings_.speed_of_sound, 1.0f);
    Waiting w{list[pick_index(list.size(), seed)], p, wait};
    if (waiting_.size() >= settings_.max_waiting) {
        // Too many on their way: the one that arrives last gives way.
        auto last = std::max_element(waiting_.begin(), waiting_.end(),
                                     [](const Waiting& a, const Waiting& b) { return a.wait < b.wait; });
        *last = std::move(w);
    } else {
        waiting_.push_back(std::move(w));
    }
}

void ThunderSounds::update(float dt) {
    for (std::size_t i = 0; i < waiting_.size();) {
        waiting_[i].wait -= dt;
        if (waiting_[i].wait <= 0) {
            engine_.play(waiting_[i].clip, waiting_[i].params);
            ++stats_.played;
            waiting_[i] = std::move(waiting_.back());
            waiting_.pop_back();
        } else {
            ++i;
        }
    }
}

} // namespace oe::audio
