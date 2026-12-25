#include "oe/drivers/mod_session.hpp"

#include "oe/drivers/renderer.hpp"

#include <algorithm>

namespace oe::drivers {
namespace {
constexpr int kSafeFrames = 600; // about ten seconds: a shader that hangs the GPU does it at once
} // namespace

ModShaderSession::ModShaderSession(const std::filesystem::path& folder, bool trust_all)
    : trust_all_(trust_all), guard_(folder.empty() ? folder : folder / "mod-shaders.running") {
    if (!folder.empty()) {
        trust_file_ = folder / "trusted-shader-mods.txt";
        trusted_ = read_trusted_mods(trust_file_);
    }
}

ModShaderSet ModShaderSession::load(const vfs::Vfs& files, bool enabled) {
    const auto found = find_mod_shaders(files);
    mods_.clear();
    for (const auto& m : found) {
        mods_.push_back(m.mod);
    }
    ModShaderSet set;
    set.mods = mods_;
    if (!enabled || found.empty()) {
        guard_.stop();
        running_ = false;
        return set;
    }
    if (!running_ && !trust_all_ && guard_.died_before()) {
        set.messages.push_back({mods_.front(), "",
                                "the last run with mod shaders did not end properly, so they are off. "
                                "Change the trust of a mod or press Retry to use them again",
                                true});
        return set;
    }
    set = select_mod_shaders(found, [this](const std::string& mod) { return trusted(mod); });
    if (!set.stages.empty()) {
        guard_.start();
        running_ = true;
        frames_ = 0;
    } else {
        guard_.stop();
        running_ = false;
    }
    return set;
}

void ModShaderSession::frame() {
    if (running_ && frames_ < kSafeFrames && ++frames_ == kSafeFrames) {
        guard_.stop();
    }
}

bool ModShaderSession::trusted(const std::string& mod) const {
    return trust_all_ || std::find(trusted_.begin(), trusted_.end(), mod) != trusted_.end();
}

void ModShaderSession::set_trusted(const std::string& mod, bool on) {
    std::erase(trusted_, mod);
    if (on) {
        trusted_.push_back(mod);
    }
    if (!trust_file_.empty()) {
        // A list that cannot be written only means the player is asked again.
        (void)write_trusted_mods(trust_file_, trusted_);
    }
    retry();
}

void ModShaderSession::retry() {
    guard_.clear();
}

std::filesystem::path graphics_preferences_folder() {
    const auto folder = preferences_folder("graphics");
    if (!folder) {
        return {};
    }
    return std::filesystem::path(std::u8string(folder->begin(), folder->end()));
}

} // namespace oe::drivers
