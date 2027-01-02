#include "oe/bake/mod_bake.hpp"
#include "oe/bake/usage.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/selection.hpp"
#include "oe/render/model_prepare.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>

namespace {
using namespace oe;
namespace fs = std::filesystem;

struct ModFolders {
    fs::path root = fs::temp_directory_path() / ("oe-mod-bake-" + editor::to_string(editor::make_element_id()));
    fs::path base = root / "Data", mod = root / "mod";
    ModFolders() {
        fs::create_directories(base);
        fs::create_directories(mod);
    }
    ~ModFolders() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    static void put(const fs::path& folder, const std::string& name, std::string_view text) {
        const fs::path file = folder / name;
        fs::create_directories(file.parent_path());
        REQUIRE(editor::write_file_atomic(file, Bytes(text.begin(), text.end())).ok());
    }
    bake::ModBakeOptions options() const {
        bake::ModBakeOptions out;
        out.mod = mod;
        out.below = {base};
        out.threads = 2;
        return out;
    }
};

bool dropped(const bake::ModBakeReport& report, std::string_view path) {
    return std::any_of(report.dropped.begin(), report.dropped.end(),
                       [&](const auto& file) { return file.path == path; });
}

void fill(const ModFolders& f) {
    // A base file names a texture the mod replaces.
    ModFolders::put(f.base, "Specs/things.xml", "<a tex=\"mod:Textures/Shadowed/base.dds\"/>");
    ModFolders::put(f.mod, "Textures/Shadowed/base.dds", "x");
    ModFolders::put(f.mod, "Textures/Shadowed/base_refmask.png", "x");
    ModFolders::put(f.mod, "Textures/Shadowed/unused_refmask.png", "x");
    ModFolders::put(f.mod, "Scripts/Game/Command/a.script",
                    "object A : CommandScript {\n"
                    "    // \"Sounds/commented.wav\"\n"
                    "    void f() { Play(\"mod:Sounds/direct.wav\"); Play(\"mod:Sounds/Folder/\");\n"
                    "        Play(\"mod:Sounds/fire_%d.wav\"); Play(\"MOD:\\\\Sounds\\\\part_\"); }\n"
                    "};\n");
    ModFolders::put(f.mod, "Specs/list.xml", "<list sound=\"Sounds/from_xml.wav\"/>");
    ModFolders::put(f.mod, "conf.toml", "sound = \"Sounds/from_toml.wav\" # \"Sounds/in_comment.wav\"\n");
    for (const char* name : {"direct", "Folder/one", "Folder/two", "fire_1", "fire_2", "part_b", "commented",
                             "from_xml", "from_toml", "in_comment", "unused", "kept_by_list"}) {
        ModFolders::put(f.mod, std::string("Sounds/") + name + ".wav", "sound");
    }
    ModFolders::put(f.mod, "oe-keep.txt", "# keep\nsounds/kept_by_*\n");
    ModFolders::put(f.mod, "Sounds/old.bak", "junk");
    // Transitive: a prototype named by a script names a sound of its own.
    ModFolders::put(f.mod, "Scripts/b.script", "// x\nSpawn(\"mod:Prototypes/p.e4p\");\n");
    // Only the native file is there; it is named by the legacy name.
    ModFolders::put(f.mod, "Prototypes/p.oeproto.toml",
                    "schema = 1\nkind = \"prototype\"\nsound = \"mod:Sounds/transitive.wav\"\n");
    ModFolders::put(f.mod, "Sounds/transitive.wav", "sound");
}

TEST_CASE("mod usage scan keeps what is referred to and drops the rest") {
    ModFolders f;
    fill(f);
    auto options = f.options();
    options.dry_run = true;
    const auto report = bake::bake_mod(options);
    REQUIRE(report.errors.empty());
    for (const char* kept : {"Textures/Shadowed/base.dds", "Sounds/direct.wav", "Sounds/Folder/one.wav",
                             "Sounds/Folder/two.wav", "Sounds/fire_1.wav", "Sounds/fire_2.wav", "Sounds/part_b.wav",
                             "Sounds/from_xml.wav", "Sounds/from_toml.wav", "Sounds/kept_by_list.wav",
                             "Prototypes/p.oeproto.toml", "Sounds/transitive.wav", "Textures/Shadowed/base_refmask.png"}) {
        CAPTURE(kept);
        CHECK_FALSE(dropped(report, kept));
    }
    for (const char* gone : {"Sounds/commented.wav", "Sounds/in_comment.wav", "Sounds/unused.wav",
                             "Sounds/old.bak", "Textures/Shadowed/unused_refmask.png"}) {
        CAPTURE(gone);
        CHECK(dropped(report, gone));
    }
    CHECK(bake::report_text(report).find("unused.wav") != std::string::npos);
}

TEST_CASE("mod keep list and report globs match folders and names") {
    CHECK(bake::glob_match("sounds/*", "sounds/a/b.wav"));
    CHECK(bake::glob_match("*_burned.e4p", "prototypes/x_burned.e4p"));
    CHECK(bake::glob_match("fire_?.wav", "fire_1.wav"));
    CHECK_FALSE(bake::glob_match("fire_?.wav", "fire_12.wav"));
    CHECK(bake::is_junk_path("Save/game.e4s"));
    CHECK(bake::is_junk_path("a/.git/config"));
    CHECK_FALSE(bake::is_junk_path("Models/save.v3o"));
}

TEST_CASE("mod export refuses a folder that is not empty and one inside the mod") {
    ModFolders f;
    fill(f);
    auto options = f.options();
    options.out = f.root / "out";
    ModFolders::put(options.out, "something.txt", "here");
    CHECK_FALSE(bake::export_mod(options).errors.empty());
    options.out = f.mod / "export";
    CHECK_FALSE(bake::export_mod(options).errors.empty());
    CHECK_FALSE(fs::exists(options.out));
}

Result<Bytes> tiny_png() {
    model::Image image;
    image.width = image.height = 8;
    image.rgba.assign(std::size_t{8} * 8 * 4, 128);
    return codec::image::write_png(image);
}

TEST_CASE("mod bake draws the pictures the menus need, and only those") {
    ModFolders f;
    ModFolders::put(f.base, "Maps/freeplay01.e4m", "base map");
    ModFolders::put(f.mod, "Maps/freeplay02.e4m", "mod map");
    ModFolders::put(f.mod, "Maps/freeplay03.e4m", "mod map");
    ModFolders::put(f.mod, "Maps/DFreeplay.e4m", "Deluxe map");
    ModFolders::put(f.mod, "Maps/dfreeplay_backup.e4m", "not a menu map");
    ModFolders::put(f.mod, "OpenEmery/Screens/maps.freeplay03.top.jpg", "the mod's own");
    ModFolders::put(f.mod, "mod.toml",
                    "schema = 1\nkind = \"mod\"\n[menu]\nmap = \"Maps/freeplay02.e4m\"\n"
                    "[loading]\nimages = [\"UI/gone.png\"]\n");
    auto options = f.options();
    options.native_maps = false;
    options.out = f.root / "out.oemod";
    std::vector<model::MapPicture> drawn;
    options.draw_map = [&](const model::MapPicture& picture, const std::function<bool()>& keep_going) {
        CHECK(keep_going());
        drawn.push_back(picture);
        return tiny_png();
    };
    const auto report = bake::bake_mod(options);
    REQUIRE(report.errors.empty());
    REQUIRE(drawn.size() == 3);
    CHECK(drawn[0] == model::MapPicture{"Maps/freeplay02.e4m", model::MapView::Night});
    CHECK(drawn[1].view == model::MapView::Top);
    CHECK(drawn[2].view == model::MapView::Top);
    CHECK(std::any_of(report.warnings.begin(), report.warnings.end(),
                      [](const auto& w) { return w.find("UI/gone.png") != std::string::npos; }));
    auto pack = vfs::PackMount::open(options.out);
    REQUIRE(pack.ok());
    CHECK((*pack)->find("openemery/screens/maps.freeplay02.night.jpg"));
    CHECK((*pack)->find("openemery/screens/maps.freeplay02.top.jpg"));
    CHECK((*pack)->find("openemery/screens/maps.dfreeplay.top.jpg"));
    CHECK_FALSE((*pack)->find("openemery/screens/maps.freeplay01.top.jpg"));

    // A picture that cannot be drawn costs the mod nothing; stopping stops the bake.
    options.out = f.root / "again.oemod"; // Windows does not replace a pack that is open
    options.draw_map = [](const auto&, const auto&) -> Result<Bytes> { return make_error("no GPU"); };
    const auto without = bake::bake_mod(options);
    CHECK(without.errors.empty());
    CHECK(without.warnings.size() > report.warnings.size());
    options.progress = [](std::string_view stage, std::size_t, std::size_t) { return stage != "pictures"; };
    CHECK_FALSE(bake::bake_mod(options).errors.empty());
}

TEST_CASE("mod export ports e4mod.info to mod.toml") {
    ModFolders f;
    ModFolders::put(f.mod, "e4mod.info",
                    "<e4mod><mod name=\"My Mod\" author=\"Me\" major=\"1\" minor=\"3\" comment=\"Hi\"/></e4mod>");
    ModFolders::put(f.mod, "e4mod.dds", "icon");
    auto options = f.options();
    options.out = f.root / "export";
    REQUIRE(bake::export_mod(options).errors.empty());
    const auto data = editor::read_file(options.out / "mod.toml");
    REQUIRE(data.ok());
    const std::string text(data->begin(), data->end());
    CHECK(text.find("name = \"My Mod\"") != std::string::npos);
    CHECK(text.find("em4_version = \"1.3\"") != std::string::npos);
    CHECK(text.find("icon = \"e4mod.dds\"") != std::string::npos);
}

TEST_CASE("mod bake gives the same bytes for the same input") {
    ModFolders f;
    fill(f);
    auto options = f.options();
    options.out = f.root / "a.oemod";
    const auto first = bake::bake_mod(options);
    REQUIRE(first.errors.empty());
    options.out = f.root / "b.oemod";
    options.threads = 4;
    REQUIRE(bake::bake_mod(options).errors.empty());
    const auto a = editor::read_file(f.root / "a.oemod");
    const auto b = editor::read_file(f.root / "b.oemod");
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    CHECK(*a == *b);
}

TEST_CASE("mod files that replace one of the game are kept, and what they name") {
    ModFolders f;
    for (const char* name : {"Audio/FX/equipment/saw.wav", "Data/notes.txt", "Save/old.e4s"}) {
        ModFolders::put(f.base, name, "the game's");
    }
    ModFolders::put(f.mod, "Audio/FX/equipment/SAW.wav", "louder");
    ModFolders::put(f.mod, "Data/notes.txt", "\"Sounds/via_replaced.wav\"");
    ModFolders::put(f.mod, "Sounds/via_replaced.wav", "sound");
    ModFolders::put(f.mod, "Save/old.e4s", "save");
    auto options = f.options();
    options.dry_run = true;
    const auto report = bake::bake_mod(options);
    REQUIRE(report.errors.empty());
    CHECK_FALSE(dropped(report, "Audio/FX/equipment/SAW.wav"));
    CHECK_FALSE(dropped(report, "Data/notes.txt"));
    CHECK_FALSE(dropped(report, "Sounds/via_replaced.wav"));
    CHECK(dropped(report, "Save/old.e4s"));
}

TEST_CASE("mod bake stores the levels of detail beside a model") {
    ModFolders f;
    model::Mesh mesh;
    mesh.materials.emplace_back();
    mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}}, {{1, 0, 0}, {0, 0, 1}, {1, 0}}, {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
    model::MeshTriangle triangle;
    triangle.vertices = {0, 1, 2};
    triangle.material = 0;
    mesh.triangles.push_back(triangle);
    codec::native::BakedMesh source;
    source.mesh = mesh;
    const auto model = codec::native::bake_mesh(source);
    REQUIRE(model.ok());
    ModFolders::put(f.mod, "Models/a.v3o",
                    std::string_view(reinterpret_cast<const char*>(model->data()), model->size()));
    auto options = f.options();
    options.keep_unused = true;
    options.out = f.root / "a.oemod";
    REQUIRE(bake::bake_mod(options).errors.empty());

    auto pack = vfs::PackMount::open(options.out);
    REQUIRE(pack.ok());
    const auto stored = (*pack)->read_raw("models/a.v3o.oelod");
    REQUIRE(stored.ok());
    CHECK((*pack)->info("models/a.v3o.oelod")->codec == vfs::PackCodec::Store);
    CHECK((*pack)->info("models/a.v3o.oelod")->hash == vfs::ContentHash{});

    struct NoTextures final : render::MaterialTextures {
        bool usable(std::size_t) const override { return false; }
        bool cut_out(std::size_t) const override { return false; }
        bool invisible(std::size_t) const override { return false; }
        bool shine_mask(std::size_t) const override { return false; }
        const model::Texture* pixels(std::size_t) const override { return nullptr; }
    };
    render::RenderMesh built = render::build_render_mesh(mesh);
    render::apply_material_rules(mesh, built, false, NoTextures{});
    CHECK(render::read_prepared_mesh(*stored, render::hash_prepare_inputs(built), built));
}

TEST_CASE("mod bake preprocessed script equals preprocessing at load") {
    const std::string source = "#include <x.h>\nobject A : CommandScript {\n  int n;\n};\n";
    const std::string compiled = script::write_compiled_legacy_script(source);
    REQUIRE_FALSE(compiled.empty());
    const auto loaded = script::read_compiled_legacy_script(compiled, source, "mod:Scripts/A.script", 12);
    REQUIRE(loaded.has_value());
    const auto direct = script::preprocess_legacy_script(source, "mod:Scripts/A.script", 12);
    CHECK(loaded->source == direct.source);
    CHECK(loaded->namespace_name == direct.namespace_name);
    REQUIRE(loaded->objects.size() == direct.objects.size());
    CHECK(loaded->objects[0].name == direct.objects[0].name);
    CHECK_FALSE(script::read_compiled_legacy_script(compiled, source + " ", "mod:Scripts/A.script", 12));
}

} // namespace
