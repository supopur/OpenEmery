// glTF materials -> model::SurfaceMaterial (docs/formats/native-material.md "glTF").

#include "oe/codec/gltf/gltf.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

using namespace oe;
namespace gltf = oe::codec::gltf;

namespace {

// Images: 0 a file, 1 a file, 2 embedded, 3 WebP. Textures 0..3 use them; 4 is KTX2 only.
// Every material gets a triangle of its own.
Result<gltf::Import> import_materials(const std::vector<std::string>& materials) {
    const float p[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    Bytes bin(sizeof p + 4, 0x55);
    std::memcpy(bin.data(), p, sizeof p);
    std::string list, primitives;
    for (std::size_t i = 0; i < materials.size(); ++i) {
        list += (i ? "," : "") + materials[i];
        primitives += std::string(i ? "," : "") + R"({"attributes":{"POSITION":0},"material":)" + std::to_string(i) + "}";
    }
    const std::string json =
        R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
        R"("buffers":[{"uri":"m.bin","byteLength":40}],)"
        R"("bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":4}],)"
        R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],)"
        R"("images":[{"uri":"tex/base%20c.png"},{"uri":"mr.png"},{"name":"emb","bufferView":1,"mimeType":"image/png"},)"
        R"({"uri":"w.webp"}],)"
        R"("textures":[{"source":0},{"source":1},{"source":2},{"source":3},)"
        R"({"extensions":{"KHR_texture_basisu":{"source":0}}}],)"
        R"("materials":[)" +
        list + R"(],"meshes":[{"primitives":[)" + primitives + "]}]}";
    return gltf::read_gltf(Bytes(json.begin(), json.end()), {},
                           [&](const std::string& name) -> std::optional<Bytes> {
                               return name == "m.bin" ? std::optional<Bytes>(bin) : std::nullopt;
                           });
}

bool warned(const gltf::Import& in, const std::string& text) {
    return std::any_of(in.warnings.begin(), in.warnings.end(),
                       [&](const std::string& w) { return w.find(text) != std::string::npos; });
}

} // namespace

TEST_CASE("gltf materials: maps, channels, factors and embedded images") {
    const auto in = import_materials({
        R"({"name":"full","pbrMetallicRoughness":{"baseColorTexture":{"index":0},"baseColorFactor":[0.5,0,1,0.25],)"
        R"("metallicRoughnessTexture":{"index":1},"metallicFactor":0.75,"roughnessFactor":0.5},)"
        R"("normalTexture":{"index":2,"scale":2},"occlusionTexture":{"index":1,"strength":0.25},)"
        R"("emissiveTexture":{"index":0},"emissiveFactor":[0.5,0.25,0],)"
        R"("extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":3},"KHR_materials_ior":{"ior":1.4},)"
        R"("KHR_materials_clearcoat":{"clearcoatFactor":0.5,"clearcoatRoughnessFactor":0.25}},)"
        R"("alphaMode":"MASK","alphaCutoff":0.25})",
    });
    REQUIRE_MESSAGE(in.ok(), (in.ok() ? std::string() : in.error().message));
    REQUIRE(in->surfaces.size() == in->mesh.materials.size());
    const model::SurfaceMaterial& s = in->surfaces[0];
    CHECK(s.base_color == model::MapRef{"tex/base c.png", 0});
    CHECK(s.color.x == doctest::Approx(0.735357f).epsilon(1e-3));
    CHECK(s.color.y == 0.0f);
    CHECK(s.color.z == 1.0f);
    CHECK(s.color.w == 0.25f);
    CHECK(s.roughness == model::MapRef{"mr.png", 'g'});
    CHECK(s.metallic == model::MapRef{"mr.png", 'b'});
    CHECK(s.roughness_min == 0.0f);
    CHECK(s.roughness_max == 0.5f);
    CHECK(s.metallic_value == 0.75f);
    CHECK(s.normal == model::MapRef{"#2", 0});
    CHECK(s.normal_strength == 2.0f);
    CHECK_FALSE(s.normal_directx);
    CHECK(s.occlusion == model::MapRef{"mr.png", 'r'});
    CHECK(s.occlusion_strength == 0.25f);
    CHECK(s.emission == model::MapRef{"tex/base c.png", 0});
    CHECK(s.emission_strength == doctest::Approx(1.5f));
    CHECK(s.emission_color.x == 1.0f);
    CHECK(s.emission_color.y == doctest::Approx(0.735357f).epsilon(1e-3));
    CHECK(s.emission_color.z == 0.0f);
    CHECK(s.ior == doctest::Approx(1.4f));
    CHECK(s.coat == 0.5f);
    CHECK(s.coat_roughness == 0.25f);
    CHECK(s.alpha_mode == model::MaterialAlpha::Cutout);
    CHECK(s.alpha_cutoff == 0.25f);
    CHECK(s.height.empty());
    CHECK(gltf::has_pbr(s));
    CHECK(in->warnings.empty());
    // The plain path is as before.
    CHECK(in->mesh.materials[0].texture == "tex/base c.png");
    CHECK(in->material_image[0] == 0);
}

