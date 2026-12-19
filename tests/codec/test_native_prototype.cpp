// Native prototypes (docs/formats/native-prototype.md): the tree, lamps and light setup survive
// the file, a variant is the base plus what differs, and the loader prefers the native file.

#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/prototype.hpp"

#include <doctest/doctest.h>

#include <map>

using namespace oe;
using namespace oe::codec;

namespace {

model::PropertyNode node(std::string name, std::vector<model::Property> props = {},
                         std::vector<model::PropertyNode> children = {}) {
    model::PropertyNode n;
    n.name = std::move(name);
    n.properties = std::move(props);
    n.children = std::move(children);
    return n;
}

model::Property prop(std::string key, model::PropertyValue value) {
    return {std::move(key), std::move(value)};
}

// A prototype shaped like a vehicle: a few properties, doors with ids, and two lamps.
model::PrototypeDefinition sample() {
    model::PrototypeDefinition p;
    p.origin = "legacy:Prototypes/Vehicles/sample.e4p";
    p.tree.path = "mod:Prototypes/Vehicles/sample.e4p";
    model::PropertyNode proto = node(
        "Prototype",
        {prop("Name", std::string("sample")), prop("ModelName", std::string("mod:Models/sample.v3o")),
         prop("CastShadow", 1), prop("mass", 1500.5f), prop("speed", 0.1f), prop("Flags", -1234)},
        {node("Doors", {},
              {node("Child", {prop("ID", 0), prop("PosX", 10.0f), prop("PosY", -20.25f)}),
               node("Child", {prop("ID", 1), prop("PosX", 30.0f), prop("PosY", 20.25f)})}),
         node("commands", {}, {node("command", {prop("name", std::string("Extinguish"))})})});
    p.tree.root.children.push_back(std::move(proto));
    model::Light a;
    a.id = 3;
    a.group = model::LightGroup::Blue;
    a.position = {1, 2, 3.5f};
    a.flash = {2.5f, 0.25f, 0.5f, false};
    a.corona = model::Corona{"corona1.tga", 48};
    model::LitPolygon poly;
    poly.points = {{0, 0, 0}, {10, 0, 0}, {10, 10, 0}};
    poly.color = {255, 0, 0, 128};
    poly.blend = model::PolygonBlend::Glow;
    a.polygons.push_back(poly);
    model::GroundGlow glow;
    glow.corners = {{{0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}}};
    glow.texture = "radiate.tga";
    glow.color = {10, 20, 30, 255};
    a.glow = glow;
    model::Light b;
    b.id = 7;
    b.group = model::LightGroup::Head;
    b.schedule = model::LightSchedule::Night;
    b.states = 3;
    b.position = {-4, 0.1f, 0.2f};
    p.lamps = {a, b};
    model::SetupLight l;
    l.id = "roof";
    l.legacy = {3};
    l.range = 25 * model::kUnitsPerMetre;
    p.setup.lights.push_back(l);
    model::StepPattern pattern;
    pattern.id = "stage3";
    pattern.steps = 4;
    pattern.rows.push_back({{"roof"}, model::WigWag::None, 0b0101});
    p.setup.patterns.push_back(pattern);
    model::LightGroupDef group;
    group.name = "stage3";
    group.priority = 3;
    group.patterns = {"stage3"};
    group.lights = {"roof"};
    p.setup.groups.push_back(group);
    p.setup.blue_switch = {"stage3"};
    return p;
}

model::PropertyNode& proto_node(model::PrototypeDefinition& p) {
    return p.tree.root.children[0];
}

} // namespace

TEST_CASE("native prototype: every part comes back from the file") {
    const model::PrototypeDefinition p = sample();
    const std::string text = native::write_prototype(p);
    CHECK(text.find("schema = 1") == 0);
    std::vector<std::string> warnings;
    auto back = native::read_prototype(text, &warnings);
    REQUIRE(back.ok());
    CHECK(warnings.empty());
    CHECK(back->tree == p.tree);
    CHECK(back->lamps == p.lamps);
    CHECK(back->origin == p.origin);
    // Same bytes again: the file is canonical.
    CHECK(native::write_prototype(*back) == text);
    CHECK(native::write_light_setup(back->setup) == native::write_light_setup(p.setup));
}

