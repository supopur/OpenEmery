#pragma once
// Files the editor wrote into the mod while it runs (materials, their pictures, slot lists): a
// folder is listed once when mounted, so new files would not be found without this. Safe to read
// from the loader's threads while the editor adds files.

#include "oe/editor/file_io.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <filesystem>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <system_error>
#include <utility>

namespace oe::editor_app {

class LiveMount final : public vfs::Mount {
  public:
    // `path`: from the mod's folder; `disk`: the file.
    void add(const std::string& path, std::filesystem::path disk) {
        const std::string key = vfs::fold_case(vfs::parse(path).path);
        const std::unique_lock lock(mutex_);
        files_.try_emplace(key, path, std::move(disk)); // an entry never changes: readers hold on to it
    }

    const std::string* find(std::string_view key) const override {
        const std::shared_lock lock(mutex_);
        const auto at = files_.find(key);
        std::error_code error;
        return at != files_.end() && std::filesystem::exists(at->second.second, error) ? &at->second.first
                                                                                        : nullptr;
    }
    Result<Bytes> read_raw(std::string_view key) const override {
        std::filesystem::path disk;
        {
            const std::shared_lock lock(mutex_);
            const auto at = files_.find(key);
            if (at == files_.end()) {
                return make_error("not found");
            }
            disk = at->second.second;
        }
        return editor::read_file(disk);
    }
    void for_each(const std::function<void(const std::string&)>& fn) const override {
        const std::shared_lock lock(mutex_);
        for (const auto& [key, file] : files_) {
            fn(file.first);
        }
    }

  private:
    mutable std::shared_mutex mutex_;
    std::map<std::string, std::pair<std::string, std::filesystem::path>, std::less<>> files_;
};

} // namespace oe::editor_app
