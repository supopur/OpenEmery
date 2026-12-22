#include "oe/bake/project.hpp"
#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/editor/map_picture.hpp"

#include <doctest/doctest.h>

namespace {
using namespace oe;
namespace native = codec::native;
namespace fs = std::filesystem;

struct BakeFolder {
    fs::path root = fs::temp_directory_path() / ("oe-bake-" + editor::to_string(editor::make_element_id()));
    ~BakeFolder() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};

TEST_CASE("project bake validates maps, reuses unchanged chunks and exports the minimap") {
    BakeFolder dir;
    auto map = editor::flat_native_map();
    // A native image with partial BC1 blocks along both edges.
    model::Image image{513, 255, std::vector<std::uint8_t>(513 * 255 * 4, 255)};
    auto picture = editor::picture_png(image);
    REQUIRE(picture.ok());
    map.picture = *picture;
    map.map.objects.emplace_back().name = "engine";
    map.objects.push_back({1});
    auto files = native::write_map(map);
    REQUIRE(files.ok());
    const auto source = dir.root / "Maps/test";
    REQUIRE(editor::save_map_folder(source, *files).ok());
    const auto first = bake::project(dir.root);
    REQUIRE(first.errors.empty());
    CHECK(first.written == 2);
    const auto target = dir.root / ".oe-bake/Maps/test.oemap";
    auto bytes = editor::read_file(target);
    REQUIRE(bytes.ok());
    auto back = native::read_baked_map(*bytes);
    REQUIRE(back.ok());
    CHECK(back->objects == map.objects);
    CHECK(back->picture == map.picture);
    auto dds = editor::read_file(dir.root / ".oe-bake/Maps/test.dds");
    REQUIRE(dds.ok());
    const auto texture = codec::image::read_dds(*dds);
    REQUIRE(texture.ok());
    CHECK(texture->width == image.width);
    CHECK(texture->height == image.height);
    const auto again = bake::project(dir.root);
    CHECK(again.unchanged == 2);
    CHECK(again.written == 0);
    map.map.objects[0].position.x += 1;
    auto moved = native::write_map(map);
    REQUIRE(moved.ok());
    REQUIRE(editor::save_map_folder(source, *moved).ok());
    const auto changed = bake::project(dir.root);
    REQUIRE(changed.errors.empty());
    CHECK(changed.written == 1);
    CHECK(changed.reused_blocks == files->size() - 1);
    auto clean = native::bake_map(*moved);
    REQUIRE(clean.ok());
    auto current = editor::read_file(target);
    REQUIRE(current.ok());
    CHECK(*current == *clean);
    CHECK_FALSE(native::read_baked_map(ByteView(*current).first(current->size() - 1)).ok());
    (*current)[16] ^= 255;
    CHECK_FALSE(native::read_baked_map(*current).ok());
    REQUIRE(editor::write_file_atomic(source / "map.toml", Bytes{1}).ok());
    CHECK_FALSE(bake::project(dir.root).errors.empty());
    auto kept = editor::read_file(target);
    REQUIRE(kept.ok());
    CHECK(*kept == *clean);
}

TEST_CASE("project bake resolves native variants and reports broken bases") {
    BakeFolder dir;
    const auto folder = dir.root / "Prototypes";
    fs::create_directories(folder);
    const auto save = [&](const std::string& path, const std::string& text) {
        REQUIRE(editor::write_file_atomic(folder / path, Bytes(text.begin(), text.end())).ok());
    };
    save("variant.oeproto.toml", "schema = 1\nkind = \"prototype\"\nextends = \"mod:Prototypes/base.oeproto.toml\"\n");
    CHECK_FALSE(bake::project(dir.root).errors.empty());
    model::PrototypeDefinition base;
    base.tree.root.children.emplace_back().name = "Prototype";
    save("base.oeproto.toml", native::write_prototype(base));
    auto report = bake::project(dir.root);
    REQUIRE(report.errors.empty());
    CHECK(report.written == 2);
    auto bytes = editor::read_file(dir.root / ".oe-bake/Prototypes/variant.oeproto");
    REQUIRE(bytes.ok());
    auto table = native::read_baked_prototype(*bytes);
    REQUIRE(table.ok());
    CHECK(native::prototype_extends(*table).empty());
    const auto again = bake::project(dir.root);
    CHECK(again.unchanged == 2);
    CHECK(again.reused_blocks == 2);

    auto& list = base.tree.root.children[0].children.emplace_back();
    list.name = "Children";
    auto& child = list.children.emplace_back();
    child.name = "Child";
    child.set("Filename", std::string("mod:Prototypes/missing.e4p"));
    save("base.oeproto.toml", native::write_prototype(base));
    auto missing = bake::project(dir.root);
    CHECK(missing.errors.empty());
    CHECK_FALSE(missing.warnings.empty());
    CHECK(missing.written == 2);
    child.set("Filename", std::string("mod:Prototypes/variant.e4p"));
    save("base.oeproto.toml", native::write_prototype(base));
    auto cycle = bake::project(dir.root);
    REQUIRE_FALSE(cycle.errors.empty());
    CHECK(cycle.errors.front().find("child cycle") != std::string::npos);
    CHECK(cycle.written == 0);
}

TEST_CASE("project bake refuses two models that would bake to one .oemesh") {
    BakeFolder dir;
    const auto models = dir.root / "Models";
    fs::create_directories(models);
    REQUIRE(editor::write_file_atomic(models / "crate.glb", Bytes{1}).ok());
    REQUIRE(editor::write_file_atomic(models / "crate.gltf", Bytes{1}).ok());
    const auto report = bake::project(dir.root);
    REQUIRE(report.errors.size() == 2);
    CHECK(report.errors.front().find("crate.oemesh") != std::string::npos);
    CHECK(report.written == 0);
    CHECK_FALSE(fs::exists(dir.root / ".oe-bake/Models/crate.oemesh"));
}

TEST_CASE("project bake bakes glTF models to .oemesh with import settings and block reuse") {
    BakeFolder dir;
    const auto models = dir.root / "Models";
    fs::create_directories(models);
    model::Mesh mesh;
    mesh.materials.push_back({"paint", "paint.png", {}});
    mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                     {{50, 0, 0}, {0, 0, 1}, {1, 0}},
                     {{0, 50, 0}, {0, 0, 1}, {0, 1}}};
    mesh.triangles = {{{0, 1, 2}, 0}};
    const auto glb = codec::gltf::write_glb(mesh);
    REQUIRE(glb.ok());
    REQUIRE(editor::write_file_atomic(models / "crate.glb", *glb).ok());
    const std::string settings = codec::gltf::write_import_settings({100.0f, true});
    REQUIRE(editor::write_file_atomic(models / "crate.import.toml", Bytes(settings.begin(), settings.end())).ok());

    const auto first = bake::project(dir.root);
    REQUIRE(first.errors.empty());
    CHECK(first.written == 1);
    const auto baked = editor::read_file(dir.root / ".oe-bake/Models/crate.oemesh");
    REQUIRE(baked.ok());
    const auto decoded = native::read_baked_mesh(*baked);
    REQUIRE(decoded.ok());
    REQUIRE(decoded->mesh.vertices.size() == 3);
    CHECK(decoded->mesh.vertices[1].position.x == doctest::Approx(100.0f));

    const auto again = bake::project(dir.root);
    REQUIRE(again.errors.empty());
    CHECK(again.unchanged == 1);
    CHECK(again.reused_blocks >= 1);
}
} // namespace
