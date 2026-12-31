#include "studio_files.hpp"

#include "oe/drivers/renderer.hpp"
#include "oe/net/protocol.hpp"
#include "oe/studio/file.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace oe::viewer {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view kReplayEnding = ".oereplay";
constexpr std::string_view kFilmEnding = ".oefilm";
constexpr std::size_t kMaxStem = 120; // bytes

fs::path to_path(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string to_utf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

bool refused(char c) {
    constexpr std::string_view kRefused = "<>:\"/\\|?*";
    return static_cast<unsigned char>(c) < 0x20 || kRefused.find(c) != std::string_view::npos;
}

// Device names of Windows, with or without an ending.
bool reserved(const std::string& name) {
    std::string base = name.substr(0, name.find('.'));
    for (char& c : base) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL") {
        return true;
    }
    return base.size() == 4 && (base.starts_with("COM") || base.starts_with("LPT")) && base[3] >= '0' &&
           base[3] <= '9';
}

std::string safe_stem(std::string stem) {
    for (char& c : stem) {
        if (refused(c)) {
            c = '-';
        }
    }
    if (stem.size() > kMaxStem) {
        std::size_t end = kMaxStem;
        while (end > 0 && (static_cast<unsigned char>(stem[end]) & 0xC0) == 0x80) {
            --end; // not inside a character
        }
        stem.erase(end);
    }
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) {
        stem.pop_back();
    }
    stem.erase(0, std::min(stem.find_first_not_of(" ."), stem.size()));
    if (stem.empty()) {
        return "untitled";
    }
    return reserved(stem) ? "_" + stem : stem;
}

std::int64_t modified_seconds(fs::file_time_type time) {
    const auto system = std::chrono::system_clock::now() +
                        std::chrono::duration_cast<std::chrono::system_clock::duration>(
                            time - fs::file_time_type::clock::now());
    return static_cast<std::int64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(system.time_since_epoch()).count());
}

Result<studio::LoadedProject> load_project(const std::string& path) {
    std::ifstream file(to_path(path), std::ios::binary);
    if (!file) {
        return make_error("cannot open " + path);
    }
    // One byte over the limit tells a file that is too large, however large it is.
    std::string text(studio::kMaxProjectBytes + 1, '\0');
    file.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (file.bad()) {
        return make_error("cannot read " + path);
    }
    text.resize(static_cast<std::size_t>(file.gcount()));
    return studio::read_project(text);
}

} // namespace

Result<std::string> replays_folder() {
    return drivers::preferences_folder("replays");
}

Result<std::string> films_folder() {
    return drivers::preferences_folder("films");
}

std::vector<StudioFile> list_studio_files() {
    std::vector<StudioFile> files;
    const auto add = [&files](const Result<std::string>& folder, std::string_view ending) {
        if (!folder) {
            return;
        }
        std::error_code error;
        fs::directory_iterator it(to_path(*folder), error);
        for (; !error && it != fs::directory_iterator(); it.increment(error)) {
            std::error_code ignored;
            if (!it->is_regular_file(ignored) || to_utf8(it->path().extension()) != ending) {
                continue;
            }
            if (auto file = read_studio_file(to_utf8(it->path()))) {
                files.push_back(std::move(file).value());
            }
        }
    };
    add(replays_folder(), kReplayEnding);
    add(films_folder(), kFilmEnding);
    std::sort(files.begin(), files.end(), [](const StudioFile& a, const StudioFile& b) {
        return a.modified != b.modified ? a.modified > b.modified : a.name < b.name;
    });
    return files;
}

Result<StudioFile> read_studio_file(const std::string& path) {
    const fs::path at = to_path(path);
    const std::string ending = to_utf8(at.extension());
    if (ending != kReplayEnding && ending != kFilmEnding) {
        return make_error("not a recording or film");
    }
    std::error_code error;
    const auto size = fs::file_size(at, error);
    if (error) {
        return make_error("cannot read " + path);
    }
    StudioFile file;
    file.path = path;
    file.name = to_utf8(at.stem());
    file.bytes = static_cast<std::uint64_t>(size);
    file.film = ending == kFilmEnding;
    if (const auto time = fs::last_write_time(at, error); !error) {
        file.modified = modified_seconds(time);
    }
    if (file.film) {
        const auto loaded = load_project(path);
        if (!loaded) {
            file.problem = loaded.error().message;
            return file;
        }
        const studio::Project& project = loaded->project;
        file.info.map = project.map;
        for (const std::string& mod : project.mods) {
            file.info.mods.push_back({mod, {}});
        }
        file.info.length = studio::film_duration(project);
    } else {
        auto info = net::read_replay_info(path);
        if (!info) {
            file.problem = info.error().message;
            return file;
        }
        file.info = std::move(info).value();
        if (file.info.protocol != net::kProtocolVersion) {
            file.problem = "another version of the game";
        }
    }
    return file;
}

std::string free_name(const std::string& folder, const std::string& stem, const std::string& ending) {
    const std::string tail = ending.empty() || ending.front() == '.' ? ending : "." + ending;
    const std::string base = safe_stem(stem);
    std::string name = base + tail;
    std::error_code error;
    for (int i = 2; i < 100000 && fs::exists(to_path(folder) / to_path(name), error); ++i) {
        name = base + "_" + std::to_string(i) + tail;
    }
    return name;
}

Result<void> rename_studio_file(const std::string& path, const std::string& name) {
    if (name.empty() || std::any_of(name.begin(), name.end(), refused) || name.front() == '.' ||
        name.back() == '.' || name.back() == ' ' || name.size() > kMaxStem || reserved(name)) {
        return make_error("not a file name");
    }
    const fs::path from = to_path(path);
    fs::path to = from.parent_path() / to_path(name);
    to += from.extension();
    if (to == from) {
        return {};
    }
    std::error_code error;
    // The same file under other capitals, where the file system ignores them, is not taken.
    if (fs::exists(to, error) && !fs::equivalent(from, to, error)) {
        return make_error("name is taken");
    }
    fs::rename(from, to, error);
    if (error) {
        return make_error("cannot rename " + path);
    }
    return {};
}

Result<void> trash_studio_file(const std::string& path) {
    const fs::path from = to_path(path);
    const fs::path bin = from.parent_path() / "deleted";
    std::error_code error;
    if (!fs::is_regular_file(from, error)) {
        return make_error("no such file: " + path);
    }
    fs::create_directories(bin, error);
    if (error) {
        return make_error("cannot make the folder deleted");
    }
    const std::string name =
        free_name(to_utf8(bin), to_utf8(from.stem()), to_utf8(from.extension()));
    fs::rename(from, bin / to_path(name), error);
    if (error) {
        return make_error("cannot move " + path);
    }
    return {};
}

Result<void> write_film(const std::string& path, const studio::Project& project) {
    const std::string text = studio::write_project(project);
    if (text.size() > studio::kMaxProjectBytes) {
        return make_error("film is too large");
    }
    const fs::path name = to_path(path);
    const fs::path temporary = to_path(path + ".tmp");
    std::error_code error;
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        file.close();
        if (!file) {
            fs::remove(temporary, error);
            return make_error("cannot write " + path);
        }
    }
    fs::rename(temporary, name, error);
    if (error) {
        fs::remove(temporary, error);
        return make_error("cannot write " + path);
    }
    return {};
}

Result<studio::Project> read_film(const std::string& path) {
    auto loaded = load_project(path);
    if (!loaded) {
        return loaded.error();
    }
    for (const std::string& warning : loaded->warnings) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), warning.c_str());
    }
    return std::move(loaded->project);
}

} // namespace oe::viewer