TEST_CASE("native prototype: repeating keys and child groups are kept") {
    model::PrototypeDefinition p;
    model::PropertyNode n = node("Prototype", {prop("a", 1), prop("a", 2), prop("b", std::string("x"))},
                                 {node("one"), node("two"), node("three")});
    n.child_groups = {2, 1};
    p.tree.root.children.push_back(n);
    auto back = native::read_prototype(native::write_prototype(p));
    REQUIRE(back.ok());
    CHECK(back->tree == p.tree);
}

TEST_CASE("native prototype: floats that do not fit a double text are exact") {
    model::PrototypeDefinition p;
    p.tree.root.children.push_back(node("Prototype", {prop("x", 0.1f), prop("y", 1.0f), prop("z", 16777216.0f),
                                                      prop("w", 1e-7f), prop("v", -3.4e38f)}));
    auto back = native::read_prototype(native::write_prototype(p));
    REQUIRE(back.ok());
    CHECK(back->tree == p.tree);
}

TEST_CASE("native prototype: bad input is refused or left out, never a crash") {
    CHECK_FALSE(native::read_prototype("schema = 1\nkind = \"map\"\n").ok());
    CHECK_FALSE(native::read_prototype("schema = 9\nkind = \"prototype\"\n").ok());
    CHECK_FALSE(native::read_prototype("not toml [[").ok());
    CHECK_FALSE(native::read_prototype("schema = 1\nkind = \"prototype\"\nextends = \"x\"\n").ok());
    std::vector<std::string> warnings;
    auto odd = native::read_prototype("schema = 1\nkind = \"prototype\"\n[[node]]\nname = 3\n"
                                      "[node.props]\nbad = [1]\ngood = 2\n[[lamp]]\nid = \"x\"\n"
                                      "position = [1, 2]\n",
                                      &warnings);
    REQUIRE(odd.ok());
    CHECK_FALSE(warnings.empty());
    CHECK(odd->lamps.size() == 1);
}

TEST_CASE("native prototype: a variant is the base plus what differs") {
    const model::PrototypeDefinition base = sample();
    model::PrototypeDefinition x = base;
    x.extends = "mod:Prototypes/Vehicles/sample.oeproto.toml";
    model::PropertyNode& proto = proto_node(x);
    proto.properties[1].value = std::string("mod:Models/other.v3o"); // changed
    proto.properties.push_back(prop("Extra", 7));                     // added
    proto.properties.erase(proto.properties.begin() + 5);             // removed (Flags)
    proto.children[0].children[1].properties[1].value = 99.0f;        // door 1's PosX
    proto.children[0].children.push_back(node("Child", {prop("ID", 2), prop("PosX", 1.0f)})); // a door
    proto.children.erase(proto.children.begin() + 1);                  // commands gone
    x.lamps[0].position = {9, 9, 9};
    x.lamps.erase(x.lamps.begin() + 1);
    model::Light c;
    c.id = 11;
    c.position = {1, 1, 1};
    x.lamps.push_back(c);
    x.setup.lights[0].range = 10 * model::kUnitsPerMetre;
    model::Beacon beacon;
    beacon.id = "spin";
    beacon.groups = {"stage3"};
    x.setup.beacons.push_back(beacon);
    x.setup.patterns.clear();
    x.setup.groups[0].patterns.clear();

    const native::Table base_table = native::prototype_table(base);
    const native::Table x_table = native::prototype_table(x);
    const native::Table own = native::diff_prototype(base_table, x_table);
    const std::string text = native::write_prototype_table(own);
    // Only what differs is in the file.
    CHECK(text.find("extends = ") != std::string::npos);
    CHECK(text.find("sample\"") == std::string::npos);        // Name (unchanged) is not repeated
    CHECK(text.find("CastShadow") == std::string::npos);
    CHECK(text.find("roof_bar") == std::string::npos);
    CHECK(text.size() < native::write_prototype(x).size());

    auto reparsed = native::parse_prototype(text);
    REQUIRE(reparsed.ok());
    auto resolved = native::resolve_prototype(base_table, *reparsed);
    REQUIRE(resolved.ok());
    CHECK(native::write_prototype_table(*resolved) == native::write_prototype_table(x_table));
}

