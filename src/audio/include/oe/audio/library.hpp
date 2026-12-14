#pragma once
// SoundLibrary: decoded sounds by VFS path, each file read and decoded once.
//
// A missing or broken file never stops anything: the library logs it once and
// returns null, and playing null is a silent no-op (Engine::play). Thread-safe.

#include "oe/model/sound.hpp"
#include "oe/vfs/vfs.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace oe::audio {

class SoundLibrary {
public:
    using Log = std::function<void(const std::string&)>;

    // `log` receives one message per file that cannot be used; default: stderr.
    explicit SoundLibrary(const vfs::Vfs& vfs, Log log = {});

    // The sound at `path` (any letter case, '\' or '/', "mod:" allowed), decoded
    // completely and cached. Null if the file is missing or cannot be decoded.
    std::shared_ptr<const model::SoundClip> clip(std::string_view path);

    // A stream that decodes `path` on demand (music); not cached. Null on errors.
    std::unique_ptr<model::SoundStream> stream(std::string_view path);

    struct Stats {
        std::size_t clips = 0;    // decoded and cached
        std::size_t failed = 0;   // files that could not be used
        std::size_t bytes = 0;    // sample memory of the cached clips
    };
    Stats stats() const;
    // "path: reason" for every file that could not be used.
    std::vector<std::string> failures() const;

private:
    void fail(const std::string& key, std::string_view path, const std::string& why);

    const vfs::Vfs& vfs_;
    Log log_;
    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<const model::SoundClip>, std::less<>> clips_;
    std::set<std::string, std::less<>> failed_;
    std::vector<std::string> failures_;
    std::size_t bytes_ = 0;
};

} // namespace oe::audio
