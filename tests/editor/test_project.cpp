#include "oe/editor/project.hpp"
#include "oe/editor/test_document.hpp"

#include <doctest/doctest.h>

#include <fstream>

using namespace oe;
using namespace oe::editor;

namespace {

struct TempDir {
    std::filesystem::path path;
    TempDir() : path(std::filesystem::temp_directory_path() / ("oe-test-" + to_string(make_element_id()))) {
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

std::string text_of(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

const model::ModInfo kInfo{"kh_2", "Kr\xc3\xa1lovsk\xc3\xa9 Hradi\xc5\xa1t\xc4\x9b", "0.1.0", "me",
                           "A test."};

} // namespace

TEST_CASE("editor project: a new mod has its folders and a mod.toml that reads back") {
    TempDir dir;
    const auto root = dir.path / "mods" / "kh";
    auto created = Project::create(root, kInfo);
    REQUIRE_MESSAGE(created.ok(), (created.ok() ? std::string() : created.error().message));
    CHECK_FALSE((*created)->read_only());
    CHECK_FALSE((*created)->legacy());
    for (const char* folder : {"Maps", "Prototypes/Vehicles", "Models", "Scripts", "Missions"}) {
        CHECK(std::filesystem::is_directory(root / folder));
    }
    CHECK(text_of(root / ".gitignore") == ".oe-editor/\n.oe-bake/\n");
    const std::string toml = text_of(root / "mod.toml");
    CHECK(toml == write_mod_toml(kInfo));
    CHECK(toml.starts_with("schema = 1\nkind = \"mod\"\nid = \"kh_2\"\n"));

    auto opened = Project::open(root, {});
    REQUIRE(opened.ok());
    CHECK((*opened)->info() == kInfo);
    CHECK((*opened)->state_folder() == (*opened)->folder() / ".oe-editor");

    // A folder that has something in it is not taken over; nor is a bad id or version.
    CHECK_FALSE(Project::create(root, kInfo).ok());
    CHECK_FALSE(Project::create(dir.path / "a", {"no spaces", "n", "1.0.0", "", ""}).ok());
    CHECK_FALSE(Project::create(dir.path / "b", {"ok", "n", "1.0", "", ""}).ok());
    CHECK_FALSE(std::filesystem::exists(dir.path / "a"));
}

TEST_CASE("editor project: broken and newer mod files, and folders that are no mod") {
    TempDir dir;
    CHECK_FALSE(Project::open(dir.path / "missing", {}).ok());
    CHECK_FALSE(Project::open(dir.path, {}).ok()); // empty: neither kind of mod
    std::ofstream(dir.path / "mod.toml", std::ios::binary) << "schema = \n";
    const auto broken = Project::open(dir.path, {});
    REQUIRE_FALSE(broken.ok());
    CHECK(broken.error().message.starts_with("mod.toml: line "));
    CHECK(text_of(dir.path / "mod.toml") == "schema = \n"); // never touched

    std::ofstream(dir.path / "mod.toml") << "schema = 9\nkind = \"mod\"\nid = \"x\"\nnew_thing = 1\n";
    const auto newer = Project::open(dir.path, {});
    REQUIRE(newer.ok());
    CHECK((*newer)->read_only());
    CHECK((*newer)->info().id == "x");
}

TEST_CASE("editor project: a legacy mod folder is read only and nothing is written into it") {
    TempDir dir;
    const auto mod = dir.path / "Old Mod";
    std::filesystem::create_directories(mod / "prototypes");
    std::ofstream(mod / "E4MOD.info")
        << "<e4mod><mod name=\"Old\" author=\"a\" major=\"1\" minor=\"3\"/></e4mod>";
    auto p = Project::open(mod, dir.path / "cache");
    REQUIRE_MESSAGE(p.ok(), (p.ok() ? std::string() : p.error().message));
    CHECK((*p)->legacy());
    CHECK((*p)->read_only());
    CHECK((*p)->info().name == "Old");
    CHECK((*p)->info().version.empty()); // major and minor are the game version it needs
    CHECK((*p)->state_folder().parent_path() == dir.path / "cache");
    CHECK_FALSE((*p)->open_document(std::make_unique<TestDocument>(), "x.oetest").ok());
    CHECK_FALSE(std::filesystem::exists(mod / ".oe-editor"));
}

TEST_CASE("editor project: documents recover from under the project") {
    TempDir dir;
    const auto root = dir.path / "mod";
    std::filesystem::path file;
    Bytes left;
    {
        auto p = Project::create(root, kInfo);
        REQUIRE(p.ok());
        std::filesystem::create_directories(root / "Maps" / "town");
        auto d = (*p)->open_document(std::make_unique<TestDocument>(), "Maps/town/markers.oetest");
        REQUIRE_MESSAGE(d.ok(), (d.ok() ? std::string() : d.error().message));
        file = (*d)->file();
        CHECK(*(*p)->open_document(std::make_unique<TestDocument>(), "Maps/town/markers.oetest") == *d);
        CHECK_FALSE((*p)->open_document(std::make_unique<TestDocument>(), "../out.oetest").ok());
        (*d)->history().push(add_marker({make_element_id(), "kept", 1, 2}));
        left = (*d)->document().write();
    } // closed without saving, as after a crash
    CHECK(std::filesystem::exists(root / ".oe-editor" / "recovery" / "Maps" / "town" / "markers.oetest" /
                                  "journal.bin"));
    CHECK_FALSE(std::filesystem::exists(root / "Maps" / "town" / ".oe-editor"));

    auto p = Project::open(root, {});
    REQUIRE(p.ok());
    auto d = (*p)->open_document(std::make_unique<TestDocument>(), "Maps/town/markers.oetest");
    REQUIRE(d.ok());
    CHECK((*d)->file() == file);
    REQUIRE((*d)->recovery_available());
    (*d)->recover();
    CHECK((*d)->document().write() == left);
    CHECK((*d)->save().ok());
}

TEST_CASE("editor project: only a listed legacy mod may be written, and the game's folder never") {
    TempDir dir;
    const auto game = dir.path / "game";
    const auto data = game / "Data";
    const auto kh = game / "Mods" / "kh";
    const auto other = game / "Mods" / "bferf";
    for (const auto& folder : {data / "Prototypes", kh, other}) {
        std::filesystem::create_directories(folder);
    }
    std::ofstream(game / "Em4.exe") << "x";
    const auto utf8 = [](const std::filesystem::path& p) {
        const std::u8string s = p.u8string();
        return std::string(s.begin(), s.end());
    };
    const std::vector<std::string> listed{utf8(kh), utf8(game), utf8(data), utf8(data / "Prototypes")};

    CHECK(legacy_write_refusal(kh, data, listed).empty());
    CHECK(legacy_write_refusal(kh, {}, listed).empty());
    CHECK(legacy_write_refusal(other, data, listed).find("not listed") != std::string::npos);
    CHECK_FALSE(legacy_write_refusal(kh, data, {}).empty());

    // The game is refused though listed, also when the editor was not told where it is.
    for (const auto& folder : {game, data}) {
        CHECK(legacy_write_refusal(folder, data, listed).find("game's own") != std::string::npos);
        CHECK(legacy_write_refusal(folder, {}, listed).find("game's own") != std::string::npos);
    }
    CHECK(legacy_write_refusal(data / "Prototypes", data, listed).find("game's own") != std::string::npos);
}
