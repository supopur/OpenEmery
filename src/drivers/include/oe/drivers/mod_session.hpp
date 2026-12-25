#pragma once
// What a program keeps about mod shaders between runs, shared by oe-game, oe-viewer and oe-editor:
// which mods the player trusts, and the crash marker (ModShaderGuard).

#include "oe/drivers/mod_shaders.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace oe::drivers {

class ModShaderSession {
  public:
    // `folder`: where the trust list and the marker live; empty: nothing is read or written
    // (screenshots, benchmarks). `trust_all`: the command line's --mod-shaders.
    ModShaderSession(const std::filesystem::path& folder, bool trust_all);

    // The set to render with. `enabled`: the player's "Allow mod shaders".
    ModShaderSet load(const vfs::Vfs& files, bool enabled);
    // Once per presented frame; after enough of them the crash marker is removed.
    void frame();

    bool trusted(const std::string& mod) const;
    void set_trusted(const std::string& mod, bool trusted); // also forgets an earlier crash
    void retry();                                           // forgets an earlier crash
    const std::vector<std::string>& mods() const { return mods_; } // shipping shaders, at the last load

  private:
    std::filesystem::path trust_file_;
    std::vector<std::string> trusted_, mods_;
    bool trust_all_ = false;
    bool running_ = false; // this run has started the guard
    int frames_ = 0;
    ModShaderGuard guard_;
};

// The folder of the per-user graphics files (graphics.toml); empty if there is none.
std::filesystem::path graphics_preferences_folder();

} // namespace oe::drivers
