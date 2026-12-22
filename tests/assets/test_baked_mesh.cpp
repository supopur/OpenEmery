#include "oe/assets/assets.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>

namespace {
using namespace oe;
namespace fs = std::filesystem;

TEST_CASE("a baked .oemesh is used only if no layer above it has its own model") {
    const fs::path root =
        fs::temp_directory_path() /
        ("oe-baked-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    for (const char* file : {"base/Models/a.glb", "base/Models/a.oemesh", "base/Models/b.oemesh",
                             "base/Models/c.glb", "mod/Models/a.glb", "mod/Models/c.oemesh"}) {
        fs::create_directories((root / file).parent_path());
        std::ofstream(root / file) << "x";
    }
    vfs::Vfs files;
    for (const char* layer : {"base", "mod"}) {
        auto mount = vfs::DirectoryMount::open(root / layer);
        REQUIRE(mount);
        files.add_mount(layer, std::move(*mount));
    }
    CHECK_FALSE(assets::use_baked_mesh(files, "mod:Models/a.glb", "mod:Models/a.oemesh"));
    CHECK(assets::use_baked_mesh(files, "mod:Models/b.glb", "mod:Models/b.oemesh")); // baked only
    CHECK(assets::use_baked_mesh(files, "mod:Models/c.glb", "mod:Models/c.oemesh")); // baked above
    CHECK_FALSE(assets::use_baked_mesh(files, "mod:Models/d.glb", "mod:Models/d.oemesh"));
    std::error_code ignored;
    fs::remove_all(root, ignored);
}
} // namespace
