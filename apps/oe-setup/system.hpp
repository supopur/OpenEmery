#pragma once
// What the installer's window asks of Windows. Elsewhere there is nothing installed and nothing starts.

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace oe::setup {

// `id` names the installation in the registry and its folder: "OpenEmery", or another for a test beside it.
std::filesystem::path app_folder(const std::string& id);
std::string installed_version(const std::string& id); // empty: not installed

// Where the game may be, the likeliest first.
std::vector<std::filesystem::path> game_candidates(const std::string& id);
bool remember_game(const std::string& id, const std::filesystem::path& game);

// Whether one of OpenEmery's programs in `folder` runs.
bool in_use(const std::filesystem::path& folder);

// Another program, working in the background.
class Job {
  public:
    virtual ~Job() = default;
    virtual std::optional<int> exit_code() = 0; // none while it runs
    static std::unique_ptr<Job> start(const std::filesystem::path& program, const std::vector<std::string>& arguments);
};

} // namespace oe::setup
