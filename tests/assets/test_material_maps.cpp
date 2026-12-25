#include "oe/assets/assets.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
using namespace oe;
namespace fs = std::filesystem;

void write_picture(const fs::path& path, std::uint32_t width) {
    const model::Image image{width, 1, Bytes(std::size_t{width} * 4, 128)};
    const auto png = codec::image::write_png(image);
    REQUIRE(png);
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(png->data()), static_cast<std::streamsize>(png->size()));
}

TEST_CASE("material maps come from one mod, are limited in size and are dropped once uploaded") {
    const fs::path root =
        fs::temp_directory_path() /
        ("oe-maps-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    write_picture(root / "base/Textures/a.dds.surface.png", 4);
    write_picture(root / "base/Textures/a.dds.response.png", 4);
    write_picture(root / "mod/Textures/a.dds.surface.png", 8);
    write_picture(root / "mod/Textures/big.dds.surface.png", 6000);
    write_picture(root / "mod/Textures/huge.dds.surface.png", 9000);
    vfs::Vfs files;
    for (const char* layer : {"base", "mod"}) {
        auto mount = vfs::DirectoryMount::open(root / layer);
        REQUIRE(mount);
        files.add_mount(layer, std::move(*mount));
    }
    {
        assets::AssetLoader loader(files, 1);
        const auto pair = loader.material_images("Textures/a.dds");
        REQUIRE(pair);
        REQUIRE(pair->surface);
        CHECK(pair->surface->width == 8);
        CHECK_FALSE(pair->response); // the mod below does not complete the pair

        const auto big = loader.material_images("Textures/big.dds");
        REQUIRE(big);
        REQUIRE(big->surface);
        CHECK(big->surface->width == 3000);

        CHECK_FALSE(loader.material_images("Textures/huge.dds"));
        CHECK_FALSE(loader.warnings().empty());
        CHECK_FALSE(loader.material_images("Textures/none.dds"));

        loader.material_images_uploaded("Textures/a.dds");
        CHECK_FALSE(loader.material_images("Textures/a.dds"));
    }
    fs::remove_all(root);
}
} // namespace
