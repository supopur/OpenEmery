#include "oe/editor/material_document.hpp"

#include "oe/editor/entity_edit.hpp"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace oe;

namespace {
const std::string kFile = "Materials/test.oemat.toml";

codec::native::MaterialReader reader_of(const std::string& text) {
    return [text](const std::string&) -> Result<Bytes> { return Bytes(text.begin(), text.end()); };
}

std::unique_ptr<editor::MaterialEditor> open_material(const std::filesystem::path& disk) {
    auto opened = editor::MaterialEditor::open(
        kFile, disk, reader_of("schema = 1\nkind = \"material\"\n[surface]\nroughness = 0.25\n"),
        [](const std::string&) { return false; });
    REQUIRE(opened);
    return std::move(*opened);
}
} // namespace

TEST_CASE("material editor changes undo, redo and merge by gesture") {
    auto e = open_material({});
    CHECK(e->material().roughness_value == doctest::Approx(0.25f));
    CHECK_FALSE(e->dirty());
    CHECK_FALSE(e->change([](model::SurfaceMaterial&) {}, "Nothing"));

    const std::uint64_t drag = e->new_gesture();
    CHECK(e->change([](model::SurfaceMaterial& m) { m.metallic_value = 0.5f; }, "Metallic", drag));
    CHECK(e->change([](model::SurfaceMaterial& m) { m.metallic_value = 1.0f; }, "Metallic", drag));
    CHECK(e->dirty());
    CHECK(e->undo()); // one step for the whole drag
    CHECK(e->material().metallic_value == 0.0f);
    CHECK_FALSE(e->dirty());
    CHECK(e->redo());
    CHECK(e->material().metallic_value == 1.0f);
}

TEST_CASE("material editor saves to its file and is then clean") {
    const auto folder = std::filesystem::temp_directory_path() / "oe_test_material_document";
    std::filesystem::remove_all(folder);
    const auto disk = folder / "test.oemat.toml";
    auto e = open_material(disk);
    e->change([](model::SurfaceMaterial& m) { editor::apply_preset(m, editor::MaterialPreset::Chrome); },
              "Preset");
    REQUIRE(e->save());
    CHECK_FALSE(e->dirty());
    std::ifstream in(disk, std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    in.close(); // Windows needs the handle released before removing the temporary folder.
    auto again = codec::native::read_material(kFile, reader_of(text), {});
    REQUIRE(again);
    CHECK(again->metallic_value == 1.0f);
    std::filesystem::remove_all(folder);
}

TEST_CASE("material slots keep the others and replace one") {
    auto first = editor::with_material_slot({}, "Body", 0, "Materials/red.oemat.toml");
    REQUIRE(first);
    const Bytes bytes(first->begin(), first->end());
    auto second = editor::with_material_slot(bytes, "", 1, "Materials/rubber.oemat.toml");
    REQUIRE(second);
    const Bytes both(second->begin(), second->end());
    auto third = editor::with_material_slot(both, "body", 0, "Materials/blue.oemat.toml");
    REQUIRE(third);
    const auto slots = codec::native::read_material_slots(Bytes(third->begin(), third->end()));
    REQUIRE(slots);
    REQUIRE(slots->size() == 2);
    CHECK(codec::native::slot_material(*slots, "Body", 0) == "Materials/blue.oemat.toml");
    CHECK(codec::native::slot_material(*slots, "", 1) == "Materials/rubber.oemat.toml");
    CHECK_FALSE(editor::with_material_slot(Bytes{'x', '='}, "a", 0, "Materials/a.oemat.toml"));
}

TEST_CASE("a surface going from a picture to a material resets its repeat") {
    model::MapEntity e;
    e.kind = model::MapEntityKind::DetailPolygon;
    const auto* repeat = editor::find_field(e.kind, "repeat");
    REQUIRE(repeat);
    editor::set_surface_texture(e, "grass.dds");
    repeat->set_number(e, 8);
    editor::set_surface_texture(e, "Materials/a.oemat.toml");
    CHECK(repeat->number(e) == doctest::Approx(editor::kMaterialRepeat));
    repeat->set_number(e, 2);
    editor::set_surface_texture(e, "Materials/b.oemat.toml");
    CHECK(repeat->number(e) == doctest::Approx(2));
    editor::set_surface_texture(e, "grass.dds");
    CHECK(repeat->number(e) == doctest::Approx(editor::kPictureRepeat));
}
