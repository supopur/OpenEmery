#include "engine_data.hpp"

#include "oe/codec/image/image.hpp"
#include "oe/drivers/paths.hpp"

#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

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

std::vector<std::uint8_t> engine_file(const std::string& path) {
    if (!path.starts_with("OpenEmery/UI/") || path.find("..") != std::string::npos) {
        return {};
    }
    std::ifstream in(engine_data_dir() / to_path(path), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::optional<model::Image> interface_picture(assets::AssetLoader& loader, const std::string& path) {
    if (const auto t = loader.vfs().exists("mod:" + path) ? loader.texture("mod:" + path) : nullptr; t && t->ok()) {
        model::Image image = t->image ? *t->image : t->picture();
        return image.valid() ? std::optional(std::move(image)) : std::nullopt;
    }
    const auto data = engine_file(path);
    if (data.empty()) {
        return std::nullopt;
    }
    auto picture = codec::image::read_image(data);
    return picture ? std::optional(std::move(*picture)) : std::nullopt;
}

} // namespace oe::viewer
