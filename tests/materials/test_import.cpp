#include "oe/codec/image/image.hpp"
#include "oe/materials/import.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace {
using namespace oe;

Bytes bytes_of(std::string_view text) { return Bytes(text.begin(), text.end()); }

Bytes grey_png(std::uint32_t side, std::uint8_t value, std::uint32_t low_rows = 0, std::uint8_t low = 0) {
    model::Image image{side, side, Bytes(std::size_t{side} * side * 4, value)};
    for (std::size_t i = 0; i < std::size_t{low_rows} * side; ++i) {
        image.rgba[i * 4] = image.rgba[i * 4 + 1] = image.rgba[i * 4 + 2] = low;
    }
    auto png = codec::image::write_png(image);
    REQUIRE(png.ok());
    return *png;
}

std::uint32_t crc_of(const Bytes& data) {
    std::uint32_t crc = 0xffffffffu;
    for (const std::uint8_t byte : data) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) {
            crc = (crc >> 1) ^ ((crc & 1u) != 0 ? 0xedb88320u : 0u);
        }
    }
    return ~crc;
}

void put(Bytes& out, std::uint64_t value, int size) {
    for (int i = 0; i < size; ++i) {
        out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
}

struct Entry {
    std::string name;
    Bytes data;
    bool deflate = false;
    std::uint16_t flags = 0;
    std::uint16_t method = 0xffff;     // 0xffff: by `deflate`
    std::uint32_t claimed = 0;         // the unpacked size the headers give; 0: the true one
    std::uint32_t wrong_crc = 0;
};

// Deflated entries are one stored block, which needs no compressor here.
Bytes zip_of(const std::vector<Entry>& entries) {
    Bytes out, directory;
    for (const Entry& e : entries) {
        Bytes packed = e.data;
        if (e.deflate) {
            packed = {0x01};
            put(packed, e.data.size(), 2);
            put(packed, ~e.data.size(), 2);
            packed.insert(packed.end(), e.data.begin(), e.data.end());
        }
        const std::uint16_t method = e.method != 0xffff ? e.method : (e.deflate ? 8 : 0);
        const std::uint64_t size = e.claimed != 0 ? e.claimed : e.data.size();
        const std::uint32_t crc = crc_of(e.data) ^ e.wrong_crc;
        const std::uint64_t at = out.size();
        const auto common = [&](Bytes& to) {
            put(to, 20, 2);
            put(to, e.flags, 2);
            put(to, method, 2);
            put(to, 0, 4);
            put(to, crc, 4);
            put(to, packed.size(), 4);
            put(to, size, 4);
            put(to, e.name.size(), 2);
            put(to, 0, 2);
        };
        put(out, 0x04034b50, 4);
        common(out);
        out.insert(out.end(), e.name.begin(), e.name.end());
        out.insert(out.end(), packed.begin(), packed.end());
        put(directory, 0x02014b50, 4);
        put(directory, 20, 2);
        common(directory);
        put(directory, 0, 2); // comment
        put(directory, 0, 2); // disk
        put(directory, 0, 2);
        put(directory, 0, 4);
        put(directory, at, 4);
        directory.insert(directory.end(), e.name.begin(), e.name.end());
    }
    const std::uint64_t start = out.size();
    out.insert(out.end(), directory.begin(), directory.end());
    put(out, 0x06054b50, 4);
    put(out, 0, 4);
    put(out, entries.size(), 2);
    put(out, entries.size(), 2);
    put(out, directory.size(), 4);
    put(out, start, 4);
    put(out, 0, 2);
    return out;
}

materials::Proposal proposal_of(const std::vector<std::string>& names, std::string_view source = "thing.zip") {
    std::vector<materials::NamedFile> files;
    for (const auto& name : names) {
        files.push_back({name, grey_png(4, 128)});
    }
    auto proposal = materials::propose(std::move(files), source);
    REQUIRE(proposal.ok());
    return *proposal;
}

TEST_CASE("material import reads stored and deflated zip entries") {
    const Bytes zip = zip_of({{"textures/", {}},
                              {"textures/a.png", bytes_of("stored")},
                              {"textures\\b.png", bytes_of("deflated"), true},
                              {"scene.blend", bytes_of("x"), false, 0, 99}});
    const auto files = materials::read_zip(zip, &materials::is_picture);
    REQUIRE(files.ok());
    REQUIRE(files->size() == 2);
    CHECK((*files)[0].name == "textures/a.png");
    CHECK((*files)[0].data == bytes_of("stored"));
    CHECK((*files)[1].name == "textures/b.png");
    CHECK((*files)[1].data == bytes_of("deflated"));
    // Unwanted files may be packed in ways nobody here reads; wanted ones may not.
    CHECK_FALSE(materials::read_zip(zip).ok());
}

TEST_CASE("material import refuses zips that lead out of the folder or lie") {
    for (const char* name : {"../a.png", "a/../../a.png", "/a.png", "C:/a.png", "a\\..\\..\\a.png", "..\\a.png",
                             "a/.. /a.png"}) {
        CAPTURE(name);
        CHECK_FALSE(materials::read_zip(zip_of({{name, bytes_of("x")}})).ok());
    }
    Entry encrypted{"a.png", bytes_of("x")};
    encrypted.flags = 1;
    CHECK_FALSE(materials::read_zip(zip_of({encrypted})).ok());
    Entry damaged{"a.png", bytes_of("hello")};
    damaged.wrong_crc = 1;
    CHECK_FALSE(materials::read_zip(zip_of({damaged})).ok());
    for (const bool deflate : {false, true}) {
        Entry longer{"a.png", bytes_of("hello"), deflate};
        longer.claimed = 0x7fffffff;
        CHECK_FALSE(materials::read_zip(zip_of({longer})).ok());
        Entry shorter{"a.png", bytes_of("hello"), deflate};
        shorter.claimed = 2;
        CHECK_FALSE(materials::read_zip(zip_of({shorter})).ok());
    }
    CHECK_FALSE(materials::read_zip(bytes_of("not a zip at all, but long enough for one")).ok());
    Bytes cut = zip_of({{"a.png", bytes_of("hello")}});
    cut.resize(cut.size() - 30);
    CHECK_FALSE(materials::read_zip(cut).ok());
}

TEST_CASE("material import tells the maps by their names") {
    const auto polyhaven = proposal_of({"textures/floor_01_diff_2k.png", "textures/floor_01_nor_gl_2k.png",
                                        "textures/floor_01_rough_2k.png", "textures/floor_01_disp_2k.png",
                                        "textures/floor_01_ao_2k.png"},
                                       "floor_01_2k.blend.zip");
    CHECK(polyhaven.name == "floor_01");
    CHECK(polyhaven.material.base_color.path == "floor_01_diff_2k.png");
    CHECK(polyhaven.material.normal.path == "floor_01_nor_gl_2k.png");
    CHECK(polyhaven.material.roughness.path == "floor_01_rough_2k.png");
    CHECK(polyhaven.material.height.path == "floor_01_disp_2k.png");
    CHECK(polyhaven.material.occlusion.path == "floor_01_ao_2k.png");
    CHECK(polyhaven.files.size() == 5);

    const auto camel = proposal_of({"Bricks075A_2K-JPG_Color.png", "Bricks075A_2K-JPG_NormalGL.png",
                                    "Bricks075A_2K-JPG_NormalDX.png", "Bricks075A_2K-JPG_Metalness.png",
                                    "Bricks075A_2K-JPG_AmbientOcclusion.png", "Bricks075A_PREVIEW.png",
                                    "Bricks075A_2K-JPG_Specular.png"},
                                   "Bricks075A_2K-JPG.zip");
    CHECK(camel.name == "bricks075a");
    CHECK(camel.material.normal.path == "Bricks075A_2K-JPG_NormalGL.png");
    CHECK_FALSE(camel.material.normal_directx);
    CHECK(camel.material.metallic_value == 1);
    CHECK_FALSE(camel.material.occlusion.empty());
    CHECK(camel.unused.size() == 1);

    const auto other = proposal_of({"rusty_metal_BaseColor.png", "rusty_metal_normaldx.png",
                                    "rusty_metal_Glossiness.png", "rusty_metal_opacity.png",
                                    "rusty_metal_emissive.png"});
    CHECK(other.material.base_color.path == "rusty_metal_BaseColor.png");
    CHECK(other.material.normal_directx);
    CHECK(other.material.gloss);
    CHECK(other.material.alpha_mode == model::MaterialAlpha::Cutout);
    CHECK(other.material.emission_strength == 1);
    CHECK(other.material.metallic.empty());
}

TEST_CASE("material import unpacks packed maps") {
    const auto arm = proposal_of({"a_diff.png", "a_arm.png"});
    CHECK(arm.material.occlusion == model::MapRef{"a_arm.png", 'r'});
    CHECK(arm.material.roughness == model::MapRef{"a_arm.png", 'g'});
    CHECK(arm.material.metallic == model::MapRef{"a_arm.png", 'b'});
    CHECK(arm.files.size() == 2);
    const auto rma = proposal_of({"a_diff.png", "a_rma.png", "a_ao.png"});
    CHECK(rma.material.roughness == model::MapRef{"a_rma.png", 'r'});
    CHECK(rma.material.metallic == model::MapRef{"a_rma.png", 'g'});
    CHECK(rma.material.occlusion == model::MapRef{"a_ao.png", 0});
}

TEST_CASE("material import takes a single picture as the colour and needs one") {
    CHECK(proposal_of({"wall.png"}, "wall.png").material.base_color.path == "wall.png");
    const auto metal = proposal_of({"rusty_metal.png"}, "rusty_metal.png");
    CHECK(metal.material.base_color.path == "rusty_metal.png");
    CHECK(metal.material.metallic.empty());
    CHECK(metal.name == "rusty_metal");
    CHECK(proposal_of({"wall_diff_2k.png"}, "wall_diff_2k.png").name == "wall");
    std::vector<materials::NamedFile> only_normal{{"wall_nor_gl.png", grey_png(4, 128)}};
    CHECK_FALSE(materials::propose(only_normal, "wall.zip").ok());
    CHECK_FALSE(materials::propose({}, "wall.zip").ok());
}

TEST_CASE("material import takes the larger picture and measures the height") {
    std::vector<materials::NamedFile> files{{"a_diff_1k.png", grey_png(4, 10)},
                                            {"a_diff_2k.png", grey_png(8, 10)},
                                            {"a_disp.png", grey_png(8, 204, 2, 0)}};
    const auto proposal = materials::propose(files, "a.zip");
    REQUIRE(proposal.ok());
    CHECK(proposal->material.base_color.path == "a_diff_2k.png");
    // Three quarters of it at 204: the median, not the mean.
    CHECK(proposal->material.height_level == doctest::Approx(0.8));
}

} // namespace
