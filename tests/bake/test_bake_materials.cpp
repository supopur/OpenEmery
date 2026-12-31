#include "oe/bake/mod_bake.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/selection.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>

namespace {
using namespace oe;
namespace fs = std::filesystem;

struct MaterialMod {
    fs::path root = fs::temp_directory_path() / ("oe-material-bake-" + editor::to_string(editor::make_element_id()));
    fs::path base = root / "Data", mod = root / "mod";
    MaterialMod() {
        fs::create_directories(base);
        fs::create_directories(mod);
    }
    ~MaterialMod() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void put(const std::string& name, const Bytes& data) const {
        const fs::path file = mod / name;
        fs::create_directories(file.parent_path());
        REQUIRE(editor::write_file_atomic(file, data).ok());
    }
    void put(const std::string& name, std::string_view text) const { put(name, Bytes(text.begin(), text.end())); }
    void material(const std::string& name, const std::string& map) const {
        put("Materials/" + name + ".oemat.toml",
            "schema = 1\nkind = \"material\"\n[maps]\nbase_color = \"" + map + "\"\n");
    }
    bake::ModBakeOptions options() const {
        bake::ModBakeOptions out;
        out.mod = mod;
        out.below = {base};
        out.threads = 2;
        return out;
    }
};

bool left_out(const bake::ModBakeReport& report, std::string_view path) {
    return std::any_of(report.dropped.begin(), report.dropped.end(),
                       [&](const auto& file) { return file.path == path; });
}

void fill_materials(const MaterialMod& f) {
    const auto png = codec::image::write_png({8, 8, Bytes(8 * 8 * 4, 180)});
    REQUIRE(png.ok());
    for (const char* name : {"used/diff.png", "unused/diff.png", "shared/diff.png"}) {
        f.put(std::string("Materials/") + name, *png);
    }
    f.put("Materials/broken/diff.png", "not a picture");
    f.material("used", "used/diff.png");
    f.material("unused", "unused/diff.png");
    f.material("broken", "broken/diff.png");
    f.material("shared", "shared/diff.png");
    f.put("Scripts/a.script",
          "void f() { Use(\"mod:Materials/used.oemat.toml\"); Use(\"mod:Materials/broken.oemat.toml\");\n"
          "    Use(\"mod:Materials/shared.oemat.toml\"); Use(\"mod:Materials/shared/diff.png\"); }\n");
}

TEST_CASE("mod bake drops unused materials and the pictures of the baked ones") {
    MaterialMod f;
    fill_materials(f);
    auto options = f.options();
    options.dry_run = true;
    const auto dry = bake::bake_mod(options);
    CHECK(left_out(dry, "Materials/unused.oemat.toml"));
    CHECK(left_out(dry, "Materials/unused/diff.png"));
    CHECK(left_out(dry, "Materials/used/diff.png"));
    CHECK_FALSE(left_out(dry, "Materials/used.oemat.toml"));
    CHECK_FALSE(left_out(dry, "Materials/shared/diff.png")); // a script names it too
    // An export keeps the sources.
    CHECK_FALSE(left_out(bake::export_mod(options), "Materials/used/diff.png"));

    options.dry_run = false;
    options.out = f.root / "out.oemod";
    const auto report = bake::bake_mod(options);
    REQUIRE(report.errors.empty());
    CHECK(left_out(report, "Materials/used/diff.png"));
    CHECK_FALSE(left_out(report, "Materials/broken/diff.png"));
    CHECK(report.materials.size() == 2);
    auto mount = vfs::open_mount(options.out);
    REQUIRE(mount.ok());
    vfs::Vfs packed;
    packed.add_mount("mod", std::move(*mount));
    CHECK(packed.exists("Materials/used.oemat.toml"));
    CHECK(packed.exists("Materials/used.oemat.baked/color.dds"));
    CHECK_FALSE(packed.exists("Materials/used/diff.png"));
    CHECK(packed.exists("Materials/broken/diff.png"));
    CHECK_FALSE(packed.exists("Materials/unused.oemat.toml"));
}

TEST_CASE("mod bake keeps a glTF with PBR materials as its source") {
    MaterialMod f;
    f.put("Models/pbr.gltf",
          R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"materials":[{"name":"m","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.4}}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}]})");
    f.put("Scripts/a.script", "void f() { Use(\"mod:Models/pbr.gltf\"); }\n");
    auto options = f.options();
    options.out = f.root / "out.oemod";
    const auto report = bake::bake_mod(options);
    REQUIRE(report.errors.empty());
    CHECK(report.kept_legacy.contains("glTF: kept as it is, .oemesh cannot hold its PBR materials"));
    auto mount = vfs::open_mount(options.out);
    REQUIRE(mount.ok());
    vfs::Vfs packed;
    packed.add_mount("mod", std::move(*mount));
    CHECK(packed.exists("Models/pbr.gltf"));
    CHECK_FALSE(packed.exists("Models/pbr.oemesh"));
}

} // namespace
