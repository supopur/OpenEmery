#include "oe/server/mod_config.hpp"

#include "oe/codec/native/mod_config.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <system_error>
#include <utility>

namespace oe::server {
namespace {

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

std::filesystem::path file_of(const std::filesystem::path& dir, const std::string& mod) {
    const std::string name = mod + ".toml";
    return dir / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(name.data()), name.size()));
}

// The file's text; nullopt if there is none or it cannot be read.
std::optional<std::string> read_text(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    constexpr std::size_t kMax = 1024 * 1024;
    std::string out(kMax, '\0');
    in.read(out.data(), static_cast<std::streamsize>(out.size()));
    out.resize(static_cast<std::size_t>(in.gcount()));
    return out;
}

} // namespace

std::vector<model::ConfigSetting> load_mod_config(const vfs::Vfs& vfs, const std::filesystem::path& dir,
                                                  const ConfigLog& log) {
    std::vector<model::ConfigSetting> all;
    model::ConfigSetting parking;
    parking.mod = "OpenEmery";
    parking.title = "OpenEmery";
    parking.key = "oe.park_on_shoulders";
    parking.label = "Park on road shoulders";
    parking.tooltip = "Use the edge of the road when several vehicles share a destination.";
    parking.value.integer = parking.def.integer = 1;
    all.push_back(std::move(parking));
    for (const vfs::LayerFile& layer : vfs.read_layers(codec::native::kModConfigFile)) {
        const std::string where = layer.folder + "/" + std::string(codec::native::kModConfigFile);
        if (!layer.data) {
            log("warning: " + where + ": " + layer.data.error().message);
            continue;
        }
        const std::string_view text(reinterpret_cast<const char*>(layer.data->data()), layer.data->size());
        auto read = codec::native::read_mod_config(text, layer.folder);
        if (!read) {
            log("warning: " + where + " is skipped: " + read.error().message);
            continue;
        }
        for (const std::string& warning : read->warnings) {
            log("warning: " + where + ": " + warning);
        }
        for (model::ConfigSetting& s : read->settings) {
            const auto same = [&](const model::ConfigSetting& o) { return o.key == s.key; };
            if (std::any_of(all.begin(), all.end(), same)) {
                log("warning: " + where + ": " + s.key + " is already declared by another mod");
            } else if (all.size() >= model::kMaxConfigSettings) {
                log("warning: " + where + ": too many settings");
                break;
            } else {
                all.push_back(std::move(s));
            }
        }
    }
    if (dir.empty()) {
        return all;
    }
    std::map<std::string, std::vector<model::ConfigSetting*>> mods;
    for (model::ConfigSetting& s : all) {
        mods[s.mod].push_back(&s);
    }
    for (const auto& [mod, settings] : mods) {
        const std::filesystem::path path = file_of(dir, mod);
        const auto text = read_text(path);
        if (!text) {
            continue;
        }
        const auto applied = codec::native::apply_config_values(*text, settings);
        if (!applied) {
            log("warning: " + utf8(path) + " is skipped: " + applied.error().message);
            continue;
        }
        for (const std::string& warning : *applied) {
            log("warning: " + utf8(path) + ": " + warning);
        }
    }
    return all;
}

void save_mod_config(const std::filesystem::path& dir, const std::vector<model::ConfigSetting>& all,
                     const ConfigLog& log) {
    if (dir.empty()) {
        return;
    }
    std::map<std::string, std::vector<const model::ConfigSetting*>> mods;
    for (const model::ConfigSetting& s : all) {
        mods[s.mod].push_back(&s);
    }
    for (const auto& [mod, settings] : mods) {
        const std::filesystem::path path = file_of(dir, mod);
        const auto old = read_text(path);
        const bool changed = std::any_of(settings.begin(), settings.end(),
                                         [](const model::ConfigSetting* s) { return s->value != s->def; });
        if (!old && !changed) {
            continue;
        }
        const std::string text = codec::native::write_config_values(old.value_or(""), settings);
        if (old && *old == text) {
            continue;
        }
        std::error_code error;
        std::filesystem::create_directories(dir, error);
        // Written beside the file and renamed over it, so a crash leaves the old or the new one.
        std::filesystem::path temporary = path;
        temporary += ".new";
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (out) {
            std::filesystem::rename(temporary, path, error);
        }
        if (!out || error) {
            log("warning: could not save the settings to " + utf8(path));
        }
    }
}

} // namespace oe::server
