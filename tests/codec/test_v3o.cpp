#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/v3o.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;
using namespace oe::codec::legacy;

namespace {

Bytes bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

// A quad of two triangles, as the original exporter writes it.
const std::string kQuad = "[VNUM=1.43]\r\n"
                          "// <OPTIONS>\r\n"
                          "// Exporter: vMax\r\n"
                          "// </OPTIONS>\r\n"
                          "[NUMSURFACES=1]\r\n"
                          "[NUMVERTICES=4]\r\n"
                          "SRF, 19 - Default, 0, 0, 0, floor.dds, 517, 2, 0, 0, , 0, 1, 0, 0, 0, 0, 0, 0\r\n"
                          "D, 0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\r\n"
                          "D, 100, 0, 0, 0, 0, 256, 1024, 0, 0, 0, 0, 0\r\n"
                          "D, 100, 100, 0, 0, 0, 256, 1024, 1024, 0, 0, 0, 0\r\n"
                          "D, 0, 100, 0, 0, 0, 256, 0, 1024, 0, 0, 0, 1\r\n"
                          "P, 3, 1, 2, 3, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\r\n"
                          "P, 3, 1, 3, 4, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\r\n"
                          "BOX, 0, 0, 0, 1, 1, 0\r\n"
                          "N, 0, 0, 0, 2\r\n"
                          "CBOX, 0.000, 0.000, 0.000, 1.000, 1.000, 0.000\r\n";

} // namespace

TEST_CASE("Blender cutout surfaces allow translucent covers without losing the cutout fallback") {
    auto mesh = read_v3o(bytes("[Exporter=Blender2v3o]\n" + kQuad));
    REQUIRE(mesh.ok());
    const auto& extra = mesh->materials.at(0).extra;
    CHECK(extra.get_int("srf7").value_or(-1) == 2);
    CHECK(extra.get_int("infer_opacity").value_or(0) == 1);
}

TEST_CASE("rigid model: materials, vertices, triangles, bounds") {
    std::vector<std::string> warnings;
    auto mesh = read_v3o(bytes(kQuad), &warnings);
    REQUIRE(mesh.ok());
    CHECK(warnings.empty());
    REQUIRE(mesh->materials.size() == 1);
    CHECK(mesh->materials[0].name == "19 - Default");
    CHECK_FALSE(mesh->materials[0].extra.get_int("infer_opacity").has_value());
    CHECK(mesh->materials[0].texture == "floor.dds");
    CHECK(*mesh->materials[0].extra.get_int("srf6") == 517);
    CHECK(*mesh->materials[0].extra.get_string("srf10") == "");
    REQUIRE(mesh->vertices.size() == 4);
    CHECK(mesh->vertices[2].position == Vec3{1, 1, 0});
    CHECK(mesh->vertices[2].normal == Vec3{0, 0, 1});
    CHECK(mesh->vertices[2].uv == Vec2{1, 1});
    REQUIRE(mesh->triangles.size() == 2);
    CHECK(mesh->triangles[1].vertices == std::array<std::uint32_t, 3>{0, 2, 3});
    CHECK(mesh->triangles[1].material == 0);
    CHECK(mesh->bounds.max == Vec3{1, 1, 0});
    CHECK(mesh->sphere_radius == 2.0f);
    CHECK(*mesh->metadata.get_string("format_version") == "1.43");
    CHECK(*mesh->metadata.get_string("Exporter") == "vMax");
    CHECK(mesh->bones.empty());
    CHECK(mesh->skin.empty());
}

TEST_CASE("line endings: CRLF, LF and lone CR read the same") {
    std::string lf = kQuad, cr = kQuad;
    std::erase(lf, '\r');
    for (std::size_t p; (p = cr.find("\r\n")) != std::string::npos;) {
        cr.erase(p + 1, 1);
    }
    auto a = read_v3o(bytes(kQuad));
    auto b = read_v3o(bytes(lf));
    auto c = read_v3o(bytes(cr));
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    REQUIRE(c.ok());
    CHECK(*a == *b);
    CHECK(*a == *c);
}

