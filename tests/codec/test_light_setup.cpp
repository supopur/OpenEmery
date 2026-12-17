// The light sidecar (<prototype>.oelights.toml) and the conversion from legacy lights.

#include "oe/codec/native/lights.hpp"
#include "oe/model/light_convert.hpp"

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

using namespace oe;

namespace {

const char* kSample = R"(schema = 1
kind = "lights"

[lights]
sync = true

[[lights.light]]
id = "bar_l"
legacy = [12, 13]
range = 14.0
intensity = 1.5
shape = "linear"
source = "halogen"
rise = 0.05
fall = 0.2

[[lights.light]]
id = "extra"
position = [1.0, 2.0, 3.0]
color = "#ff8000"
shape = "round"
cone = 30
flash = { hz = 2.0, offset = 1.25, cutoff = 0.5 }

[[lights.light]]
id = "head_l"
legacy = [1]

[[lights.beacon]]
id = "roof"
position = [0, 0, 160]
color = "#ff0000"
rpm = 90
beams = 2
group = "stage1"
sweep = [45, -45]
replaces = [20, 21]

[[lights.pattern]]
id = "p"
bpm = 600
steps = 8

[[lights.pattern.row]]
lights = ["bar_l"]
on = "x.x. ...."

[[lights.pattern.row]]
lights = ["head_l"]
wigwag = "head_left"
on = "....x.x."

[[lights.group]]
name = "stage3"
patterns = ["p"]
lights = ["extra"]

[[lights.group]]
name = "ta_left"
lights = ["extra"]
)";

codec::native::LightSetupFile read(const std::string& text) {
    auto r = codec::native::read_light_setup(text);
    REQUIRE_MESSAGE(r.ok(), r.error().message);
    return *r;
}

std::string with_lights(const std::string& body) {
    return "schema = 1\nkind = \"lights\"\n[lights]\n" + body;
}

