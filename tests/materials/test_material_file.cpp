// `<name>.oemat.toml` and `.materials.toml` (docs/formats/native-material.md).

#include "oe/codec/native/material.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace oe;
namespace native = oe::codec::native;

struct Files {
    std::map<std::string, std::string> files;

    Result<model::SurfaceMaterial> read(const std::string& file, std::vector<std::string>* warnings = nullptr) const {
        return native::read_material(
            file,
            [&](const std::string& path) -> Result<Bytes> {
                const auto it = files.find(path);
                if (it == files.end()) return make_error("missing " + path);
                return Bytes(it->second.begin(), it->second.end());
            },
            [&](const std::string& path) { return files.contains(path); }, warnings);
    }
};

const std::string kHead = "schema = 1\nkind = \"material\"\n";

bool warned(const std::vector<std::string>& warnings, const std::string& text) {
    return std::any_of(warnings.begin(), warnings.end(),
                       [&](const std::string& w) { return w.find(text) != std::string::npos; });
}

} // namespace

TEST_CASE("material file: written and read back the same, defaults left out") {
    model::SurfaceMaterial m;
    const std::string plain = native::write_material(m, "Materials/a.oemat.toml");
    CHECK(plain.find("[surface]") == std::string::npos);
    CHECK(plain.find("[maps]") == std::string::npos);
    CHECK(plain.find("rotation") == std::string::npos);

    m.type = model::MaterialType::Layered;
    m.base_color = {"Materials/Ground/diff.png", 0};
    m.roughness = {"Materials/Ground/arm.png", 'g'};
    m.metallic = {"Textures/metal.png", 'b'};
    m.emission = {"Materials/Ground/glow.png", 0};
    m.emission_strength = 0;
    m.metallic_value = 0.25f;
    m.color = {0.5f, 0.25f, 1, 0.5f};
    m.roughness_min = 0.1f;
    m.roughness_max = 0.9f;
    m.gloss = true;
    m.normal_directx = true;
    m.height_cm = 7;
    m.alpha_mode = model::MaterialAlpha::Cutout;
    m.size_m[1] = 3;
    m.rotation = 45;
    m.uv_scale = {2, 2};
    m.break_up = model::BreakUp::Patterned;
    m.resolution = 1024;
    m.edge_blend = 0.5f;
    model::MaterialLayer layer;
    layer.material = "Materials/Ground/moss.oemat.toml";
    layer.mask = {"Materials/Ground/mask.png", 'r'};
    layer.amount = 0.5f;
    m.layers = {layer};
    const std::string text = native::write_material(m, "Materials/Ground/cobble.oemat.toml");
    CHECK(text.find("\"arm.png:g\"") != std::string::npos);
    CHECK(text.find("\"Textures/metal.png:b\"") != std::string::npos);

    Files f;
    f.files["Materials/Ground/cobble.oemat.toml"] = text;
    f.files["Textures/metal.png"] = "";
    std::vector<std::string> warnings;
    const auto back = f.read("Materials/Ground/cobble.oemat.toml", &warnings);
    REQUIRE(back.ok());
    CHECK(warnings.empty());
    CHECK(*back == m);
}

TEST_CASE("material file: extends takes the parent and changes what the child says") {
    Files f;
    f.files["Materials/base.oemat.toml"] =
        kHead + "[maps]\nbase_color = \"diff.png\"\nemission = \"glow.png\"\n[surface]\nroughness = 0.8\n"
                "emission_strength = 0\n";
    f.files["Materials/Red/red.oemat.toml"] =
        kHead + "extends = \"../base\"\n[surface]\ncolor = [1, 0, 0]\n";
    const auto red = f.read("Materials/Red/red.oemat.toml");
    REQUIRE_MESSAGE(red.ok(), (red.ok() ? std::string() : red.error().message));
    CHECK(red->base_color.path == "Materials/diff.png");
    CHECK(red->roughness_value == 0.8f);
    CHECK(red->color == Vec4{1, 0, 0, 1});
    CHECK(red->emission_strength == 0.0f); // the parent's 0 stays
    CHECK(native::material_parent(Bytes(f.files["Materials/Red/red.oemat.toml"].begin(),
                                        f.files["Materials/Red/red.oemat.toml"].end())) == "../base");

    // Writing only the differences reads back the same, also when the child turns the glow on.
    const auto base = f.read("Materials/base.oemat.toml");
    REQUIRE(base.ok());
    model::SurfaceMaterial child = *base;
    child.emission_strength = 1;
    f.files["Materials/lit.oemat.toml"] =
        native::write_material(child, "Materials/lit.oemat.toml", "Materials/base.oemat.toml", &*base);
    CHECK(f.files["Materials/lit.oemat.toml"].find("[maps]") == std::string::npos);
    const auto lit = f.read("Materials/lit.oemat.toml");
    REQUIRE(lit.ok());
    CHECK(*lit == child);
}

