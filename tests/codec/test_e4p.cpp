#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/core/text.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <string>

using namespace oe;
using namespace oe::codec::legacy;
using namespace oe::model;

namespace {
PropertyNode named(std::string name) {
    PropertyNode n;
    n.name = std::move(name);
    return n;
}
} // namespace

namespace {

PropertyDocument sample() {
    PropertyDocument doc;
    doc.path = "mod:Prototypes/Test/žebřík.e4p";
    PropertyNode proto{"Prototype", {}, {}, {}};
    proto.set("Name", std::string("Žebřík 消防"));
    proto.set("Placement", 3);
    proto.set("mass", 1250.5f);
    proto.set("color", static_cast<std::int32_t>(0xFF102030u)); // negative as int32
    proto.children.push_back(PropertyNode{"Children", {}, {}, {}});
    proto.children.push_back(PropertyNode{"animations", {}, {}, {}});
    doc.root.children.push_back(std::move(proto));
    return doc;
}

Bytes utf16_file(const std::string& utf8) {
    Bytes b = {0xFF, 0xFE};
    const Bytes body = text::utf8_to_utf16le(utf8);
    b.insert(b.end(), body.begin(), body.end());
    return b;
}

} // namespace

TEST_CASE("binary write then read gives the same document") {
    const PropertyDocument doc = sample();
    auto bytes = write_e4p_binary(doc);
    REQUIRE(bytes.ok());
    CHECK(detect_e4p(*bytes) == E4pEncoding::Binary);
    auto back = read_e4p(*bytes);
    REQUIRE(back.ok());
    CHECK(*back == doc);
    auto again = write_e4p_binary(*back);
    REQUIRE(again.ok());
    CHECK(*again == *bytes);
}

TEST_CASE("binary layout matches the documented grammar") {
    PropertyDocument doc;
    doc.path = "p";
    doc.root.children.push_back(PropertyNode{"N", {Property{"k", 7}}, {}, {}});
    auto bytes = write_e4p_binary(doc);
    REQUIRE(bytes.ok());
    const Bytes expected = {
        1, 0, 0, 0, 'p', 0, // path
        1, 0, 0, 0,         // 1 group
        1, 0, 0, 0,         // of 1 node
        1, 0, 0, 0, 'N', 0, // node name
        0, 0, 0, 0,         // no child groups
        1, 0, 0, 0,         // 1 attribute
        1, 0, 0, 0, 'k', 0, // key
        1, 0, 0, 0,         // type int
        7, 0, 0, 0,         // value
    };
    CHECK(*bytes == expected);
}

TEST_CASE("non-trivial child grouping is preserved") {
    PropertyDocument doc;
    doc.path = "p";
    PropertyNode n{"N", {}, {named("a"), named("b"), named("c")}, {2, 0, 1}};
    doc.root.children.push_back(n);
    auto bytes = write_e4p_binary(doc);
    REQUIRE(bytes.ok());
    auto back = read_e4p_binary(*bytes);
    REQUIRE(back.ok());
    CHECK(back->root.children[0].child_groups == std::vector<std::uint32_t>{2, 0, 1});
    CHECK(*write_e4p_binary(*back) == *bytes);

    doc.root.children[0].child_groups = {5};
    CHECK_FALSE(write_e4p_binary(doc).ok());
}

TEST_CASE("malformed binary input is rejected without crashing") {
    auto bytes = *write_e4p_binary(sample());
    for (std::size_t cut = 0; cut < bytes.size(); cut += 3) {
        const ByteView part(bytes.data(), cut);
        CHECK_FALSE(read_e4p_binary(part).ok());
    }
    Bytes extra = bytes;
    extra.push_back(0);
    CHECK_FALSE(read_e4p_binary(extra).ok());

    const Bytes huge_count = {0xFF, 0xFF, 0xFF, 0x7F, 0, 0, 0, 0};
    CHECK_FALSE(read_e4p_binary(huge_count).ok());

    Bytes bad_type = *write_e4p_binary([] {
        PropertyDocument d;
        d.path = "p";
        d.root.children.push_back(PropertyNode{"N", {Property{"k", 7}}, {}, {}});
        return d;
    }());
    bad_type[bad_type.size() - 8] = 3; // type 3 does not exist
    auto r = read_e4p_binary(bad_type);
    REQUIRE_FALSE(r.ok());
    CHECK(r.error().message.find("unknown attribute type 3") != std::string::npos);
}

