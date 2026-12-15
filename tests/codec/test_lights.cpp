// The <lights> reader: legacy fields and units to model lights.

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/lights.hpp"

#include <doctest/doctest.h>

#include <string>

using namespace oe;

namespace {

// The XML form the game's files use: untyped attributes under <Prototype>.
std::vector<model::Light> read(const std::string& lights) {
    const std::string xml = "<Prototype Name=\"x\"><lights>" + lights + "</lights></Prototype>\r\n";
    const Bytes data(xml.begin(), xml.end());
    auto doc = codec::legacy::read_e4p(data);
    REQUIRE(doc.ok());
    const model::PropertyNode* proto = doc->root.child("Prototype");
    REQUIRE(proto);
    return codec::legacy::read_lights(*proto);
}

const char* kPolygon = "<polydata polygon=\"1\"><litpolygon litpolycolor=\"ffc8c800\" textured=\"0\">"
                       "<point x=\"0\" y=\"0\" z=\"1\"/><point x=\"1\" y=\"0\" z=\"1\"/>"
                       "<point x=\"1\" y=\"1\" z=\"1\"/></litpolygon></polydata>";

} // namespace

TEST_CASE("lights: a flashing blue light") {
    const auto lights = read(
        "<light id=\"7\" radiate=\"1\" corona=\"1\" offset=\"-17.5, 4, 72\" flashfreq=\"3\" "
        "flashoffs=\"1.4\" ilimit=\"0.95\" capintensity=\"1\" coronasize=\"20\" "
        "coronatex=\"corona_bluelight.tga\" lightmap=\"circle.tga\" color=\"ff0a238c\" "
        "lighttype=\"2\" lightvis=\"0\" burnstatus=\"3\">"
        "<points><point x=\"-1\" y=\"-1\" z=\"5\"/><point x=\"1\" y=\"-1\" z=\"5\"/>"
        "<point x=\"1\" y=\"1\" z=\"5\"/><point x=\"-1\" y=\"1\" z=\"5\"/></points>"
        "</light>");
    REQUIRE(lights.size() == 1);
    const model::Light& l = lights[0];
    CHECK(l.id == 7);
    CHECK(l.group == model::LightGroup::Blue);
    CHECK(l.schedule == model::LightSchedule::Always);
    CHECK(l.states == 3);
    CHECK(l.position == Vec3{-17.5f, 4, 72});
    CHECK(l.flash.rate_hz == doctest::Approx(1.5f));
    CHECK(l.flash.phase == doctest::Approx(0.7f));
    CHECK(l.flash.threshold == doctest::Approx(0.95f));
    CHECK(l.flash.full);
    REQUIRE(l.corona);
    CHECK(l.corona->texture == "corona_bluelight.tga");
    CHECK(l.corona->size == 20);
    REQUIRE(l.glow);
    CHECK(l.glow->texture == "circle.tga");
    CHECK(l.glow->color == model::Color8{0x0a, 0x23, 0x8c, 0xff});
    CHECK(l.glow->corners[2] == Vec3{1, 1, 5});
}

TEST_CASE("lights: tiny flash frequencies are steady, polygons and blends") {
    const auto lights = read(std::string("<light id=\"1\" flashfreq=\"1e-07\" flashoffs=\"3.5\" "
                                         "lighttype=\"3\" lightvis=\"2\" brightlight=\"1\">") +
                             kPolygon + "</light><light id=\"2\" darklight=\"1\">" + kPolygon +
                             "</light><light id=\"3\" radiate=\"0\" corona=\"1\" "
                             "coronasize=\"0\" coronatex=\"x.tga\"/>");
    REQUIRE(lights.size() == 3);
    CHECK(lights[0].flash.rate_hz == 0);
    CHECK(lights[0].flash.phase == doctest::Approx(0.75f));
    CHECK(lights[0].group == model::LightGroup::Head);
    CHECK(lights[0].schedule == model::LightSchedule::RandomNight);
    REQUIRE(lights[0].polygons.size() == 1);
    CHECK(lights[0].polygons[0].blend == model::PolygonBlend::Glow);
    CHECK(lights[0].polygons[0].color == model::Color8{0xc8, 0xc8, 0x00, 0xff});
    CHECK(lights[0].polygons[0].points.size() == 3);
    CHECK(lights[1].polygons[0].blend == model::PolygonBlend::Darken);
    CHECK_FALSE(lights[2].corona); // size 0: nothing to draw
    CHECK_FALSE(lights[2].glow);
}

TEST_CASE("lights: broken values do not leak into the model") {
    const auto lights = read("<light id=\"1\" offset=\"nan, 1e40\" flashfreq=\"inf\" "
                             "ilimit=\"-3\" lighttype=\"99\"><polydata polygon=\"1\">"
                             "<litpolygon><point x=\"0\"/></litpolygon></polydata></light>");
    REQUIRE(lights.size() == 1);
    CHECK(lights[0].group == model::LightGroup::Standard);
    CHECK(lights[0].flash.rate_hz == 0);
    CHECK(lights[0].flash.threshold == 0);
    CHECK(lights[0].polygons.empty()); // fewer than 3 points
    CHECK(read("").empty());
}
