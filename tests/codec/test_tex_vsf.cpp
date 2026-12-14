// Vision raw textures (.tex) and shader libraries (.vsf) on synthetic data.

#include "oe/codec/legacy/tex.hpp"
#include "oe/codec/legacy/vsf.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::codec::legacy;

namespace {

Bytes tex_file(std::uint16_t w, std::uint16_t h, std::uint8_t subtype, std::uint8_t bpp, std::uint16_t flags) {
    Bytes b = {static_cast<std::uint8_t>(w), static_cast<std::uint8_t>(w >> 8),
               static_cast<std::uint8_t>(h), static_cast<std::uint8_t>(h >> 8),
               static_cast<std::uint8_t>(flags), 0, subtype, 1, 0, 0, 0, bpp, 0, 0, 0, 0, 0, 'V', 'T'};
    for (std::size_t i = 0; i < std::size_t{w} * h * (bpp / 8u); ++i) {
        b.push_back(static_cast<std::uint8_t>(i));
    }
    return b;
}

Bytes text_bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

} // namespace

TEST_CASE("tex: 24-bit pixels become RGBA, stored as B, G, R") {
    TexInfo info;
    auto t = read_tex(tex_file(2, 1, 1, 24, 1), &info);
    REQUIRE(t.ok());
    CHECK(info.flags == 1);
    CHECK(t->format == model::PixelFormat::Rgba8);
    CHECK(t->width == 2);
    CHECK(t->data == Bytes{2, 1, 0, 255, 5, 4, 3, 255});
}

TEST_CASE("tex: 16-bit files are R16") {
    auto t = read_tex(tex_file(3, 2, 9, 16, 0));
    REQUIRE(t.ok());
    CHECK(t->format == model::PixelFormat::R16);
    CHECK(t->data.size() == 12);
    CHECK(t->data[0] == 0);
    CHECK(t->data[11] == 11);
}

TEST_CASE("tex: unknown or inconsistent headers are refused") {
    CHECK_FALSE(read_tex(tex_file(2, 2, 9, 24, 0)).ok()); // sub-type does not match depth
    CHECK_FALSE(read_tex(tex_file(2, 2, 1, 32, 0)).ok());
    CHECK_FALSE(read_tex(tex_file(2, 2, 1, 24, 2)).ok());
    CHECK_FALSE(read_tex(tex_file(0, 2, 1, 24, 0)).ok());
    Bytes b = tex_file(2, 2, 1, 24, 0);
    b.pop_back();
    CHECK_FALSE(read_tex(b).ok());
    b = tex_file(2, 2, 1, 24, 0);
    b[17] = 'X';
    CHECK_FALSE(read_tex(b).ok());
    b = tex_file(2, 2, 1, 24, 0);
    b[13] = 1;
    CHECK_FALSE(read_tex(b).ok());
    CHECK_FALSE(read_tex(Bytes(5, 0)).ok());
}

TEST_CASE("vsf: every construct") {
    const std::string text = "// header comment\r\n"
                             "FILEVERSION = 1.5.0.0;\r\n"
                             "CONSTANTS {\r\n  c[64] = 1.0,-1.0;\r\n}\r\n"
                             "/* block\r\ncomment */\r\n"
                             "SHADER fire core {\r\n"
                             "  blendfunc = one,one_minus_src_color;\r\n"
                             "  exclude = \"e3_noshadow;GF1\";\r\n"
                             "  texturematrix = 1,0,\r\n    0,1;\r\n"
                             "  STAGE 1 = {\r\n  }\r\n"
                             "  STAGE 2 = {\r\n    envmode = modulate2x;\r\n  }\r\n"
                             "  vertexprogram={\r\n\t!!VP1.0\r\n\tMOV R8, v[TEX0] ;\r\n  }\r\n"
                             "  fragmentshader=$SOURCECODETAG{\r\nvoid main() { gl_FragColor = vec4(1); }\r\n"
                             "  }$SOURCECODETAG\r\n"
                             "}\r\n"
                             "EFFECT Terrain {\r\n  DESCRIPTION = {};\r\n"
                             "  FALLBACK(2 pass Shadows)={Terrain,DepthTest};\r\n}\r\n";
    auto doc = read_vsf(text_bytes(text));
    REQUIRE_MESSAGE(doc.ok(), (doc.ok() ? "" : doc.error().message));
    const auto& root = doc->root;
    CHECK(*root.get_string("FILEVERSION") == "1.5.0.0");
    REQUIRE(root.children.size() == 3);
    CHECK(*root.children[0].get_string("c[64]") == "1.0,-1.0");

    const auto& shader = root.children[1];
    CHECK(shader.name == "SHADER");
    CHECK(*shader.get_string("name") == "fire core");
    CHECK(*shader.get_string("exclude") == "\"e3_noshadow;GF1\"");
    CHECK(*shader.get_string("texturematrix") == "1,0,\r\n    0,1");
    REQUIRE(shader.children.size() == 2);
    CHECK(shader.children[0].name == "STAGE");
    CHECK(*shader.children[1].get_string("name") == "2");
    CHECK(*shader.children[1].get_string("envmode") == "modulate2x");
    CHECK(*shader.get_string("vertexprogram") == "!!VP1.0\r\n\tMOV R8, v[TEX0] ;");
    CHECK(*shader.get_string("fragmentshader") == "void main() { gl_FragColor = vec4(1); }");

    const auto& effect = root.children[2];
    CHECK(*effect.get_string("DESCRIPTION") == "");
    CHECK(*effect.get_string("FALLBACK(2 pass Shadows)") == "Terrain,DepthTest");
}

TEST_CASE("vsf: malformed libraries fail with a line number") {
    for (const char* bad : {"SHADER a {\n  x = 1;\n", "x = 1\n", "}\n", "SHADER a {\n  code=$SOURCECODETAG{ x\n}\n",
                            "/* open", "SHADER a {\n  x = {1;\n}\n", "= 1;"}) {
        auto doc = read_vsf(text_bytes(bad));
        CHECK_FALSE(doc.ok());
        if (!doc.ok()) {
            CHECK(doc.error().message.find("line") != std::string::npos);
        }
    }
}
