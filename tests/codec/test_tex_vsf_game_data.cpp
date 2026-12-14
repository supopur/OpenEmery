// The original game's raw textures and shader libraries read completely, with
// the counts documented in docs/formats/tex.md and vsf.md.
// Needs OE_GAME_DIR; skipped otherwise.

#include "oe/codec/legacy/tex.hpp"
#include "oe/codec/legacy/vsf.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace {

oe::vfs::Vfs base_game() {
    auto mount = oe::vfs::DirectoryMount::open(std::filesystem::path(std::getenv("OE_GAME_DIR")) / "Data");
    REQUIRE(mount.ok());
    oe::vfs::Vfs vfs;
    vfs.add_mount("base", std::move(*mount));
    return vfs;
}

} // namespace

TEST_CASE("base game raw textures" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto vfs = base_game();
    struct Expected {
        const char* path;
        std::uint32_t side;
        oe::model::PixelFormat format;
        std::uint16_t flags;
    };
    for (const auto& e : {Expected{"basedata/PlainWhite.tex", 4, oe::model::PixelFormat::Rgba8, 1},
                          Expected{"basedata/VColors_nos3tc.tex", 64, oe::model::PixelFormat::Rgba8, 0},
                          Expected{"Textures/perlinnoise.tex", 256, oe::model::PixelFormat::Rgba8, 1},
                          Expected{"Textures/floor_nos3tc.tex", 513, oe::model::PixelFormat::R16, 0}}) {
        CAPTURE(e.path);
        auto data = vfs.read(e.path);
        REQUIRE(data.ok());
        TexInfo info;
        auto t = read_tex(*data, &info);
        REQUIRE(t.ok());
        CHECK(t->width == e.side);
        CHECK(t->height == e.side);
        CHECK(t->format == e.format);
        CHECK(info.flags == e.flags);
    }
    auto floor = read_tex(*vfs.read("Textures/floor_nos3tc.tex"));
    REQUIRE(floor.ok());
    for (std::size_t i = 0; i < floor->data.size(); i += 2) {
        REQUIRE((floor->data[i] | (floor->data[i + 1] << 8)) == 20000);
    }
}

TEST_CASE("base game shader libraries" * doctest::skip(std::getenv("OE_GAME_DIR") == nullptr)) {
    using namespace oe::codec::legacy;
    auto vfs = base_game();
    struct Expected {
        const char* path;
        std::size_t shaders, effects, vertex_programs;
    };
    for (const auto& e : {Expected{"shader.vsf", 197, 101, 17}, Expected{"basedata/dynlight.vsf", 30, 72, 34}}) {
        CAPTURE(e.path);
        auto data = vfs.read(e.path);
        REQUIRE(data.ok());
        auto doc = read_vsf(*data);
        REQUIRE_MESSAGE(doc.ok(), (doc.ok() ? "" : doc.error().message));
        std::size_t shaders = 0, effects = 0, vertex_programs = 0, glsl = 0;
        for (const auto& block : doc->root.children) {
            CHECK(block.get_string("name").has_value() == (block.name != "CONSTANTS"));
            shaders += block.name == "SHADER" ? 1 : 0;
            effects += block.name == "EFFECT" ? 1 : 0;
            for (const auto& p : block.properties) {
                const auto& v = std::get<std::string>(p.value);
                vertex_programs += p.key.rfind("vertexprogram", 0) == 0 && v.rfind("!!VP", 0) == 0 ? 1 : 0;
                glsl += v.find("void main(") != std::string::npos ? 1 : 0;
            }
        }
        CHECK(shaders == e.shaders);
        CHECK(effects == e.effects);
        CHECK(vertex_programs == e.vertex_programs);
        MESSAGE(glsl << " GLSL programs");
    }

    auto doc = read_vsf(*vfs.read("shader.vsf"));
    REQUIRE(doc.ok());
    const auto& blocks = doc->root.children;
    auto terrain = std::find_if(blocks.begin(), blocks.end(), [](const auto& b) {
        return b.name == "EFFECT" && b.get_string("name") == "Terrain";
    });
    REQUIRE(terrain != blocks.end());
    CHECK(*terrain->get_string("FALLBACK(GLSL)") == "Terrain3StageShadowsGLSL");
    CHECK(*terrain->get_string("FALLBACK(2 pass Shadows)") == "Terrain,DepthTest");
    CHECK(*doc->root.get_string("PLATFORM") == "opengl");
}