TEST_CASE("native prototype: nothing differs, nothing is written") {
    const native::Table base = native::prototype_table(sample());
    model::PrototypeDefinition x = sample();
    x.extends = "base";
    const native::Table own = native::diff_prototype(base, native::prototype_table(x));
    CHECK(own.entries.size() == 4); // schema, kind, origin, extends: nothing of the content
    auto resolved = native::resolve_prototype(base, own);
    REQUIRE(resolved.ok());
    CHECK(native::write_prototype_table(*resolved) == native::write_prototype_table(native::prototype_table(x)));
}

TEST_CASE("native prototype: a changed base reaches the variant") {
    model::PrototypeDefinition base = sample();
    model::PrototypeDefinition variant = base;
    variant.extends = "base";
    proto_node(variant).properties[3].value = 2000.0f; // the variant is heavier
    const native::Table own = native::diff_prototype(native::prototype_table(base), native::prototype_table(variant));

    proto_node(base).properties[1].value = std::string("mod:Models/new_base.v3o"); // the base's model changes
    base.lamps[1].position = {5, 5, 5};
    auto resolved = native::resolve_prototype(native::prototype_table(base), own);
    REQUIRE(resolved.ok());
    auto def = native::prototype_from_table(*resolved);
    REQUIRE(def.ok());
    const model::PropertyNode& p = def->tree.root.children[0];
    CHECK(*p.get_string("ModelName") == "mod:Models/new_base.v3o");
    CHECK(*p.get_float("mass") == 2000.0f);
    CHECK(def->lamps[1].position == Vec3{5, 5, 5});
}

TEST_CASE("native prototype: source labels name the properties a variant changes") {
    const model::PrototypeDefinition base = sample();
    model::PrototypeDefinition x = base;
    proto_node(x).properties[3].value = 1.0f;
    proto_node(x).children[0].children[0].properties[1].value = 0.5f;
    const auto own = native::own_property_paths(native::prototype_table(base), native::prototype_table(x));
    REQUIRE(own.size() == 2);
    CHECK(own[0] == "Prototype@0/mass");
    CHECK(own[1] == "Prototype@0/Doors@0/Child#0/PosX");
}

namespace {

// A file system of strings.
codec::legacy::FileReader files(std::map<std::string, std::string> content) {
    return [content = std::move(content)](const std::string& path) -> std::optional<Bytes> {
        const auto it = content.find(path);
        if (it == content.end()) {
            return std::nullopt;
        }
        return Bytes(it->second.begin(), it->second.end());
    };
}

} // namespace

TEST_CASE("prototype loader: the native file wins over the legacy one") {
    model::PrototypeDefinition p = sample();
    proto_node(p).properties[0].value = std::string("native");
    const auto read = files({{"Prototypes/a.oeproto.toml", native::write_prototype(p)}});
    auto source = legacy::read_prototype_source(read, "Prototypes/a.e4p");
    REQUIRE(source.ok());
    CHECK(source->native);
    CHECK(*source->tree.root.children[0].get_string("Name") == "native");
    CHECK(source->lamps.size() == 2);
    CHECK(source->setup.lights.size() == 1);
    auto tree = legacy::read_prototype_tree(read, "Prototypes/a.e4p");
    REQUIRE(tree.ok());
    CHECK(*tree->root.children[0].get_string("Name") == "native");
    CHECK_FALSE(legacy::read_prototype_source(read, "Prototypes/missing.e4p").ok());
}

TEST_CASE("prototype loader: a broken native file is an error, not a silent fallback") {
    const auto read = files({{"a.oeproto.toml", "schema = 1\nkind = \"prototype\"\n[[[\n"}});
    CHECK_FALSE(legacy::read_prototype_source(read, "a.e4p").ok());
}

