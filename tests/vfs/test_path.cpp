#include "oe/vfs/path.hpp"

#include <doctest/doctest.h>

using namespace oe::vfs;

TEST_CASE("normalize") {
    CHECK(normalize("Prototypes\\Vehicles\\01 Rettungsdienst\\rtw.e4p") == "Prototypes/Vehicles/01 Rettungsdienst/rtw.e4p");
    CHECK(normalize("/a//b/./c/") == "a/b/c");
    CHECK(normalize("a/../../b") == "b");
    CHECK(normalize("") == "");
}

TEST_CASE("fold_case lowers ASCII only") {
    CHECK(fold_case("Models/Vehicles/RTW.V3O") == "models/vehicles/rtw.v3o");
    CHECK(fold_case("Č/Ü") == "Č/Ü");
}

TEST_CASE("virtual paths compose Unicode before ASCII folding and preserve undecoded bytes") {
    CHECK(fold_case(normalize("Units\\U\u0301jezd")) == "units/Újezd");
    CHECK(normalize("Models/Bru\u0308cke") == "Models/Brücke");
    CHECK(normalize("Maps/Hradis\u030cte\u030c") == "Maps/Hradiště");
    CHECK(normalize("Models/H\u2082O") != normalize("Models/H2O"));
    CHECK(normalize("Models/M\x81ller") == "Models/M\x81ller");
}

TEST_CASE("parse device prefix") {
    auto p = parse("MOD:\\Prototypes\\x.e4p");
    CHECK(p.device == "mod");
    CHECK(p.path == "Prototypes/x.e4p");
    CHECK(parse("mod:/Maps/a.e4m").path == "Maps/a.e4m");
    CHECK(parse("C:\\Games\\a.txt").device.empty()); // drive letter, not a device
    CHECK(parse("dir/with:colon").device.empty());
}