TEST_CASE("XML prototype as the original game writes it") {
    const std::string xml = "<Prototype Name=\"Person Physics\">\r\n"
                            "\t<PhysicsObject version=\"0.1\" collMode=\"4\" x=\"0.00000000\">\r\n"
                            "\t\t<RigidBody name=\"pelvis\" R0=\"1.00000000\" />\r\n"
                            "\t</PhysicsObject>\r\n"
                            "</Prototype>\r\n";
    E4pEncoding enc{};
    auto doc = read_e4p(utf16_file(xml), &enc);
    REQUIRE(doc.ok());
    CHECK(enc == E4pEncoding::Xml);
    const PropertyNode* proto = doc->root.child("Prototype");
    REQUIRE(proto);
    CHECK(*proto->get_string("Name") == "Person Physics");
    const PropertyNode* phys = proto->child("PhysicsObject");
    REQUIRE(phys);
    CHECK(*phys->get_int("collMode") == 4);
    CHECK(*phys->child("RigidBody")->get_float("R0") == 1.0f);
}

TEST_CASE("lenient XML: what TinyXML accepted, we accept") {
    const std::string xml = "<!-- old -- block -->\n"
                            "<stylesheet a=\"1\" a=\"2\"/>\n"
                            "<dialog title=\"Schulte & Sohn\"/>\n";
    auto doc = read_e4p(utf16_file(xml));
    REQUIRE(doc.ok());
    REQUIRE(doc->root.children.size() == 2);
    CHECK(doc->root.children[0].properties.size() == 2); // duplicates kept, first wins on lookup
    CHECK(*doc->root.children[0].get_int("a") == 1);
    CHECK(*doc->root.children[1].get_string("title") == "Schulte & Sohn");

    CHECK_FALSE(read_e4p(utf16_file("<a><b></a>")).ok());

    // A stray closing tag after the last element (base UI/Game/ingame_defs.xml).
    auto stray = read_e4p(utf16_file("<stylesheet><define id=\"x\"/></stylesheet>\r\n</dialog> \r\n"));
    REQUIRE(stray.ok());
    REQUIRE(stray->root.children.size() == 1);
    CHECK(stray->root.children[0].name == "stylesheet");
    CHECK_FALSE(read_e4p(utf16_file("<a></a></b><c/>")).ok());
    CHECK_FALSE(read_e4p(utf16_file("<a><b></a></c>")).ok());
    CHECK_FALSE(read_e4p(utf16_file("<a><b></b>")).ok());

    // A closing tag inside an element that closes nothing open there: a block commented out
    // by its start tag only (the shape of tests/codec/test_freeplay_params.cpp's first file).
    const std::string bferf = "<freeplayparameters x=\"a>b\"><StartBudget value=\"4000000\"/>\r\n"
                              "<!--<EFPBomber> <!-- a bomber -->\r\n"
                              "  <!--<Enabled value=\"0\" />\r\n  <AverageFrequency value=\"0.1\" />\r\n"
                              "  <!-- MaxDistance: in metres -->\r\n  <MaxDistance value=\"50\"/>\r\n"
                              "</EFPBomber>-->\r\n<EFPPickpocketing><Enabled value=\"1\"/></EFPPickpocketing>\r\n"
                              "</freeplayparameters>";
    auto fp = read_e4p(utf16_file(bferf));
    REQUIRE(fp.ok());
    REQUIRE(fp->root.children.size() == 1);
    const PropertyNode& params = fp->root.children[0];
    CHECK(*params.child("StartBudget")->get_int("value") == 4000000);
    CHECK(params.child("MaxDistance") != nullptr); // the bomber's last field, now loose
    CHECK(params.child("EFPPickpocketing") != nullptr);
    CHECK(params.child("EFPBomber") == nullptr);
}

TEST_CASE("Windows-1252 and UTF-8 XML are decoded to UTF-8") {
    const std::string cp1252 = "<s n=\"Gr\xFC\xDF" "e\"/>";
    auto doc = read_e4p(Bytes(cp1252.begin(), cp1252.end()));
    REQUIRE(doc.ok());
    CHECK(*doc->root.children[0].get_string("n") == "Grüße");
}