const model::SetupLight* light(const model::LightSetup& s, const std::string& id) {
    for (const model::SetupLight& l : s.lights) {
        if (l.id == id) {
            return &l;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("light setup: a sidecar reads whole") {
    const auto file = read(kSample);
    CHECK(file.warnings.empty());
    const model::LightSetup& s = file.setup;
    CHECK(s.sync);
    REQUIRE(s.lights.size() == 3);
    const model::SetupLight* bar = light(s, "bar_l");
    REQUIRE(bar);
    CHECK(bar->legacy == std::vector<std::uint32_t>{12, 13});
    CHECK(*bar->range == doctest::Approx(14 * model::kUnitsPerMetre));
    CHECK(*bar->shape == model::LightShape::Linear);
    CHECK(bar->source == model::LightSource::Halogen);
    CHECK(bar->rise == doctest::Approx(0.05f));
    const model::SetupLight* extra = light(s, "extra");
    REQUIRE(extra);
    CHECK(*extra->position == Vec3{1, 2, 3});
    CHECK(*extra->color == model::Color8{0xff, 0x80, 0x00, 0xff});
    REQUIRE(extra->flash);
    CHECK(extra->flash->phase == doctest::Approx(0.25f));
    CHECK(extra->flash->full);
    REQUIRE(s.beacons.size() == 1);
    CHECK(s.beacons[0].beams == 2);
    CHECK(s.beacons[0].groups == std::vector<std::string>{"stage1"});
    CHECK((*s.beacons[0].sweep)[0] == -45);
    CHECK(s.beacons[0].replaces.size() == 2);
    REQUIRE(s.patterns.size() == 1);
    CHECK(s.patterns[0].rows[0].on == 0b0000'0101);
    CHECK(s.patterns[0].rows[1].on == 0b0101'0000);
    CHECK(s.patterns[0].rows[1].wigwag == model::WigWag::HeadLeft);
    // stage1 exists through the beacon; the blue switch turns on the highest stage.
    CHECK(s.groups.size() == 3);
    CHECK(s.blue_switch == std::vector<std::string>{"stage3"});
    CHECK(s.groups[0].priority == 3);
    CHECK(s.groups[1].priority == 10);
}

TEST_CASE("light setup: the writer is canonical and reads back the same") {
    const auto first = read(kSample);
    const std::string text = codec::native::write_light_setup(first.setup);
    const auto second = read(text);
    CHECK(second.warnings.empty());
    CHECK(codec::native::write_light_setup(second.setup) == text);
    CHECK(second.setup.patterns[0].rows.size() == 2);
    CHECK(*second.setup.lights[0].range == doctest::Approx(14 * model::kUnitsPerMetre));
}

TEST_CASE("light setup: what cannot be read is refused or left out, never crashes") {
    using codec::native::read_light_setup;
    CHECK_FALSE(read_light_setup("").ok());
    CHECK_FALSE(read_light_setup("[[.x]]").ok());
    CHECK_FALSE(read_light_setup("schema = 1\nkind = \"map\"\n").ok());
    CHECK_FALSE(read_light_setup("schema = 2\nkind = \"lights\"\n").ok());
    CHECK_FALSE(read_light_setup("kind = \"lights\"\n").ok());
    CHECK(read("schema = 1\nkind = \"lights\"\nlights = 3\n").setup.empty());

    for (const char* body : {
             "light = 3\n",
             "light = [1, 2]\n",
             "[[lights.light]]\nid = 7\n",
             "[[lights.light]]\nid = \"a\"\n",
             "[[lights.light]]\nid = \"a\"\nposition = [1, 2]\n",
             "[[lights.light]]\nid = \"a\"\nposition = [nan, 0, 0]\n",
             "[[lights.beacon]]\nid = \"b\"\n",
             "[[lights.beacon]]\nid = \"b\"\nposition = [0,0,0]\nbeams = 1e300\nrpm = \"fast\"\n",
             "[[lights.pattern]]\nid = \"p\"\nsteps = 100000\n[[lights.pattern.row]]\non = \"xyz\"\n",
             "[[lights.group]]\nname = \"g\"\nlights = [\"nobody\"]\npatterns = [\"none\"]\n",
             "[[lights.light]]\nid = \"a\"\nlegacy = [-1]\ncorona = { texture = \"../x\" }\n",
         }) {
        CAPTURE(body);
        CHECK_FALSE(read(with_lights(body)).warnings.empty());
    }
    // Cut anywhere, and with any byte changed: an error or a setup, no crash.
    const std::string whole = kSample;
    for (std::size_t n = 0; n < whole.size(); n += 7) {
        (void)read_light_setup(whole.substr(0, n));
        std::string damaged = whole;
        damaged[n] = static_cast<char>(damaged[n] ^ 0x55);
        (void)read_light_setup(damaged);
    }
}

TEST_CASE("light setup: moved lamps, lit polygons and radiation quads read and write back") {
    const auto file = read(with_lights(R"(blue_switch = []

[[lights.light]]
id = "a"
legacy = [3]

[[lights.light.polygon]]
points = [[0, 0, 1], [10, 0, 1], [10, 10, 1]]
color = "#ff000080"
blend = "glow"
texture = "lit.tga"

[lights.light.quad]
corners = [[0, 0, 0], [100, 0, 0], [100, 100, 0], [0, 100, 0]]
texture = "glow.tga"

[[lights.move]]
legacy = 3
position = [5, 6, 7]

[[lights.move]]
legacy = 4
index = 1
position = [1, 2, 3]

[[lights.group]]
name = "stage1"
lights = ["a"]
)"));
    CHECK(file.warnings.empty());
    const std::string text = codec::native::write_light_setup(file.setup);
    const auto again = read(text);
    CHECK(again.warnings.empty());
    CHECK(codec::native::write_light_setup(again.setup) == text);
    for (const model::LightSetup* s : {&file.setup, &again.setup}) {
        CHECK(s->blue_switch.empty()); // said so: not the highest stage
        REQUIRE(s->lights.size() == 1);
        REQUIRE(s->lights[0].polygons.size() == 1);
        const model::LitPolygon& polygon = s->lights[0].polygons[0];
        CHECK(polygon.points.size() == 3);
        CHECK(polygon.blend == model::PolygonBlend::Glow);
        CHECK(polygon.color == model::Color8{255, 0, 0, 128});
        CHECK(polygon.texture == "lit.tga");
        REQUIRE(s->lights[0].glow);
        CHECK(s->lights[0].glow->corners[2] == Vec3{100, 100, 0});
        REQUIRE(s->moves.size() == 2);
        CHECK_FALSE(s->moves[0].index);
        CHECK(*s->moves[1].index == 1);
        CHECK(s->moves[1].position == Vec3{1, 2, 3});
    }
    for (const char* body : {
             "move = 1\n",
             "[[lights.move]]\nposition = [0, 0, 0]\n",
             "[[lights.move]]\nlegacy = 1\nposition = [0, 0]\n",
             "[[lights.light]]\nid = \"a\"\nposition = [0,0,0]\npolygon = [1]\n",
             "[[lights.light]]\nid = \"a\"\nposition = [0,0,0]\n[[lights.light.polygon]]\npoints = "
             "[[0,0,0]]\n",
             "[[lights.light]]\nid = \"a\"\nposition = [0,0,0]\n[[lights.light.polygon]]\npoints = [1, 2, "
             "3]\n",
             "[[lights.light]]\nid = \"a\"\nposition = [0,0,0]\n"
             "quad = { corners = [[0,0,0], [1,0,0], [nan,1,0], [0,1,0]] }\n",
         }) {
        CAPTURE(body);
        CHECK_FALSE(read(with_lights(body)).warnings.empty());
    }
}

TEST_CASE("light setup: emissive glTF surfaces are reserved, read and written back") {
    const auto file = codec::native::read_light_setup(R"(
schema = 1
kind = "lights"

[[lights.light]]
id = "a"
position = [0, 0, 100]

[[lights.group]]
name = "stage1"
lights = ["a"]

[[lights.surface]]
light = "a"
mesh = "lens"
intensity = 2

[[lights.surface]]
light = "a"
model = "head.glb"
position = [1, 2, 3]

[[lights.surface]]
light = "nothing"
mesh = "lens"

[[lights.surface]]
light = "a"
model = "../out.glb"
)");
    REQUIRE(file);
    CHECK(file->warnings.size() == 3); // the unknown light, the path and the then empty entry
    REQUIRE(file->setup.surfaces.size() == 2);
    CHECK(file->setup.surfaces[0].mesh == "lens");
    CHECK(file->setup.surfaces[0].intensity == 2);
    CHECK(file->setup.surfaces[1].model == "head.glb");
    CHECK(file->setup.surfaces[1].position.z == 3);
    const std::string text = codec::native::write_light_setup(file->setup);
    const auto back = codec::native::read_light_setup(text);
    REQUIRE(back);
    CHECK(back->warnings.empty());
    CHECK(codec::native::write_light_setup(back->setup) == text);
}

TEST_CASE("light setup: an empty or wrong list of surfaces") {
    const std::string head = "schema = 1\nkind = \"lights\"\n[lights]\n";
    const auto empty = codec::native::read_light_setup(head + "surface = []\n");
    REQUIRE(empty);
    CHECK(empty->warnings.empty());
    CHECK(empty->setup.surfaces.empty());
    for (const char* bad : {"surface = 3\n", "surface = [1, \"a\"]\n", "surface = [{}]\n",
                            "surface = [{ light = 4, mesh = [] }]\n", "surface = [{ light = \"\" }]\n"}) {
        const auto file = codec::native::read_light_setup(head + bad);
        REQUIRE(file);
        CHECK(file->setup.surfaces.empty());
        CHECK_FALSE(file->warnings.empty());
    }
}

TEST_CASE("light setup: the sidecar sits next to the prototype") {
    CHECK(codec::native::light_setup_path("mod:Prototypes/Vehicles/a.b/car.e4p") ==
          "mod:Prototypes/Vehicles/a.b/car.oelights.toml");
    CHECK(codec::native::light_setup_path("x.y/car") == "x.y/car.oelights.toml");
}

namespace {

model::Light flashing(std::uint32_t id, model::LightGroup group, float rate, float phase, float threshold) {
    model::Light l;
    l.id = id;
    l.group = group;
    l.flash = {rate, phase, threshold, true};
    l.corona = model::Corona{"c.tga", 20};
    return l;
}

} // namespace

TEST_CASE("light setup: legacy lights convert to groups and patterns that look the same") {
    std::vector<model::Light> lights = {
        flashing(1, model::LightGroup::Blue, 1.5f, 0.0f, 0.5f),
        flashing(2, model::LightGroup::Blue, 1.5f, 0.5f, 0.5f),
        flashing(3, model::LightGroup::Blue, 1.5f, 0.0f, 0.5f),
        flashing(4, model::LightGroup::Blue, 3.0f, 0.25f, 0.99f), // a narrow pulse
        flashing(5, model::LightGroup::Blue, 0, 0, 0),            // steady
        flashing(6, model::LightGroup::Head, 1.0f, 0, 0),         // not an emergency light
        flashing(7, model::LightGroup::Special, 1.0f, 0, 0.5f),
    };
    const model::LightSetup s = model::convert_legacy_lights(lights);
    CHECK(s.lights.size() == 6);
    CHECK(s.blue_switch == std::vector<std::string>{"stage3"});
    REQUIRE(s.groups.size() == 2);
    CHECK(s.groups[0].name == "stage3");
    CHECK(s.groups[0].lights == std::vector<std::string>{"blue_5"});
    CHECK(s.groups[0].patterns.size() == 2);
    CHECK(s.groups[1].name == "special");

    // Every converted light is on in the same steps as the legacy flash, at the step's middle.
    for (const model::Light& l : lights) {
        if (l.group != model::LightGroup::Blue || l.flash.rate_hz == 0 || l.flash.threshold > 0.9f) {
            continue;
        }
        const std::string id = "blue_" + std::to_string(l.id);
        bool found = false;
        for (const model::StepPattern& p : s.patterns) {
            for (const model::PatternRow& r : p.rows) {
                if (std::find(r.lights.begin(), r.lights.end(), id) == r.lights.end()) {
                    continue;
                }
                found = true;
                CHECK(p.bpm == doctest::Approx(l.flash.rate_hz * static_cast<float>(p.steps) * 60));
                for (std::uint32_t k = 0; k < p.steps; ++k) {
                    const double t = (k + 0.5) / p.steps / l.flash.rate_hz;
                    const bool legacy = std::sin(2 * std::numbers::pi *
                                                 (l.flash.rate_hz * t + l.flash.phase)) > l.flash.threshold;
                    CHECK(((r.on >> k) & 1) == (legacy ? 1u : 0u));
                }
            }
        }
        CHECK(found);
    }
    // The narrow pulse keeps a step.
    bool narrow = false;
    for (const model::StepPattern& p : s.patterns) {
        for (const model::PatternRow& r : p.rows) {
            narrow = narrow ||
                     (std::find(r.lights.begin(), r.lights.end(), "blue_4") != r.lights.end() && r.on != 0);
        }
    }
    CHECK(narrow);
    // What the converter writes, the reader takes without a word.
    const auto back = read(codec::native::write_light_setup(s));
    CHECK(back.warnings.empty());
    CHECK(back.setup.lights.size() == s.lights.size());
    CHECK(model::convert_legacy_lights({}).empty());
}

TEST_CASE("light setup: hidden legacy lamps read and write back; bad ids are left out") {
    const auto file = codec::native::read_light_setup(
        "schema = 1\nkind = \"lights\"\n[lights]\nhide = [85, 84, 85, -1, \"x\", 4000000000, 7]\n");
    REQUIRE(file);
    CHECK(file->setup.hidden == std::vector<std::uint32_t>{85, 84, 7});
    CHECK_FALSE(file->warnings.empty());
    CHECK_FALSE(file->setup.empty()); // hiding alone is something to apply
    const std::string text = codec::native::write_light_setup(file->setup);
    const auto again = codec::native::read_light_setup(text);
    REQUIRE(again);
    CHECK(again->setup.hidden == file->setup.hidden);
    CHECK(codec::native::write_light_setup(again->setup) == text);
    // A sidecar without the list is as before, and writes none.
    const auto plain = codec::native::read_light_setup("schema = 1\nkind = \"lights\"\n[lights]\n");
    REQUIRE(plain);
    CHECK(plain->setup.hidden.empty());
    CHECK(codec::native::write_light_setup(plain->setup).find("hide") == std::string::npos);
    CHECK(codec::native::read_light_setup("schema = 1\nkind = \"lights\"\n[lights]\nhide = 84\n"));
}
