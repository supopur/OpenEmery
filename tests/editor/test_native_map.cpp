// A map document saved as a native map's folder: what is written, and what comes back after a save,
// a reopen or a crash.

#include "oe/editor/asset_index.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/map_edit.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/editor/rename_asset.hpp"
#include "oe/editor/selection.hpp"

#include <atomic>
#include <doctest/doctest.h>
#include <fstream>

#include <filesystem>
#include <map>

namespace {

using namespace oe;
using editor::ElementId;
using editor::MapDocument;
using editor::OpenDocument;
namespace fs = std::filesystem;

struct TempDir {
    fs::path path;
    TempDir() : path(fs::temp_directory_path() / ("oe-test-" + to_string(editor::make_element_id()))) {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

model::Map some_map() {
    model::Map map;
    map.terrain.width = map.terrain.height = 65;
    map.terrain.spacing = 64;
    map.terrain.origin = {-2048, -2048};
    map.terrain.heights.assign(65 * 65, 0.0f);
    for (int i = 0; i < 6; ++i) {
        model::MapObject o;
        o.id = static_cast<std::uint32_t>(i + 1);
        o.name = "Unnamed";
        o.prototype = "mod:Prototypes/Objects/oak.e4p";
        o.position = {static_cast<float>(i) * 500 - 1500, 100, 0};
        o.bounds = {{o.position.x - 10, 90, 0}, {o.position.x + 10, 110, 20}};
        o.extra.properties = {{"a", std::int32_t{i}}, {"b", 1.5f}};
        map.objects.push_back(o);
    }
    model::MapEntity path;
    path.kind = model::MapEntityKind::Path;
    path.id = 40;
    path.name = "route";
    path.points = {{0, 0, 0}, {100, 0, 0}};
    map.entities.push_back(path);
    return map;
}

std::map<std::string, fs::file_time_type> times(const fs::path& folder) {
    std::map<std::string, fs::file_time_type> out;
    for (const auto& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file()) {
            out[entry.path().lexically_relative(folder).generic_string()] = entry.last_write_time();
        }
    }
    return out;
}

OpenDocument::Options options_for(const fs::path& root) {
    OpenDocument::Options options;
    options.state_folder = root / ".oe-editor";
    options.state_name = "Maps/test";
    options.store = editor::map_folder_store(root / "Maps" / "test");
    options.autosave_seconds = 0;
    return options;
}

std::unique_ptr<OpenDocument> open_map(const fs::path& root) {
    auto opened = OpenDocument::open(std::make_unique<MapDocument>(), root / "Maps" / "test" / "map.toml",
                                     options_for(root));
    REQUIRE_MESSAGE(opened.ok(), opened.error().message);
    return std::move(*opened);
}

MapDocument& map_of(OpenDocument& d) {
    return static_cast<MapDocument&>(d.document());
}

} // namespace

TEST_CASE("editor native map: an imported map is the same after a save and a reopen, ids and all") {
    TempDir dir;
    MapDocument imported;
    imported.set_map(some_map());
    const auto files = codec::native::write_map(imported.native());
    REQUIRE(files.ok());
    const auto saved = editor::save_map_folder(dir.path, *files);
    REQUIRE_MESSAGE(saved.ok(), saved.error().message);
    CHECK(*saved == files->size());

    const auto read = editor::read_map_folder(dir.path);
    REQUIRE(read.ok());
    CHECK(*read == *files);
    MapDocument reopened;
    REQUIRE(reopened.read(editor::pack_map_files(*read)).ok());
    CHECK(reopened.map() == imported.map());
    CHECK(reopened.map() == some_map());
    REQUIRE(reopened.elements().size() == imported.elements().size());
    for (std::size_t i = 0; i < reopened.elements().size(); ++i) {
        CHECK(reopened.elements()[i].id == imported.elements()[i].id);
    }
    CHECK(reopened.write() == imported.write());

    // Saving again touches nothing.
    const auto before = times(dir.path);
    const auto again = editor::save_map_folder(dir.path, *codec::native::write_map(reopened.native()));
    REQUIRE(again.ok());
    CHECK(*again == 0);
    CHECK(times(dir.path) == before);
}

TEST_CASE("editor native map: moving one object writes one file, emptying a chunk removes it") {
    TempDir dir;
    MapDocument d;
    d.set_map(some_map());
    REQUIRE(editor::save_map_folder(dir.path, *codec::native::write_map(d.native())).ok());
    editor::CommandStack history(d, {});
    editor::MapEdit edit(d, history);
    d.selection().assign({d.object(1)->id});
    edit.transform({{5, 0, 0}}, "Move", 1);
    const auto moved = editor::save_map_folder(dir.path, *codec::native::write_map(d.native()));
    REQUIRE(moved.ok());
    CHECK(*moved == 1);

    fs::path keep = dir.path / "notes.txt"; // not a file of the map: left alone
    REQUIRE(editor::save_map_folder(dir.path / "other", *codec::native::write_map(d.native())).ok());
    std::FILE* f = std::fopen(keep.string().c_str(), "wb");
    std::fclose(f);
    edit.transform({{0, -3000, 0}}, "Move", 2); // to a chunk of its own
    CHECK(*editor::save_map_folder(dir.path, *codec::native::write_map(d.native())) == 2);
    history.undo();
    CHECK(*editor::save_map_folder(dir.path, *codec::native::write_map(d.native())) == 2);
    CHECK(fs::exists(keep));
    CHECK_FALSE(fs::exists(dir.path / "chunks" / "x000_y-02"));
}

TEST_CASE("editor native map: a save cut short after its list is finished at the next read") {
    TempDir dir;
    MapDocument d;
    d.set_map(some_map());
    const auto files = *codec::native::write_map(d.native());
    REQUIRE(editor::save_map_folder(dir.path, files).ok());
    const auto write = [](const fs::path& file, const std::string& text) {
        std::FILE* f = std::fopen(file.string().c_str(), "wb");
        std::fwrite(text.data(), 1, text.size(), f);
        std::fclose(f);
    };
    std::string head(files.at("map.toml").begin(), files.at("map.toml").end());
    write(dir.path / "map.toml.oenew", head + "preset = \"after\"\n");
    // Without the list, the old map stands.
    CHECK(editor::read_map_folder(dir.path)->at("map.toml") == files.at("map.toml"));
    write(dir.path / ".oesave", "w map.toml\nd network/paths.toml\nd ../../outside\n");
    const auto read = editor::read_map_folder(dir.path);
    REQUIRE(read.ok());
    CHECK(read->at("map.toml").size() == files.at("map.toml").size() + 17);
    CHECK_FALSE(read->contains("network/paths.toml"));
    CHECK_FALSE(fs::exists(dir.path / ".oesave"));
}

TEST_CASE("editor native map: undo history goes with a map saved for the first time; a crash recovers") {
    TempDir dir;
    std::unique_ptr<editor::Document> document = std::make_unique<MapDocument>();
    auto* map = static_cast<MapDocument*>(document.get());
    map->set_map(some_map());
    auto history = std::make_unique<editor::CommandStack>(*map, editor::CommandStack::Options{});
    editor::MapEdit edit(*map, *history);
    map->selection().assign({map->object(0)->id});
    edit.transform({{10, 0, 0}}, "Move", 1);

    auto adopted = OpenDocument::adopt(document, history, dir.path / "Maps" / "test" / "map.toml",
                                       options_for(dir.path));
    REQUIRE_MESSAGE(adopted.ok(), adopted.error().message);
    CHECK_FALSE((*adopted)->dirty());
    CHECK((*adopted)->history().size() == 1);
    (*adopted)->history().undo();
    CHECK((*adopted)->dirty());
    (*adopted)->history().redo();
    CHECK_FALSE((*adopted)->dirty());

    edit.transform({{0, 25, 0}}, "Move", 2);
    (*adopted)->tick(100);
    const model::Map edited = map->native().map;
    (*adopted)->discard_recovery(); // nothing pending: does nothing
    adopted->reset();               // dirty: what was done stays to be recovered

    auto reopened = open_map(dir.path);
    CHECK(reopened->recovery_available());
    CHECK(map_of(*reopened).native().map != edited);
    reopened->recover();
    CHECK(map_of(*reopened).native().map == edited);
    REQUIRE(reopened->save().ok());
    reopened.reset();

    auto saved = open_map(dir.path);
    CHECK_FALSE(saved->recovery_available());
    CHECK(map_of(*saved).native().map == edited);
}

TEST_CASE("editor native map: ids of new things come after all there are, and are never random in order") {
    MapDocument d;
    d.set_map(some_map());
    const ElementId a = d.new_element_id(), b = d.new_element_id();
    CHECK(a > d.object(5)->id);
    CHECK(b > a);
    const auto first = editor::make_element_id();
    CHECK(first < editor::make_element_id());
}

TEST_CASE("editor native map in the asset index") {
    const fs::path mod = fs::temp_directory_path() / "oe-native-map-index";
    fs::remove_all(mod);
    codec::native::NativeMap map = editor::flat_native_map();
    model::MapObject tree;
    tree.id = 1;
    tree.prototype = "mod:Prototypes/Objects/tree.e4p";
    map.map.objects.push_back(tree);
    map.objects.push_back({editor::make_element_id().value});
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    REQUIRE(editor::save_map_folder(mod / "Maps" / "first", *files).ok());
    CHECK(editor::is_native_map("mod:Maps/first/map.toml"));
    CHECK_FALSE(editor::is_native_map("mod:Maps/first.e4m"));

    editor::AssetIndex index = editor::list_assets({{mod, true}});
    REQUIRE(index.size() == 1);
    CHECK(index.assets()[0].path == "Maps/first/map.toml");
    CHECK(index.assets()[0].kind == model::AssetKind::Map);
    std::atomic<std::size_t> done{0};
    const std::atomic<bool> stop{false};
    editor::read_asset_references(index, {{mod, true}}, nullptr, 1, done, stop);
    CHECK_FALSE(index.assets()[0].broken);
    CHECK(index.assets()[0].references == std::vector<std::string>{tree.prototype});
    fs::remove_all(mod);
}

TEST_CASE("editor renaming an asset updates the native maps") {
    const fs::path mod = fs::temp_directory_path() / "oe-native-map-rename";
    fs::remove_all(mod);
    fs::create_directories(mod / "Prototypes" / "Objects");
    for (const char* name : {"tree.e4p", "tree.oelights.toml", "tree.oemarkers.toml", "other.e4p"}) {
        std::ofstream(mod / "Prototypes" / "Objects" / name) << "x";
    }
    codec::native::NativeMap map = editor::flat_native_map();
    for (const char* prototype : {"mod:Prototypes/Objects/tree.e4p", "mod:Prototypes/Objects/other.e4p",
                                  "mod:Prototypes/Objects/Tree.e4p"}) {
        model::MapObject object;
        object.id = static_cast<std::uint32_t>(map.map.objects.size() + 1);
        object.prototype = prototype;
        map.map.objects.push_back(object);
        map.objects.push_back({object.id});
    }
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    REQUIRE(editor::save_map_folder(mod / "Maps" / "first", *files).ok());
    editor::AssetIndex index = editor::list_assets({{mod, true}});
    const std::size_t tree = index.find("Prototypes/Objects/tree.e4p");
    REQUIRE(tree < index.size());

    CHECK_FALSE(editor::rename_asset(mod, index, tree, "other").ok());
    CHECK_FALSE(editor::rename_asset(mod, index, tree, "a/b").ok());
    CHECK_FALSE(editor::rename_asset(mod, index, index.find("Maps/first/map.toml"), "x").ok());

    const auto renamed = editor::rename_asset(mod, index, tree, "oak");
    REQUIRE(renamed.ok());
    CHECK(renamed->path == "Prototypes/Objects/oak.e4p");
    CHECK(renamed->maps == 1);
    CHECK(renamed->references == 2);
    CHECK(fs::exists(mod / "Prototypes" / "Objects" / "oak.e4p"));
    CHECK(fs::exists(mod / "Prototypes" / "Objects" / "oak.oelights.toml"));
    CHECK(fs::exists(mod / "Prototypes" / "Objects" / "oak.oemarkers.toml"));
    CHECK_FALSE(fs::exists(mod / "Prototypes" / "Objects" / "tree.oemarkers.toml"));
    CHECK_FALSE(fs::exists(mod / "Prototypes" / "Objects" / "tree.e4p"));
    const auto after = editor::read_map_folder(mod / "Maps" / "first");
    REQUIRE(after.ok());
    const auto read = codec::native::read_map(*after);
    REQUIRE(read.ok());
    CHECK(read->map.objects[0].prototype == "mod:Prototypes/Objects/oak.e4p");
    CHECK(read->map.objects[1].prototype == "mod:Prototypes/Objects/other.e4p");
    CHECK(read->map.objects[2].prototype == "mod:Prototypes/Objects/oak.e4p");
    fs::remove_all(mod);
}

TEST_CASE("flat_native_map takes width and depth in chunks") {
    const auto usual = editor::flat_native_map();
    CHECK(usual.map.terrain.width == 513);
    CHECK(usual.map.terrain.height == 513);
    CHECK(usual.map.terrain.spacing == 64);
    CHECK(usual.map.terrain.origin.x == doctest::Approx(-16384.0f));
    CHECK(usual.map.terrain.origin.y == doctest::Approx(-16384.0f));
    CHECK(usual.map.start_time == 12 * 3600.0);
    CHECK(usual.map.time_gradient.empty());

    editor::NewMapOptions options;
    options.width_chunks = 1000;
    options.depth_chunks = 0;
    const auto clamped = editor::flat_native_map(options);
    CHECK(clamped.map.terrain.width == 4097);
    CHECK(clamped.map.terrain.height == 33);
    CHECK(clamped.map.terrain.origin.x == doctest::Approx(-131072.0f));
    CHECK(clamped.map.terrain.origin.y == doctest::Approx(-1024.0f));
}

TEST_CASE("editor new map of odd, unequal sides is written and read back") {
    editor::NewMapOptions options;
    options.width_chunks = 5;
    options.depth_chunks = 3;
    options.ground_height = 100.03f; // to the nearest sixteenth
    options.start_time = 21.5 * 3600;
    options.time_gradient = "Textures/Timegradients/timegradient_satur.tga";
    const auto map = editor::flat_native_map(options);
    const auto files = codec::native::write_map(map);
    REQUIRE(files.ok());
    const auto read = codec::native::read_map(*files);
    REQUIRE(read.ok());
    CHECK(read->map.terrain == map.map.terrain);
    CHECK(read->map.terrain.width == 161);
    CHECK(read->map.terrain.height == 97);
    CHECK(read->map.terrain.heights.front() == 100.0f);
    CHECK(read->map.start_time == map.map.start_time);
    CHECK(read->map.time_gradient == map.map.time_gradient);

    options.ground_height = -0.01f; // rounds to zero, which must not be negative
    CHECK(codec::native::write_map(editor::flat_native_map(options)).ok());
}

TEST_CASE("editor new map shapes keep the area in whole chunks") {
    CHECK(editor::shape_map({16, 16}, 1.0f) == editor::MapChunks{16, 16});
    CHECK(editor::shape_map({16, 16}, 16.0f / 9) == editor::MapChunks{21, 12});
    CHECK(editor::shape_map({16, 16}, 9.0f / 16) == editor::MapChunks{12, 21});
    CHECK(editor::shape_map({128, 128}, 2.0f) == editor::MapChunks{128, 64});
    CHECK(editor::shape_map({1, 1}, 3.0f) == editor::MapChunks{2, 1});
    CHECK(editor::shape_map({16, 16}, 0.0f) == editor::MapChunks{16, 16});
    CHECK(editor::map_chunks_metres(16) == doctest::Approx(655.36f));
}

TEST_CASE("editor new map names") {
    CHECK(editor::map_name_problem("new_map") == nullptr);
    CHECK(editor::map_name_problem("") != nullptr);
    CHECK(editor::map_name_problem("a/b") != nullptr);
    CHECK(editor::map_name_problem("..") != nullptr);
    CHECK(editor::map_name_problem("trailing ") != nullptr);
    CHECK(editor::free_map_name([](const std::string&) { return false; }) == "new_map");
    CHECK(editor::free_map_name([](const std::string& n) { return n == "new_map" || n == "new_map_2"; }) ==
          "new_map_3");
}
