#pragma once
// The mod the editor works on: its folder, what it says about itself, and the documents open in it.
//
// A mod project has mod.toml (docs/editor-plan.md 3.3). A folder of a legacy mod, without one, can
// be opened to look through it: it is read only, and nothing is ever written into it.

#include "oe/editor/open_document.hpp"
#include "oe/model/asset.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace oe::editor {

inline constexpr const char* kModFile = "mod.toml";
inline constexpr std::int64_t kModSchema = 1;

// Fails on an id that is not letters, digits and '_', or a version that is not 1.2.3.
Result<void> check_mod_info(const model::ModInfo& info);
std::string write_mod_toml(const model::ModInfo& info);
// `schema`: the file's, which may be newer than kModSchema.
Result<model::ModInfo> read_mod_toml(std::string_view text, std::int64_t* schema = nullptr);

// Where the game path `path` ("mod:Prototypes/a.e4p") is in a mod's folder: the folders and files
// that are there keep their names whatever case the path is written in; the rest is as written.
// Empty for a path that names no file.
std::filesystem::path file_in_folder(const std::filesystem::path& folder, std::string_view path);

// "" when the editor may write into the legacy mod folder `folder`, else one line saying why not.
// `listed`: the folders the user allows (Preferences::writable_legacy_mods). `base`: the game's data
// folder as the editor was given it, empty for none. The game's own folder is refused even if listed.
std::string legacy_write_refusal(const std::filesystem::path& folder, const std::filesystem::path& base,
                                 const std::vector<std::string>& listed);

class Project {
  public:
    // Makes the folders, mod.toml and .gitignore in `folder`, which must be new or empty.
    static Result<std::unique_ptr<Project>> create(const std::filesystem::path& folder,
                                                   const model::ModInfo& info);
    // Opens a mod project or a legacy mod folder. `cache_root`: where the caches of a read-only
    // mod go (empty: nowhere).
    static Result<std::unique_ptr<Project>> open(const std::filesystem::path& folder,
                                                 const std::filesystem::path& cache_root);

    const std::filesystem::path& folder() const { return folder_; }
    const model::ModInfo& info() const { return info_; }
    bool legacy() const { return legacy_; }
    bool read_only() const { return read_only_; }
    // Why it is read only, or other things to tell once; "" for nothing.
    const std::string& note() const { return note_; }

    // For recovery, undo and caches: .oe-editor in the project; for a read-only mod a folder of
    // its own under the cache root. May be empty.
    const std::filesystem::path& state_folder() const { return state_; }

    // Opens `relative` (a path inside the project) as `document`, or gives the one already open.
    // Its recovery data is under the project.
    Result<OpenDocument*> open_document(std::unique_ptr<Document> document,
                                        const std::filesystem::path& relative,
                                        OpenDocument::Options options = {});
    const std::vector<std::unique_ptr<OpenDocument>>& documents() const { return documents_; }

  private:
    Project() = default;

    std::filesystem::path folder_, state_;
    model::ModInfo info_;
    bool legacy_ = false, read_only_ = false;
    std::string note_;
    std::vector<std::unique_ptr<OpenDocument>> documents_;
};

} // namespace oe::editor
