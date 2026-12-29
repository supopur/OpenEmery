#include "engine_data.hpp"

#include "oe/drivers/paths.hpp"

#include <cstdlib>
#include <string>

namespace oe::viewer {
namespace {

std::filesystem::path to_path(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

} // namespace

std::filesystem::path engine_data_dir() {
    std::error_code ec;
    if (const char* env = std::getenv("OE_ENGINE_DATA"); env && *env) {
        const std::filesystem::path dir = to_path(env);
        return std::filesystem::is_directory(dir, ec) ? dir : std::filesystem::path{};
    }
    if (const std::string base = oe::drivers::base_path(); !base.empty()) {
        const std::filesystem::path installed = to_path(base) / "engine";
        if (std::filesystem::is_directory(installed, ec)) return installed;
    }
#ifdef OE_ENGINE_DATA_DIR
    if (const std::filesystem::path source = to_path(OE_ENGINE_DATA_DIR);
        std::filesystem::is_directory(source, ec)) {
        return source;
    }
#endif
    return {};
}

} // namespace oe::viewer