TEST_CASE("material file: a circle of extends and a missing parent are errors") {
    Files f;
    f.files["Materials/a.oemat.toml"] = kHead + "extends = \"b\"\n";
    f.files["Materials/b.oemat.toml"] = kHead + "extends = \"a\"\n";
    f.files["Materials/c.oemat.toml"] = kHead + "extends = \"nothing\"\n";
    f.files["Materials/d.oemat.toml"] = "schema = 2\nkind = \"material\"\n";
    f.files["Materials/e.oemat.toml"] = "kind = \"map\"\n";
    for (const char* name : {"a", "c", "d", "e"}) {
        CAPTURE(name);
        CHECK_FALSE(f.read("Materials/" + std::string(name) + ".oemat.toml").ok());
    }
}

TEST_CASE("material file: relative paths, the game's folders and devices") {
    Files f;
    f.files["Materials/Ground/m.oemat.toml"] =
        kHead + "[maps]\nbase_color = \"Textures/root.png\"\nnormal = \"./near.png\"\n"
                "roughness = \"sub/r.png\"\nheight = \"mod:h.png\"\nocclusion = \"Textures/both.png\"\n";
    f.files["Textures/root.png"] = "";
    f.files["Textures/both.png"] = "";
    f.files["Materials/Ground/Textures/both.png"] = "";
    const auto m = f.read("Materials/Ground/m.oemat.toml");
    REQUIRE(m.ok());
    CHECK(m->base_color.path == "Textures/root.png");
    CHECK(m->normal.path == "Materials/Ground/near.png");
    CHECK(m->roughness.path == "Materials/Ground/sub/r.png");
    CHECK(m->height.path == "mod:h.png");
    CHECK(m->occlusion.path == "Materials/Ground/Textures/both.png"); // beside wins
}

TEST_CASE("material file: channels of packed pictures") {
    Files f;
    f.files["Materials/m.oemat.toml"] =
        kHead + "[maps]\nocclusion = \"arm.png:r\"\nroughness = \"arm.png:G\"\nmetallic = \"arm.png:b\"\n"
                "alpha = \"arm.png:a\"\nbase_color = \"arm.png\"\n";
    const auto m = f.read("Materials/m.oemat.toml");
    REQUIRE(m.ok());
    CHECK(m->occlusion == model::MapRef{"Materials/arm.png", 'r'});
    CHECK(m->roughness == model::MapRef{"Materials/arm.png", 'g'});
    CHECK(m->metallic == model::MapRef{"Materials/arm.png", 'b'});
    CHECK(m->alpha == model::MapRef{"Materials/arm.png", 'a'});
    CHECK(m->base_color == model::MapRef{"Materials/arm.png", 0});
}

