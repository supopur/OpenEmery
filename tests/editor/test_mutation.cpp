// The editor's readers against damaged input: seeded mutations of good files must end in a value or
// an error, never in a crash. Worth most under AddressSanitizer.

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/editor/asset_index.hpp"
#include "oe/editor/map_document.hpp"

#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

using namespace oe;

namespace {

Bytes bytes_of(std::string_view text) {
    return Bytes(text.begin(), text.end());
}

// Calls `read` with `rounds` damaged copies of `good`: bytes changed, runs cut out or repeated, the
// end cut off. The same ones on every run.
template <typename Fn> void damaged(const Bytes& good, unsigned rounds, Fn&& read) {
    std::mt19937 random(20261216);
    const auto below = [&](std::size_t n) { return n ? random() % n : 0; };
    for (unsigned round = 0; round < rounds; ++round) {
        Bytes data = good;
        for (std::size_t edits = 1 + below(4); edits > 0 && !data.empty(); --edits) {
            const std::size_t at = below(data.size());
            const std::size_t run = 1 + below(std::min<std::size_t>(data.size() - at, 16));
            const auto from = data.begin() + static_cast<std::ptrdiff_t>(at);
            switch (below(5)) {
            case 0:
                data[at] = static_cast<std::uint8_t>(random());
                break;
            case 1: // a count or length made huge
                for (std::size_t i = at; i < std::min(at + 4, data.size()); ++i) {
                    data[i] = 0xff;
                }
                break;
            case 2:
                data.erase(from, from + static_cast<std::ptrdiff_t>(run));
                break;
            case 3: {
                const Bytes copy(from, from + static_cast<std::ptrdiff_t>(run));
                data.insert(data.begin() + static_cast<std::ptrdiff_t>(below(data.size())), copy.begin(),
                            copy.end());
                break;
            }
            default:
                data.resize(at);
                break;
            }
        }
        read(data);
    }
}

} // namespace

TEST_CASE("editor mutation: damaged TOML is an error, not a crash") {
    const Bytes good = bytes_of("# a mod\nformat = 1\n[mod]\nid = \"abc\"\nname = 'A \\u00e9'\n"
                                "list = [1, 2.5, true, {a = \"b\"}]\n[[mod.dep]]\nx = -3\n");
    REQUIRE(codec::native::parse_toml(std::string(good.begin(), good.end())));
    damaged(good, 3000, [](const Bytes& data) {
        const auto table = codec::native::parse_toml(std::string(data.begin(), data.end()));
        if (table) {
            static_cast<void>(codec::native::write_toml(*table));
        }
    });
}

TEST_CASE("editor mutation: TOML outside ASCII is read in strings and comments only") {
    const auto ok = codec::native::parse_toml("# caf\u00e9\na = \"\u00e9\\\"\u00e9\"\nb = '\u00e9'\n"
                                              "c = \"\"\"\n\u00e9 \"\" \u00e9\"\"\"\"\nd = '''\u00e9'''\n");
    REQUIRE(ok);
    CHECK(ok->get_string("a") == "\u00e9\"\u00e9");
    CHECK_FALSE(codec::native::parse_toml("a = 1 \u00e9"));
    CHECK_FALSE(codec::native::parse_toml("\u00e9 = 1"));
    CHECK_FALSE(codec::native::parse_toml("[[.dep]]\n"));
}

TEST_CASE("editor mutation: a damaged asset cache is an error, not a crash") {
    editor::AssetIndex index;
    for (int i = 0; i < 5; ++i) {
        editor::Asset a;
        a.kind = model::AssetKind::Prototype;
        a.path = "Prototypes/p" + std::to_string(i) + ".e4p";
        a.references = {"Models/a.v3o", "mod:Prototypes/p0.e4p"};
        a.broken = i == 4;
        a.problem = i == 4 ? "cut short" : "";
        index.add(std::move(a));
    }
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "oe-mutated-assets.bin";
    REQUIRE(index.save(file));
    const auto loaded = editor::AssetIndex::load(file);
    REQUIRE(loaded);
    CHECK(loaded->assets()[4].problem == "cut short");
    Bytes good;
    {
        std::ifstream in(file, std::ios::binary);
        good.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    damaged(good, 1500, [&](const Bytes& data) {
        std::ofstream(file, std::ios::binary | std::ios::trunc)
            .write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        static_cast<void>(editor::AssetIndex::load(file));
    });
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

TEST_CASE("editor mutation: damaged mod descriptions and asset references are errors, not crashes") {
    const Bytes info = bytes_of("<?xml version=\"1.0\"?>\n<mod><name>A</name><author>B</author>"
                                "<version major=\"1\" minor=\"3\"/></mod>\n");
    damaged(info, 2000,
            [](const Bytes& data) { static_cast<void>(codec::legacy::read_legacy_mod_info(data)); });
    const Bytes model = bytes_of("[VNUM=1.72]\n[BITMAPS]\n1 wall.dds\n[VERTICES]\n1 0 0 0\n");
    damaged(model, 2000, [](const Bytes& data) {
        for (std::size_t k = 0; k < model::kAssetKinds; ++k) {
            static_cast<void>(codec::legacy::asset_references(static_cast<model::AssetKind>(k), data));
        }
    });
}

// The map reader and the document on a real map: needs the game.
TEST_CASE("editor mutation: a damaged map is an error or a document, not a crash" *
          doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    const char* game = std::getenv("OE_GAME_DIR");
    std::ifstream in(std::filesystem::path(game) / "Data" / "Maps" / "m17.e4m", std::ios::binary);
    const Bytes good{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    REQUIRE_FALSE(good.empty());
    editor::MapDocument document;
    REQUIRE(document.read(good));
    CHECK(document.count(editor::MapLayer::Houses) > 0);
    for (const auto& e : document.elements()) {
        static_cast<void>(document.properties(e.id));
    }
    damaged(good, 150, [](const Bytes& data) {
        editor::MapDocument damaged_document;
        if (damaged_document.read(data)) {
            for (const auto& e : damaged_document.elements()) {
                static_cast<void>(damaged_document.properties(e.id));
            }
        }
    });
}
