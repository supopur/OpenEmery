// Every prototype of the base game and the test mods converts to a native prototype and back to
// the same model data (D-115): the property tree, the lamps, and what the engine derives from them
// (fire data). Reads only; needs OE_GAME_DIR, skipped otherwise. Mods are looked for in
// OE_MODS_DIR, or else in reference/mods next to the game, and skipped if missing.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>

using namespace oe;

namespace {

std::filesystem::path mods_dir() {
    if (const char* d = std::getenv("OE_MODS_DIR")) {
        return d;
    }
    return std::filesystem::path(std::getenv("OE_GAME_DIR")).parent_path().parent_path() / "mods";
}

struct Totals {
    std::size_t prototypes = 0, with_lamps = 0, lamps = 0, failed = 0, differences = 0;
};

Totals round_trip(const std::filesystem::path& dir) {
    Totals t;
    auto mount = vfs::DirectoryMount::open(dir);
    if (!mount.ok()) {
        return t;
    }
    vfs::Vfs v;
    v.add_mount("base", std::move(*mount));
    for (const auto& rel : v.list()) {
        const std::string folded = vfs::fold_case(rel);
        if (!folded.starts_with("prototypes") || !folded.ends_with(".e4p")) {
            continue;
        }
        auto data = v.read(rel);
        REQUIRE(data.ok());
        auto doc = codec::legacy::read_e4p(*data);
        if (!doc.ok()) {
            ++t.failed; // counted by the e4p tests
            continue;
        }
        ++t.prototypes;
        const model::PrototypeDefinition converted = codec::legacy::convert_prototype(*doc, rel);
        const model::PropertyNode* proto = doc->root.child("Prototype");
        const std::vector<model::Light> lamps =
            proto ? codec::legacy::read_lights(*proto) : std::vector<model::Light>{};
        t.with_lamps += lamps.empty() ? 0 : 1;
        t.lamps += lamps.size();

        const std::string text = codec::native::write_prototype(converted);
        std::vector<std::string> warnings;
        auto back = codec::native::read_prototype(text, &warnings);
        bool same = back.ok() && warnings.empty() && back->lamps == lamps && back->tree == converted.tree &&
                    codec::native::write_prototype(*back) == text;
        if (same && proto) {
            // Only <lights> left the tree, and what the engine derives from it is unchanged.
            const model::PropertyNode* kept = back->tree.root.child("Prototype");
            const std::size_t lights = proto->child("lights") ? 1 : 0;
            same = kept && kept->children.size() + lights == proto->children.size() &&
                   codec::legacy::fire_prototype(back->tree) == codec::legacy::fire_prototype(*doc);
        }
        if (!same && ++t.differences <= 10) {
            MESSAGE(dir.string(), ": ", rel, " does not round-trip",
                    back.ok() ? "" : (" (" + back.error().message + ")"));
        }
    }
    MESSAGE(dir.string(), ": ", t.prototypes, " prototypes, ", t.with_lamps, " with lamps (", t.lamps,
            " lamps), ", t.failed, " unreadable, ", t.differences, " differ");
    return t;
}

} // namespace

TEST_CASE("native prototypes of the base game round-trip" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const Totals t = round_trip(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    CHECK(t.prototypes > 4000);
    CHECK(t.differences == 0);
}

TEST_CASE("native prototypes of the test mods round-trip" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    for (const char* folder : {"BFERF v1.0.2", "Kralovske Hradiste mod"}) {
        if (!std::filesystem::exists(mods_dir() / folder)) {
            MESSAGE(folder, " missing, skipped");
            continue;
        }
        CAPTURE(folder);
        const Totals t = round_trip(mods_dir() / folder);
        CHECK(t.prototypes > 0);
        CHECK(t.differences == 0);
    }
}
