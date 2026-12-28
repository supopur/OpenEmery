#include "oe/drivers/map_picture.hpp"

#include "oe/drivers/background_process.hpp"
#include "oe/drivers/paths.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <random>
#include <thread>

namespace oe::drivers {
namespace {
namespace fs = std::filesystem;

constexpr auto kLongest = std::chrono::minutes(5); // a big mod's city from a slow disk

fs::path path_of(const std::string& s) {
    return std::u8string(s.begin(), s.end());
}
std::string utf8(const fs::path& path) {
    const auto u = path.u8string();
    return {u.begin(), u.end()};
}

} // namespace

std::string find_picture_program() {
    const fs::path here = path_of(base_path());
    for (const char* name : {"oe-game", "oe-viewer"}) {
        // Beside it, in the same app bundle, in a build's folders, in a bundle beside this one.
        for (const fs::path& folder : {here, here / ".." / "MacOS", here / ".." / name,
                                       here / ".." / ".." / ".." / "OpenEmery.app" / "Contents" / "MacOS"}) {
            fs::path file = folder / name;
#ifdef _WIN32
            file += ".exe";
#endif
            std::error_code ec;
            if (fs::is_regular_file(file, ec)) {
                return utf8(file.lexically_normal());
            }
        }
    }
    return {};
}

std::vector<std::string> map_picture_command(const std::string& program,
                                             const std::vector<std::string>& folders,
                                             const model::MapPicture& picture, const std::string& out) {
    std::vector<std::string> args{program};
    if (utf8(path_of(program).stem()) != "oe-viewer") {
        args.emplace_back("--render"); // oe-game as oe-viewer
    }
    const bool top = picture.view == model::MapView::Top;
    args.insert(args.end(), {"--screenshot", out, "--size", top ? "1600x1100" : "1920x1080", "--graphics",
                             "high", "--map-view", top ? "top" : "start"});
    if (picture.view == model::MapView::Night) {
        args.insert(args.end(),
                    {"--time-of-day", "23:30", "--style", "photographic", "--colour", "photoreal"});
    } else {
        args.insert(args.end(), {"--time-of-day", "12:00"});
    }
    args.insert(args.end(), folders.begin(), folders.end());
    args.push_back(picture.map);
    return args;
}

Result<Bytes> draw_map_picture(const std::string& program, const std::vector<std::string>& folders,
                               const model::MapPicture& picture, const std::function<bool()>& keep_going) {
    std::error_code ec;
    const fs::path folder = fs::temp_directory_path(ec);
    if (ec) {
        return make_error("no folder for temporary files");
    }
    std::random_device random;
    char name[48];
    std::snprintf(name, sizeof name, "oe-picture-%08x%08x.png", static_cast<unsigned>(random()),
                  static_cast<unsigned>(random()));
    const fs::path file = folder / name;
    struct Remove {
        const fs::path& file;
        ~Remove() {
            std::error_code ignored;
            fs::remove(file, ignored);
        }
    } remove{file};
    auto process = BackgroundProcess::start(map_picture_command(program, folders, picture, utf8(file)));
    if (!process) {
        return process.error();
    }
    const auto until = std::chrono::steady_clock::now() + kLongest;
    std::optional<int> code = (*process)->exit_code();
    for (; !code; code = (*process)->exit_code()) {
        if (keep_going && !keep_going()) {
            return make_error("stopped");
        }
        if (std::chrono::steady_clock::now() > until) {
            return make_error("took longer than five minutes");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (*code != 0) {
        return make_error("the renderer failed (" + std::to_string(*code) + ")");
    }
    std::ifstream in(file, std::ios::binary);
    Bytes data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (data.empty()) {
        return make_error("the renderer wrote nothing");
    }
    return data;
}

} // namespace oe::drivers
