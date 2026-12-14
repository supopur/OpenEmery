#include "oe/audio/library.hpp"

#include "oe/codec/audio/sound.hpp"
#include "oe/vfs/path.hpp"

#include <cstdio>

namespace oe::audio {

SoundLibrary::SoundLibrary(const vfs::Vfs& vfs, Log log) : vfs_(vfs), log_(std::move(log)) {}

void SoundLibrary::fail(const std::string& key, std::string_view path, const std::string& why) {
    if (!failed_.insert(key).second) {
        return; // logged already
    }
    std::string message = std::string(path) + ": " + why;
    if (log_) {
        log_(message);
    } else {
        std::fprintf(stderr, "sound: %s\n", message.c_str());
    }
    failures_.push_back(std::move(message));
}

std::shared_ptr<const model::SoundClip> SoundLibrary::clip(std::string_view path) {
    const std::string key = vfs::fold_case(vfs::normalize(path));
    std::lock_guard lock(mutex_);
    if (auto it = clips_.find(key); it != clips_.end()) {
        return it->second;
    }
    if (failed_.contains(key)) {
        return nullptr;
    }
    auto bytes = vfs_.read(path);
    if (!bytes) {
        fail(key, path, bytes.error().message);
        return nullptr;
    }
    auto decoded = codec::audio::read_sound(*bytes);
    if (!decoded) {
        fail(key, path, decoded.error().message);
        return nullptr;
    }
    if (decoded->frames() == 0) {
        fail(key, path, "no samples");
        return nullptr;
    }
    auto clip = std::make_shared<const model::SoundClip>(std::move(*decoded));
    bytes_ += clip->samples.size() * sizeof(std::int16_t);
    clips_.emplace(key, clip);
    return clip;
}

std::unique_ptr<model::SoundStream> SoundLibrary::stream(std::string_view path) {
    const std::string key = vfs::fold_case(vfs::normalize(path));
    {
        std::lock_guard lock(mutex_);
        if (failed_.contains(key)) {
            return nullptr;
        }
    }
    auto bytes = vfs_.read(path);
    std::lock_guard lock(mutex_);
    if (!bytes) {
        fail(key, path, bytes.error().message);
        return nullptr;
    }
    auto stream = codec::audio::open_sound_stream(std::make_shared<const Bytes>(std::move(*bytes)));
    if (!stream) {
        fail(key, path, stream.error().message);
        return nullptr;
    }
    return std::move(*stream);
}

SoundLibrary::Stats SoundLibrary::stats() const {
    std::lock_guard lock(mutex_);
    return {clips_.size(), failed_.size(), bytes_};
}

std::vector<std::string> SoundLibrary::failures() const {
    std::lock_guard lock(mutex_);
    return failures_;
}

} // namespace oe::audio