TEST_CASE("skinned model: first bone uses D, further bones use BP") {
    const std::string src = "[VNUM=1.43]\n[SKELETAL]\n[BLENDED]\n"
                            "SRF, m, 0, 0, 0, t.dds, 517, 0, 0, 0, , 0, 0, 0, 0, 0, 0, 0, 0\n"
                            "D, 100, 0, 0, 256, 0, 0, 0, 0, 0, 0, 0, 0\n"
                            "D, 200, 0, 0, 256, 0, 0, 0, 0, 0, 0, 0, 0\n"
                            "D, 300, 0, 0, 256, 0, 0, 0, 0, 0, 0, 0, 0\n"
                            "BP, -50, 0, 0, 0, 256, 0, 2, 2\n"
                            "P, 3, 1, 2, 3, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n"
                            "K, root, 0, 0, 2, 0, 0, 0, 300, 0, 0, 16384, 0, 0, 0, 0, 16384, 0, 0, 0, 0, 16384, 0, "
                            "0, 0, 0, 16384, 0, 0, 0, 0, 0, 0, 0, 0, 2, 1, 1024, 2, 512, \n"
                            "K, arm, 1, 0, 0, 0, 0, 0, 300, 0, 0, 16384, 0, 0, 0, 0, 16384, 0, 0, 0, 0, 16384, 0, "
                            "0, 0, 0, 16384, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 512, 3, 1024\n"
                            "BOX, 0, 0, 0, 3, 0, 0\nN, 0, 0, 0, 3\nCBOX, 0.0, 0.0, 0.0, 3.0, 0.0, 0.0\n";
    std::vector<std::string> warnings;
    auto mesh = read_v3o(bytes(src), &warnings);
    REQUIRE(mesh.ok());
    CHECK(warnings.empty());
    REQUIRE(mesh->bones.size() == 2);
    CHECK(mesh->bones[0].parent == -1);
    CHECK(mesh->bones[1].parent == 0);
    CHECK(mesh->bones[1].name == "arm");
    CHECK(mesh->bones[0].transform == Mat4::identity());
    CHECK(mesh->bones[0].local_bounds.max == Vec3{3, 0, 0});
    REQUIRE(mesh->skin.size() == 3);
    // Vertex 2: bone 0 (first in K order) at its D position, bone 1 at its BP position.
    REQUIRE(mesh->skin[1].size() == 2);
    CHECK(mesh->skin[1][0].bone == 0);
    CHECK(mesh->skin[1][0].weight == 0.5f);
    CHECK(mesh->skin[1][0].local_position == Vec3{2, 0, 0});
    CHECK(mesh->skin[1][1].bone == 1);
    CHECK(mesh->skin[1][1].local_position == Vec3{-0.5f, 0, 0});
    CHECK(mesh->skin[1][1].local_normal == Vec3{0, 1, 0});
    REQUIRE(mesh->skin[2].size() == 1);
    CHECK(mesh->skin[2][0].bone == 1);
    CHECK(mesh->skin[2][0].local_position == Vec3{3, 0, 0});
}

TEST_CASE("morph animation: keys grouped by name, offsets and normals") {
    std::string src = kQuad;
    src += "M, open0, 300\r\n"
           "A, 2, 0, 0, 50, 0, 256, 0\r\n"
           "M, open1, 1\r\n"
           "M,wave0,100\r\n"
           "A,1,10,0,0,256,0,0\r\n";
    auto mesh = read_v3o(bytes(src));
    REQUIRE(mesh.ok());
    REQUIRE(mesh->morph_animations.size() == 2);
    const auto& open = mesh->morph_animations[0];
    CHECK(open.name == "open");
    REQUIRE(open.keys.size() == 2);
    CHECK(open.keys[0].duration_ms == 300);
    REQUIRE(open.keys[0].vertices.size() == 1);
    CHECK(open.keys[0].vertices[0].vertex == 1);
    CHECK(open.keys[0].vertices[0].position_offset == Vec3{0, 0, 0.5f});
    CHECK(open.keys[0].vertices[0].normal == Vec3{0, 1, 0});
    CHECK(open.keys[1].vertices.empty());
    CHECK(mesh->morph_animations[1].name == "wave");
    CHECK(mesh->morph_animations[1].keys[0].vertices[0].position_offset == Vec3{0.1f, 0, 0});
}

