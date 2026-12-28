#include "oe/codec/image/image.hpp"
#include "oe/codec/native/mod_info.hpp"

#include <doctest/doctest.h>

using namespace oe;
using namespace oe::codec;

TEST_CASE("mod info: menu and loading settings read back as written") {
    model::ModInfo info{"kh", "KH", "1.2.3", "me", "About it"};
    const std::string plain = native::write_mod_info(info);
    CHECK(plain.find("menu") == std::string::npos); // nothing about what is not set
    info.icon = "icon.png";
    info.em4_version = "1.3";
    info.menu = {"mod:UI/menu.mpg", "Maps/town.e4m"};
    info.loading = {{"UI/a.jpg", "UI/b.jpg"}, {"Prototypes/Vehicles/x.e4p"}};
    std::int64_t schema = 0;
    std::vector<std::string> warnings;
    const auto back = native::read_mod_info(native::write_mod_info(info), &schema, &warnings);
    REQUIRE(back.ok());
    CHECK(*back == info);
    CHECK(schema == native::kModInfoSchema);
    CHECK(warnings.empty());
}

TEST_CASE("mod info: dynamic, one text for a list, and mistakes that are left out") {
    std::vector<std::string> warnings;
    const auto info = native::read_mod_info("schema = 1\nkind = \"mod\"\nname = \"N\"\ncolour = 3\n"
                                            "[menu]\nbackground = \"dynamic\"\nmap = 4\n"
                                            "[loading]\nimages = \"UI/one.png\"\nvehicles = [\"a.e4p\", 5]\n",
                                            nullptr, &warnings);
    REQUIRE(info.ok());
    CHECK(info->menu == model::ModMenu{});
    CHECK(info->loading.images == std::vector<std::string>{"UI/one.png"});
    CHECK(info->loading.vehicles == std::vector<std::string>{"a.e4p"});
    CHECK(warnings.size() == 3);
    CHECK_FALSE(native::read_mod_info("schema = 1\nkind = \"map\"\n").ok());
    CHECK_FALSE(native::read_mod_info("schema = \n").ok());
}

TEST_CASE("mod info: a legacy mod is ported, and fills what its mod.toml leaves out") {
    model::ModInfo legacy;
    legacy.name = "BFERF v1.0.2 Final";
    legacy.author = "Team";
    legacy.em4_version = "1.3";
    const auto ported = native::port_mod_info(legacy, true);
    CHECK(ported.id == "bferf_v1_0_2_final");
    CHECK(ported.icon == "e4mod.dds");
    CHECK(native::port_mod_info({}, false).id == "mod");
    model::ModInfo toml;
    toml.name = "Other";
    const auto merged = native::merge_mod_info(toml, legacy);
    CHECK(merged.name == "Other");
    CHECK(merged.author == "Team");
    CHECK(merged.em4_version == "1.3");
}

TEST_CASE("mod info: a map's picture has one name however the map is written") {
    using model::MapView;
    const std::string path = "OpenEmery/Screens/maps.freeplay01.top.jpg";
    CHECK(native::map_picture_path({"mod:Maps/FreePlay01.e4m", MapView::Top}) == path);
    CHECK(native::map_picture_path({"Maps\\freeplay01.oemap", MapView::Top}) == path);
    CHECK(native::map_picture_path({"maps/freeplay01/map.toml", MapView::Top}) == path);
    CHECK(native::map_picture_path({"maps/freeplay01.e4m", MapView::Night}) != path);
    CHECK(native::is_video("UI/Menu.MPG"));
    CHECK_FALSE(native::is_video("UI/menu.png"));
}

TEST_CASE("write_jpeg gives a picture that reads back at its size") {
    model::Image image;
    image.width = 16;
    image.height = 8;
    image.rgba.assign(std::size_t{16} * 8 * 4, 200);
    const auto jpeg = image::write_jpeg(image);
    REQUIRE(jpeg.ok());
    const auto back = image::read_image(*jpeg);
    REQUIRE(back.ok());
    CHECK(back->width == 16);
    CHECK(back->height == 8);
}