TEST_CASE("material file: values out of range are cut with a warning, unknown keys warned") {
    Files f;
    f.files["Materials/m.oemat.toml"] =
        kHead + "colour = 1\n[maps]\nshine = \"a.png\"\n[surface]\nroughness = 3\nior = 0\nmetallic = \"yes\"\n"
                "sparkle = 1\nalpha = \"half\"\n[mapping]\nsize_m = 0\nrotation = 370\ntwist = 1\n";
    std::vector<std::string> warnings;
    const auto m = f.read("Materials/m.oemat.toml", &warnings);
    REQUIRE(m.ok());
    CHECK(m->roughness_value == 1.0f);
    CHECK(m->ior == 1.0f);
    CHECK(m->metallic_value == 0.0f);
    CHECK(m->alpha_mode == model::MaterialAlpha::Opaque);
    CHECK(m->size_m[0] == doctest::Approx(0.02f));
    CHECK(m->rotation == doctest::Approx(10.0f));
    for (const char* text : {"unknown key colour", "unknown map shine", "roughness is out of range", "ior is out",
                             "metallic must be a number", "unknown value sparkle", "unknown alpha",
                             "size_m is out of range", "unknown mapping twist"}) {
        CAPTURE(text);
        CHECK(warned(warnings, text));
    }
}

TEST_CASE("material file: layers, at most four, each with a material") {
    Files f;
    std::string text = kHead + "type = \"layered\"\n";
    text += "[[layers]]\nmask = \"x.png\"\n";
    text += "[[layers]]\nmaterial = \"moss.oemat.toml\"\nmask = \"mask.png:g\"\namount = 2\nheight_blend = 0.25\n";
    for (int i = 0; i < 4; ++i) text += "[[layers]]\nmaterial = \"dirt.oemat.toml\"\n";
    f.files["Materials/m.oemat.toml"] = text;
    std::vector<std::string> warnings;
    const auto m = f.read("Materials/m.oemat.toml", &warnings);
    REQUIRE(m.ok());
    CHECK(m->type == model::MaterialType::Layered);
    REQUIRE(m->layers.size() == 4);
    CHECK(m->layers[0].material == "Materials/moss.oemat.toml");
    CHECK(m->layers[0].mask == model::MapRef{"Materials/mask.png", 'g'});
    CHECK(m->layers[0].amount == 1.0f);
    CHECK(m->layers[0].height_blend == 0.25f);
    CHECK(warned(warnings, "a layer needs a material"));
    CHECK(warned(warnings, "more than 4 layers"));
}

TEST_CASE("material file: a metallic or emission map without a value reads as 1") {
    Files f;
    f.files["Materials/m.oemat.toml"] = kHead + "[maps]\nmetallic = \"m.png\"\nemission = \"e.png\"\n";
    const auto m = f.read("Materials/m.oemat.toml");
    REQUIRE(m.ok());
    CHECK(m->metallic_value == 1.0f);
    CHECK(m->emission_strength == 1.0f);

    f.files["Materials/n.oemat.toml"] =
        kHead + "[maps]\nmetallic = \"m.png\"\n[surface]\nmetallic = 0\n";
    CHECK(f.read("Materials/n.oemat.toml")->metallic_value == 0.0f);
}

TEST_CASE("material file: slots file, by name before number") {
    const std::vector<native::MaterialSlot> slots{{"0", "Materials/a.oemat.toml"},
                                                  {"Body", "Materials/b.oemat.toml"}};
    const std::string text = native::write_material_slots(slots);
    const auto back = native::read_material_slots(Bytes(text.begin(), text.end()));
    REQUIRE(back.ok());
    CHECK(*back == slots);
    CHECK(native::slot_material(*back, "body", 0) == "Materials/b.oemat.toml");
    CHECK(native::slot_material(*back, "tyres", 0) == "Materials/a.oemat.toml");
    CHECK(native::slot_material(*back, "tyres", 1).empty());

    const std::string wrong = "schema = 1\nkind = \"material_slots\"\n[slots]\nBody = \"red.png\"\n";
    CHECK_FALSE(native::read_material_slots(Bytes(wrong.begin(), wrong.end())).ok());
    const std::string other = kHead;
    CHECK_FALSE(native::read_material_slots(Bytes(other.begin(), other.end())).ok());
}

TEST_CASE("material file: names") {
    CHECK(native::is_material_path("Materials/A.OEMAT.TOML"));
    CHECK_FALSE(native::is_material_path("Materials/a.toml"));
    CHECK(native::material_name("Materials/Ground/cobblestone.oemat.toml") == "cobblestone");
}