TEST_CASE("gltf materials: what counts as PBR") {
    const auto in = import_materials({
        R"({"name":"bare"})",
        R"({"name":"converted","pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicFactor":0}})",
        R"({"name":"blender","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.5}})",
        R"({"name":"bumpy","normalTexture":{"index":1}})",
        R"({"name":"dark","emissiveTexture":{"index":0}})",
        R"({"name":"set","pbrMetallicRoughness":{"metallicFactor":0,"roughnessFactor":0.4}})",
    });
    REQUIRE(in.ok());
    CHECK_FALSE(gltf::has_pbr(in->surfaces[0]));
    CHECK_FALSE(gltf::has_pbr(in->surfaces[1]));
    CHECK_FALSE(gltf::has_pbr(in->surfaces[2])); // Blender's defaults, chosen by nobody
    CHECK(gltf::has_pbr(in->surfaces[5]));
    CHECK(gltf::has_pbr(in->surfaces[3]));
    // An emissive factor of zero is off, with or without a picture.
    CHECK(in->surfaces[4].emission.empty());
    CHECK(in->surfaces[4].emission_strength == 0.0f);
    CHECK_FALSE(gltf::has_pbr(in->surfaces[4]));
}

TEST_CASE("gltf materials: texture transforms and UV sets") {
    const auto in = import_materials({
        R"({"name":"tiled","pbrMetallicRoughness":{"baseColorTexture":{"index":0,"extensions":)"
        R"({"KHR_texture_transform":{"offset":[0.25,0.5],"scale":[2,3],"rotation":1.5707963}}}},)"
        R"("normalTexture":{"index":1,"texCoord":1}})",
    });
    REQUIRE(in.ok());
    const model::SurfaceMaterial& s = in->surfaces[0];
    CHECK(s.uv_scale == Vec2{2, 3});
    CHECK(s.uv_offset == Vec2{0.25f, 0.5f});
    CHECK(s.rotation == doctest::Approx(90.0f));
    CHECK(warned(*in, "different texture transforms"));
    CHECK(warned(*in, "another UV set"));
}

TEST_CASE("gltf materials: glass, blend, specular-glossiness and what is not imported") {
    const auto in = import_materials({
        R"({"name":"glass","extensions":{"KHR_materials_transmission":{"transmissionFactor":0.75}}})",
        R"({"name":"fade","alphaMode":"BLEND"})",
        R"({"name":"old","extensions":{"KHR_materials_pbrSpecularGlossiness":{"diffuseTexture":{"index":0},)"
        R"("diffuseFactor":[1,1,1,0.5],"glossinessFactor":0.75,"specularGlossinessTexture":{"index":1}}}})",
        R"({"name":"odd","extensions":{"KHR_materials_unlit":{},"KHR_materials_sheen":{},"EXT_something":{}}})",
    });
    REQUIRE(in.ok());
    const auto& glass = in->surfaces[0];
    CHECK(glass.type == model::MaterialType::Glass);
    CHECK(glass.color.w == 0.25f);
    CHECK(glass.alpha_mode == model::MaterialAlpha::Blend);
    CHECK(in->surfaces[1].alpha_mode == model::MaterialAlpha::Blend);
    const auto& old = in->surfaces[2];
    CHECK(old.base_color.path == "tex/base c.png");
    CHECK(old.color.w == 0.5f);
    CHECK(old.metallic_value == 0.0f);
    CHECK(old.roughness == model::MapRef{"mr.png", 'a'});
    CHECK(old.gloss);
    CHECK(old.roughness_min == 0.25f);
    CHECK(old.roughness_max == 1.0f);
    CHECK(warned(*in, "specular-glossiness"));
    CHECK(warned(*in, "KHR_materials_unlit"));
    CHECK(warned(*in, "KHR_materials_sheen"));
    CHECK(warned(*in, "EXT_something"));
}

TEST_CASE("gltf materials: values out of range are cut and unreadable pictures left out") {
    const auto in = import_materials({
        R"({"name":"wild","pbrMetallicRoughness":{"baseColorFactor":[2,-1,0.5,9],"metallicFactor":-3,)"
        R"("roughnessFactor":1e39},"normalTexture":{"index":0,"scale":100},"emissiveFactor":[9,0,0],)"
        R"("alphaMode":"MASK","alphaCutoff":9,"extensions":{"KHR_materials_ior":{"ior":0.2}}})",
        R"({"name":"web","pbrMetallicRoughness":{"baseColorTexture":{"index":3}},"normalTexture":{"index":4}})",
    });
    REQUIRE(in.ok());
    const auto& s = in->surfaces[0];
    CHECK(s.color.x == 1.0f);
    CHECK(s.color.y == 0.0f);
    CHECK(s.color.w == 1.0f);
    CHECK(s.metallic_value == 0.0f);
    CHECK(s.roughness_value == 1.0f);
    CHECK(s.normal_strength == 4.0f);
    CHECK(s.emission_strength == 1.0f);
    CHECK(s.alpha_cutoff == 1.0f);
    CHECK(s.ior == 1.0f);
    CHECK(in->surfaces[1].base_color.empty());
    CHECK(in->surfaces[1].normal.empty());
    CHECK(warned(*in, "WebP"));
    CHECK(warned(*in, "KTX2"));
}