TEST_CASE("prototype loader: extends follows a chain and refuses a cycle") {
    const model::PrototypeDefinition base = sample();
    model::PrototypeDefinition variant = base;
    variant.extends = "Prototypes/base.oeproto.toml";
    proto_node(variant).properties[0].value = std::string("variant");
    const native::Table own =
        native::diff_prototype(native::prototype_table(base), native::prototype_table(variant));
    model::PrototypeDefinition third = variant;
    third.extends = "Prototypes/variant.oeproto.toml";
    proto_node(third).properties[2].value = 0;
    const native::Table own3 =
        native::diff_prototype(native::prototype_table(variant), native::prototype_table(third));

    const auto read = files({{"Prototypes/base.oeproto.toml", native::write_prototype(base)},
                             {"Prototypes/variant.oeproto.toml", native::write_prototype_table(own)},
                             {"Prototypes/third.oeproto.toml", native::write_prototype_table(own3)}});
    auto opened = legacy::open_prototype(read, "Prototypes/third.oeproto.toml");
    REQUIRE(opened.ok());
    CHECK(opened->base.has_value());
    CHECK(*opened->definition.tree.root.children[0].get_string("Name") == "variant");
    CHECK(*opened->definition.tree.root.children[0].get_int("CastShadow") == 0);
    CHECK(opened->definition.lamps.size() == 2);

    const auto loop = files({{"a.oeproto.toml", "schema = 1\nkind = \"prototype\"\nextends = \"b.oeproto.toml\"\n"},
                             {"b.oeproto.toml", "schema = 1\nkind = \"prototype\"\nextends = \"a.oeproto.toml\"\n"}});
    CHECK_FALSE(legacy::open_prototype(loop, "a.oeproto.toml").ok());
    const auto missing =
        files({{"a.oeproto.toml", "schema = 1\nkind = \"prototype\"\nextends = \"nowhere.oeproto.toml\"\n"}});
    CHECK_FALSE(legacy::open_prototype(missing, "a.oeproto.toml").ok());
}

TEST_CASE("legacy conversion: lamps become the prototype's own, the sidecar is applied") {
    model::PropertyDocument doc;
    model::PropertyNode lights = node("lights");
    for (const int id : {1, 2, 2, 5}) {
        model::PropertyNode l = node("light", {prop("id", id), prop("lighttype", id == 5 ? 2 : 1), prop("offset", std::string("1, 2, 3"))});
        lights.children.push_back(l);
    }
    model::PropertyNode proto = node("Prototype", {prop("Name", std::string("x"))}, {node("Doors"), lights});
    doc.root.children.push_back(proto);

    model::LightSetup sidecar;
    sidecar.hidden = {1, 9};
    sidecar.moves.push_back({2, 1u, {7, 7, 7}});
    model::SetupLight taking;
    taking.id = "t";
    taking.legacy = {5};
    sidecar.lights.push_back(taking);

    const auto def = legacy::convert_prototype(doc, "Prototypes/x.e4p", &sidecar);
    CHECK(def.origin == "legacy:Prototypes/x.e4p");
    CHECK(def.tree.root.children[0].child("lights") == nullptr);
    CHECK(def.tree.root.children[0].child("Doors") != nullptr);
    REQUIRE(def.lamps.size() == 3); // lamp 1 hidden
    CHECK(def.lamps[0].id == 2);
    CHECK(def.lamps[0].position == Vec3{1, 2, 3});
    CHECK(def.lamps[1].position == Vec3{7, 7, 7}); // the second of id 2
    CHECK(def.lamps[2].id == 5);
    CHECK(def.setup.hidden == std::vector<std::uint32_t>{9}); // a lamp of a part stays hidden
    CHECK(def.setup.moves.empty());
    CHECK(def.setup.lights.size() == 1);
}

TEST_CASE("baked prototype keeps vehicle doors, commands, lamps and setup without its base") {
    auto vehicle = sample();
    vehicle.extends = "mod:Prototypes/base.oeproto.toml";
    auto bytes = native::bake_prototype(vehicle);
    REQUIRE(bytes.ok());
    const legacy::FileReader read = [&](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:Prototypes/car.oeproto") {
            return *bytes;
        }
        return std::nullopt;
    };
    auto loaded = legacy::read_prototype_source(read, "mod:Prototypes/car.e4p");
    REQUIRE(loaded.ok());
    CHECK(loaded->native);
    CHECK(loaded->tree == vehicle.tree);
    CHECK(loaded->lamps == vehicle.lamps);
    CHECK(native::write_light_setup(loaded->setup) == native::write_light_setup(vehicle.setup));
    CHECK(legacy::read_prototype_tree(read, "mod:Prototypes/car.oeproto.toml").ok());
    for (std::size_t n = 0; n < bytes->size(); ++n) {
        CHECK_FALSE(native::read_baked_prototype(ByteView(*bytes).first(n)).ok());
    }
    bytes->back() ^= 1;
    CHECK_FALSE(legacy::read_prototype_source(read, "mod:Prototypes/car.e4p").ok());
}
