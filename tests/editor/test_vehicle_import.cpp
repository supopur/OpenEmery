// The same path as opening a legacy vehicle in the editor, saving it, then opening its native file.
// Check every vehicle-folder asset, including the individual child prototypes. No disk writes.
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/editor/prototype_document.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

namespace {
using namespace oe;
namespace fs = std::filesystem;
namespace legacy = codec::legacy;
namespace native = codec::native;

void check_vehicles(const fs::path& folder) {
    auto mounted = vfs::DirectoryMount::open(folder);
    REQUIRE(mounted.ok());
    vfs::Vfs files;
    files.add_mount("vehicles", std::move(*mounted));
    const legacy::FileReader read = [&](const std::string& path) -> std::optional<Bytes> {
        // Force the original even in a project that already has some conversions.
        if (vfs::fold_case(path).ends_with(native::kPrototypeExtension)) {
            return std::nullopt;
        }
        auto bytes = files.read(path);
        if (!bytes) {
            return std::nullopt;
        }
        return std::move(*bytes);
    };
    std::size_t count = 0, doors = 0, children = 0;
    for (const auto& path : files.list()) {
        const auto key = vfs::fold_case(path);
        if (!key.starts_with("prototypes/vehicles/") || !key.ends_with(".e4p")) {
            continue;
        }
        CAPTURE(path);
        auto opened = legacy::open_prototype(read, path);
        REQUIRE_MESSAGE(opened.ok(), (opened.ok() ? "" : opened.error().message));
        REQUIRE_FALSE(opened->native);
        editor::PrototypeDocument imported;
        imported.assign(std::move(opened->definition));
        const auto& original = imported.definition();
        auto unit = legacy::unit_prototype(original.tree);
        ++count;
        doors += unit.doors.size();
        children += unit.children.size();

        const auto text = imported.write();
        editor::PrototypeDocument reopened;
        REQUIRE(reopened.read(text).ok());
        CHECK(reopened.warnings().empty());
        CHECK(reopened.write() == text);
        CHECK(reopened.definition().tree == original.tree);
        CHECK(reopened.lamps() == original.lamps);
        CHECK(native::write_light_setup(reopened.setup()) == native::write_light_setup(original.setup));

        const auto baked = native::bake_prototype(reopened.definition());
        REQUIRE(baked.ok());
        auto loaded = legacy::read_prototype_source([&](const std::string& name) -> std::optional<Bytes> {
            if (name == native::baked_prototype_path(path)) {
                return *baked;
            }
            return std::nullopt;
        }, path);
        REQUIRE(loaded.ok());
        CHECK(loaded->tree == original.tree);
        CHECK(loaded->lamps == original.lamps);
        CHECK(native::write_light_setup(loaded->setup) == native::write_light_setup(original.setup));
        const auto back = legacy::unit_prototype(loaded->tree);
        CHECK(back.children == unit.children);
        CHECK(back.commands == unit.commands);
        REQUIRE(back.doors.size() == unit.doors.size());
        for (std::size_t i = 0; i < unit.doors.size(); ++i) {
            CHECK(back.doors[i].position == unit.doors[i].position);
            CHECK(back.doors[i].use == unit.doors[i].use);
            CHECK(back.doors[i].entrance == unit.doors[i].entrance);
        }
    }
    const auto name = folder.filename().u8string();
    MESSAGE(std::string(name.begin(), name.end()), ": ", count, " vehicle-folder prototypes, ", doors,
            " doors, ", children, " child entries");
    CHECK(count > 0);
    CHECK(doors > 0);
    CHECK(children > 0);
}
} // namespace

TEST_CASE("editor vehicles preserve doors, child attachments, commands and lights through native save and bake" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const fs::path game = std::getenv("OE_GAME_DIR");
    check_vehicles(game / "Data");
    const char* configured = std::getenv("OE_MODS_DIR");
    const auto mods = configured ? fs::path(configured) : game.parent_path().parent_path() / "mods";
    for (const auto* mod : {"BFERF v1.0.2", "Kralovske Hradiste mod"}) {
        if (fs::is_directory(mods / mod)) {
            check_vehicles(mods / mod);
        }
    }
}