TEST_CASE("mod quirks are tolerated and reported") {
    std::string src = "\n\n[(C) - Some Mod Team]\r\n"
                      "[Exporter=Blender2v3o]\n"
                      "Copyright line without comment\n"
                      "SRF, m, 0, 0, 0, t.png, 517, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0\n"
                      "D, 0, 0, 0, 0, 0, 256000000, 0, 0, 0, 0, 0, 0,\n" // trailing comma, huge normal
                      "D, 100, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                      "D, 0, 100, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                      "s\n"
                      "P, 3, 1, 2, 3, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n"
                      "P, 3, 1, 2, 9, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n" // bad index
                      "P, 3, 1, 2, 3, 0, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n" // bad surface
                      "CBOX -1.0, 0.0, 0.0, 1.0, 1.0, 0.0\n"                           // missing comma
                      "CBOX, 9, 9, 9, 9, 9, 9\n"                                         // repeated
                      "M, a0, 10\n"
                      "A, 1, 0, 0";                                                      // cut off at EOF
    src.append(16, '\0');                                                                // zero padding
    std::vector<std::string> warnings;
    auto mesh = read_v3o(bytes(src), &warnings);
    REQUIRE(mesh.ok());
    CHECK(mesh->vertices.size() == 3);
    CHECK(mesh->vertices[0].normal == Vec3{0, 0, 1}); // normalized
    CHECK(mesh->triangles.size() == 2);
    CHECK(mesh->triangles[1].material == 0);
    CHECK(mesh->bounds.min == Vec3{-1, 0, 0});
    CHECK(mesh->materials.at(0).extra.get_int("infer_opacity").value_or(0) == 1);
    CHECK(*mesh->metadata.get_string("exporter") == "Exporter=Blender2v3o");
    CHECK(mesh->morph_animations.at(0).keys.at(0).vertices.empty());

    std::string all;
    for (const auto& w : warnings) {
        all += w + "\n";
    }
    CHECK(all.find("unknown line skipped (line 5, 2 times)") != std::string::npos);
    CHECK(all.find("triangle with a vertex index out of range skipped") != std::string::npos);
    CHECK(all.find("surface index out of range") != std::string::npos);
    CHECK(all.find("malformed A record skipped") != std::string::npos);
    CHECK(all.find("zero bytes at end of file ignored") != std::string::npos);
}

TEST_CASE("a vertex line with unreadable numbers keeps its index") {
    const std::string src = "SRF, m, 0, 0, 0, t.png, 517, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0\n"
                            "D, 0, 0, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                            "D, 100, 0, 0, 0, 0, 256, 42936157725436529604238069777563648, 7, 0, 0, 0, 0\n"
                            "D, 0, 100, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                            "D, 100, 100, 0, 0, 0, 256, 0, 0, 0, 0, 0, 0\n"
                            "P, 3, 1, 3, 4, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0\n";
    std::vector<std::string> warnings;
    auto mesh = read_v3o(bytes(src), &warnings);
    REQUIRE(mesh.ok());
    REQUIRE(mesh->vertices.size() == 4);
    CHECK(mesh->vertices[1].position == Vec3{1, 0, 0});
    CHECK(mesh->vertices[1].uv.x == 0);
    CHECK(mesh->vertices[2].position == Vec3{0, 1, 0});
    REQUIRE(mesh->triangles.size() == 1);
    std::string all;
    for (const auto& w : warnings) {
        all += w + "\n";
    }
    CHECK(all.find("unreadable numbers in a D record read as zero (line 3)") != std::string::npos);
}

TEST_CASE("Windows-1252 names become UTF-8") {
    const std::string src = "SRF, Stra\xDF" "e, 0, 0, 0, gr\xFCn.dds, 517, 0, 0, 0, , 0, 0, 0, 0, 0, 0, 0, 0\n";
    auto mesh = read_v3o(bytes(src));
    REQUIRE(mesh.ok());
    CHECK(mesh->materials[0].name == "Straße");
    CHECK(mesh->materials[0].texture == "grün.dds");
}

TEST_CASE("files that are not models fail") {
    CHECK_FALSE(read_v3o(bytes("")).ok());
    CHECK_FALSE(read_v3o(bytes("hello\nworld\n")).ok());
    Bytes dds = {'D', 'D', 'S', ' ', 0x7C, 0, 0, 0};
    CHECK_FALSE(read_v3o(dds).ok());
    // An empty mesh with only bounds is a valid model (Blender2v3o empty.v3o).
    CHECK(read_v3o(bytes("BOX, 0, 0, 0, 0, 0, 0\nN, 0, 0, 0, 0\nCBOX, 0, 0, 0, 0, 0, 0\n")).ok());
}