TEST_CASE("a binary file whose path length byte is '<' is still binary") {
    PropertyDocument doc;
    doc.path = std::string(60, 'x'); // length 60 = 0x3C = '<'
    doc.root.children.push_back(named("Prototype"));
    auto bytes = write_e4p_binary(doc);
    REQUIRE(bytes.ok());
    CHECK((*bytes)[0] == '<');
    CHECK(detect_e4p(*bytes) == E4pEncoding::Binary);
    CHECK(read_e4p(*bytes).ok());
}

TEST_CASE("declared fire class parses cleanly from materials XML and prototype XML") {
    const std::string mats_xml =
        "<Materials>\n"
        "  <material name=\"LegacyKitchen\" combustion=\"2000\" maxtemp=\"2000\" burntime=\"120\" "
        "chargetime=\"5\" cooling=\"10\" heatres=\"0\" force=\"0\" forceradius=\"0\" explode=\"0\" />\n"
        "  <material name=\"ModernFryer\" combustion=\"2000\" maxtemp=\"2000\" burntime=\"120\" "
        "chargetime=\"5\" cooling=\"10\" heatres=\"0\" force=\"0\" forceradius=\"0\" explode=\"0\" "
        "fireclass=\"cooking_oil\" />\n"
        "  <material name=\"Switchgear\" combustion=\"5000\" maxtemp=\"2000\" burntime=\"60\" "
        "chargetime=\"10\" cooling=\"20\" heatres=\"0\" force=\"0\" forceradius=\"0\" explode=\"0\" "
        "fireclass=\"E\" />\n"
        "</Materials>\n";
    auto mats = read_fire_materials(Bytes(mats_xml.begin(), mats_xml.end()));
    REQUIRE(mats.ok());
    CHECK(mats->bad_values == 0);
    REQUIRE(mats->materials.materials.size() == 3);
    CHECK_FALSE(mats->materials.materials[0].fire_class.has_value());
    CHECK(mats->materials.materials[1].fire_class == FireClass::CookingOil);
    CHECK(mats->materials.materials[2].fire_class == FireClass::Electrical);

    const std::string proto_xml =
        "<Prototype Name=\"Cabinet\" Material=\"Box\" FireClass=\"Electrical\">\n"
        "  <Children>\n"
        "    <FireChild Name=\"F0\" ID=\"1\" PosX=\"0\" PosY=\"0\" PosZ=\"0\" InnerRadius=\"50\" "
        "OuterRadius=\"100\" Material=\"Wood\" />\n"
        "    <FireChild Name=\"F1\" ID=\"2\" PosX=\"10\" PosY=\"0\" PosZ=\"0\" InnerRadius=\"50\" "
        "OuterRadius=\"100\" Material=\"Fat\" FireClass=\"cooking_oil\" />\n"
        "  </Children>\n"
        "</Prototype>\n";
    auto doc = read_e4p(utf16_file(proto_xml));
    REQUIRE(doc.ok());
    const FirePrototype fp = fire_prototype(*doc);
    CHECK(fp.fire_class == FireClass::Electrical);
    REQUIRE(fp.children.size() == 2);
    CHECK_FALSE(fp.children[0].fire_class.has_value());
    CHECK(fp.children[1].fire_class == FireClass::CookingOil);
}

TEST_CASE("hydrants are recognised by prototype name") {
    CHECK(is_hydrant_name("Hydrant"));
    CHECK(is_hydrant_name("Hydrant 1"));
    CHECK(is_hydrant_name("hydrant2"));
    CHECK(is_hydrant_name("Hydrant 2 open"));
    CHECK_FALSE(is_hydrant_name("Hydrant Sign"));
    CHECK_FALSE(is_hydrant_name("Hydrantenschild"));
    CHECK_FALSE(is_hydrant_name("Z Hydrant"));
    CHECK_FALSE(is_hydrant_name(""));
}

TEST_CASE("campaign sirens follow vehicle type") {
    CHECK(campaign_siren(7).ends_with("Emsiren01.wav"));
    CHECK(campaign_siren(14).ends_with("Emsiren02.wav"));
    CHECK(campaign_siren(3).ends_with("Emsiren03.wav"));
    CHECK(campaign_siren(24).ends_with("Emsiren04.wav"));
    CHECK(campaign_siren(10).ends_with("Emsiren05.wav"));
    CHECK(campaign_siren(22).empty()); // rescue helicopter
    CHECK(campaign_siren(0).empty());
}