TEST_CASE("open house: navigation loads transformed Walls but not door leaves or the ceiling") {
    const auto doc = read_e4p(bytes(R"(<Prototype ModelName="floor.v3o">
        <Walls>
            <Child Filename="missing.e4p"/>
            <Child Filename="panel.e4p" Instantiate="1" PosX="10" PosY="20" PosZ="30"
                   Rotation="0 0 1 1 0 0 0 1 0" ScaleX="4" ScaleY="2"/>
            <Child Filename="panel.e4p" Instantiate="0" PosX="50"/>
            <Child Filename="panel.e4p" BurnStatus="2"/>
        </Walls>
        <Doors><Child Filename="panel.e4p"><Door Entrance="1"/></Child></Doors>
        <Ceiling><Child Filename="panel.e4p"/></Ceiling>
    </Prototype>)"));
    REQUIRE(doc.ok());
    const auto parts = open_house_meshes([](const std::string& path) -> std::optional<Bytes> {
        if (path == "panel.e4p") return bytes(R"(<Prototype ModelName="panel.v3o"/>)");
        if (path == "floor.v3o" || path == "panel.v3o") return bytes(kQuad);
        return std::nullopt;
    }, *doc);
    REQUIRE(parts.size() == 3);
    CHECK(parts[0].walkable);
    CHECK_FALSE(parts[1].walkable);
    CHECK_FALSE(parts[2].walkable);
    REQUIRE(parts[1].mesh.vertices.size() == 4);
    CHECK(parts[1].mesh.vertices[2].position == Vec3{10, 24, 32});
    CHECK(parts[2].mesh.vertices.front().position.x == 50);
}

TEST_CASE("jump pad timing uses the mounted clip keys and their playback speed") {
    const auto read = [](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:pad.e4p" || path == "mod:folded.e4p") {
            return bytes(R"(<Prototype ModelName="pad.v3o"><animations>
                <animation name="blowup" speed="4.0"/>
                <animation name="packup" speed="0.5"/>
                </animations></Prototype>)");
        }
        if (path == "pad.v3o") return bytes(kQuad + "M,blowup0,300\nM,blowup1,100\nM,packup0,450\n");
        return std::nullopt;
    };
    const auto profile = jump_pad_profile(read, "mod:pad.e4p", "mod:folded.e4p");
    CHECK(profile.inflate == doctest::Approx(0.1));
    CHECK(profile.pack == doctest::Approx(0.9));
}

TEST_CASE("Simulation model summaries agree with decoded bounds and rotor clips") {
    const std::string clips = "  M, rotor0, 175\rM, rotor1, 200\nM, stop0, 120\nM, stop1, -3\n";
    for (const auto& text : {kQuad + clips, kQuad.substr(0, kQuad.find("CBOX")) + clips,
                             "CBOX,broken\r\n" + kQuad + "CBOX,1,2,3,4,5,6\n" + clips,
                             "\xef\xbb\xbf\tCBOX -2, 0, 1, 3, 5, 6\n" + clips + "M,\xe9,12\n"}) {
        const auto data = bytes(text);
        const auto full = read_v3o(data);
        REQUIRE(full);
        for (const bool include_clips : {false, true}) {
            const auto summary = read_v3o_summary(data, include_clips);
            REQUIRE(summary);
            CHECK(summary->bounds.min.x == full->bounds.min.x);
            CHECK(summary->bounds.max.y == full->bounds.max.y);
            CHECK(summary->bounds.max.z == full->bounds.max.z);
            if (!include_clips) continue;
            REQUIRE(summary->morph_animations.size() == full->morph_animations.size());
            for (std::size_t i = 0; i < full->morph_animations.size(); ++i) {
                const auto& a = full->morph_animations[i];
                const auto& b = summary->morph_animations[i];
                CHECK(a.name == b.name);
                REQUIRE(a.keys.size() == b.keys.size());
                for (std::size_t j = 0; j < a.keys.size(); ++j)
                    CHECK(a.keys[j].duration_ms == b.keys[j].duration_ms);
            }
        }
    }
    CHECK_FALSE(read_v3o_summary(bytes("DDS CBOX,0,0,0,1,1,1"), true));
}