TEST_CASE("door actions distinguish a locked inner door from the entrance") {
    PropertyDocument doc;
    auto proto = named("Prototype");
    auto doors = named("Doors");
    for (int i = 0; i < 3; ++i) {
        auto child = named("Child");
        auto door = named("Door");
        door.set("ActionType", std::int32_t{i == 0 ? 16 : 17});
        door.set("Entrance", std::int32_t{i == 2 ? 1 : 0});
        child.children.push_back(door);
        doors.children.push_back(child);
    }
    proto.children.push_back(doors);
    doc.root.children.push_back(proto);
    const auto unit = unit_prototype(doc);
    REQUIRE(unit.doors.size() == 3);
    CHECK_FALSE(unit.doors[0].initially_locked);
    CHECK(unit.doors[1].initially_locked);
    CHECK_FALSE(unit.doors[2].initially_locked);
}

TEST_CASE("jump pad identification uses the exact deployed prototype name ignoring case") {
    Map map;
    map.objects.resize(3);
    map.objects[0].prototype = "mod:replacement.e4p";
    map.objects[1].prototype = "mod:jumppad02.e4p";
    map.objects[2].prototype = "mod:sign.e4p";
    const FileReader read = [](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:replacement.e4p") return utf16_file(R"(<Prototype Name="jUMP pAD 02"/>)");
        if (path == "mod:jumppad02.e4p") return utf16_file(R"(<Prototype Name="Jump Pad 01"/>)");
        if (path == "mod:sign.e4p") return utf16_file(R"(<Prototype Name="Jump Pad 02 sign"/>)");
        return std::nullopt;
    };
    const auto units = unit_prototypes(read, map);
    REQUIRE(units.size() == 1);
    REQUIRE(units.contains("mod:replacement.e4p"));
    CHECK(units.at("mod:replacement.e4p").jumppad);
}

TEST_CASE("open houses retain only enabled and complete jump pad targets") {
    PropertyDocument doc;
    doc.root.children.push_back(named("Prototype"));
    auto& proto = doc.root.children.back();
    proto.children.push_back(named("JumppadTarget"));
    auto& pad = proto.children.back();
    pad.set("IsUsed", std::int32_t{1});
    pad.set("PosX", 12.0f);
    pad.set("PosY", -8.0f);
    CHECK_FALSE(unit_prototype(doc).jumppad_target);
    pad.set("PosZ", -50.0f);
    pad.set("m00", 0.0f);
    pad.set("m03", 1.0f);
    const auto unit = unit_prototype(doc);
    REQUIRE(unit.jumppad_target);
    CHECK(unit.jumppad_target->x == 12.0f);
    CHECK(unit.jumppad_target->y == -8.0f);
    CHECK(unit.jumppad_target->z == -50.0f);
    CHECK(unit.jumppad_heading == doctest::Approx(1.5707963));
    pad.set("IsUsed", std::int32_t{0});
    CHECK_FALSE(unit_prototype(doc).jumppad_target);
}

TEST_CASE("object prototypes retain their normal surface terrain") {
    PropertyDocument doc;
    doc.root.children.push_back(named("Prototype"));
    CHECK(unit_prototype(doc).surface_terrain.empty());
    doc.root.children.front().set("TerrainNameN", std::string("Barricade"));
    CHECK(unit_prototype(doc).surface_terrain == "Barricade");
}

TEST_CASE("person prototypes: Shot resistance and the OpenEmery vest") {
    PropertyDocument doc;
    PropertyNode proto = named("Prototype");
    proto.set("Role", std::int32_t{2});
    proto.set("SquadType", std::int32_t{2});
    proto.set("Name", std::string{"Patrol Officer"});
    proto.set("OEVest", 0.7f);
    PropertyNode res = named("Resistance");
    PropertyNode shot = named("Type");
    shot.set("index", std::int32_t{2});
    shot.set("value", 100.0f);
    res.children.push_back(shot);
    proto.children.push_back(res);
    doc.root.children.push_back(proto);
    const UnitPrototype u = unit_prototype(doc);
    CHECK(u.label == "Patrol Officer");
    REQUIRE(u.person);
    CHECK(u.person->squad_type == 2);
    CHECK(u.person->resistance[2] == doctest::Approx(100));
    CHECK(u.person->vest == doctest::Approx(0.7f));

    doc.root.children[0].set("OEVest", 4.0f); // a share: at most 1
    CHECK(unit_prototype(doc).person->vest == doctest::Approx(1));
}

TEST_CASE("prototypes: the livery behind a unit's name") {
    PropertyDocument doc;
    CHECK(oe::codec::legacy::prototype_livery(doc).empty());
    doc.root.children.push_back(named("Prototype"));
    CHECK(oe::codec::legacy::prototype_livery(doc).empty());
    doc.root.children[0].set("OELivery", std::string{"mod:OpenEmery\\Liveries\\north.png"});
    CHECK(oe::codec::legacy::prototype_livery(doc) == "OpenEmery/Liveries/north.png");
}

TEST_CASE("attached prototypes: parsed once, and one that is off adds no hose connector") {
    const std::string part = "<Prototype Name=\"Coupling\">\n"
                             "  <Superstructures><Child Name=\"connector0\" PosX=\"1\" /></Superstructures>\n"
                             "</Prototype>\n";
    const std::string vehicle =
        "<Prototype Name=\"Tender\">\n"
        "  <Children>\n"
        "    <Child Name=\"front\" Filename=\"mod:part.e4p\" PosX=\"10\" />\n"
        "    <Child Name=\"rear\" Filename=\"mod:part.e4p\" PosX=\"-10\" Instantiate=\"0\" />\n"
        "  </Children>\n"
        "</Prototype>\n";
    int part_reads = 0;
    const FileReader read = [&](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:part.e4p") {
            ++part_reads;
            return utf16_file(part);
        }
        if (path == "mod:a.e4p" || path == "mod:b.e4p") {
            return utf16_file(vehicle);
        }
        return std::nullopt;
    };
    const auto units = unit_prototypes(read, Map{}, {}, {"mod:a.e4p", "mod:b.e4p"});
    CHECK(part_reads == 1);
    REQUIRE(units.contains("mod:a.e4p"));
    const auto& connectors = units.at("mod:a.e4p").connectors;
    REQUIRE(connectors.size() == 1);
    CHECK(connectors[0].x == doctest::Approx(11.0f));
}

TEST_CASE("open house: enabled named controls have their own actor and world transform") {
    const std::string floor = R"(<Prototype Name="Station">
      <Children>
        <Child ID="42" Name="panel" Filename="mod:panel.e4p" PosX="20" Instantiate="0" />
        <Child ID="43" Name="off" Filename="mod:panel.e4p" Instantiate="0" />
        <Child ID="44" Name="" Filename="mod:panel.e4p" />
        <Child ID="45" Name="bed" Filename="mod:bed.e4p" />
      </Children>
    </Prototype>)";
    Map map;
    auto& house = map.objects.emplace_back();
    house.id = 8;
    house.prototype = "mod:house.e4p";
    house.kind = MapObjectKind::OpenHouse;
    house.position = {30, 70, 0};
    house.rotation.m[0] = {0, -1, 0};
    house.rotation.m[1] = {1, 0, 0};
    house.children.push_back(42);
    map.entities.emplace_back().id = 32;
    place_house_controls([&](const std::string& path) -> std::optional<Bytes> {
        if (path == "mod:house.e4p") return utf16_file(floor);
        if (path == "mod:panel.e4p") return utf16_file(R"(<Prototype Name="panel" Flags="4" />)");
        if (path == "mod:bed.e4p") return utf16_file(R"(<Prototype Name="bed" Flags="0" />)");
        return std::nullopt;
    }, map);
    REQUIRE(map.objects.size() == 2);
    const auto& panel = map.objects.back();
    CHECK(panel.id == 33);
    CHECK(panel.name == "panel");
    CHECK(panel.prototype == "mod:panel.e4p");
    CHECK(panel.position == Vec3{30, 90, 0});
}

TEST_CASE("open house floors are known by their folder and name") {
    using oe::codec::legacy::is_open_house_floor;
    CHECK(is_open_house_floor("mod:Models/OpenHouses/factory03/floor.v3o"));
    CHECK(is_open_house_floor("mod:Models\\OpenHouses\\fitness01\\Fitness01_Floor.V3O"));
    CHECK_FALSE(is_open_house_floor("mod:Models/OpenHouses/factory03/walls.v3o"));
    CHECK_FALSE(is_open_house_floor("mod:Models/OpenHouses/floor_shop/walls.v3o"));
    CHECK_FALSE(is_open_house_floor("mod:Models/Vehicles/Train/floor.v3o"));
    CHECK_FALSE(is_open_house_floor("floor.v3o"));
}
