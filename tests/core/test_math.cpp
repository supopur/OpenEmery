#include "oe/core/math.hpp"
#include "oe/model/image.hpp"

#include <doctest/doctest.h>

TEST_CASE("Mat4 defaults to identity") {
    const oe::Mat4 m;
    CHECK(m.m[0][0] == 1.0f);
    CHECK(m.m[0][3] == 0.0f);
    CHECK(m == oe::Mat4::identity());
}

TEST_CASE("Image validity") {
    oe::model::Image img{2, 2, std::vector<std::uint8_t>(16)};
    CHECK(img.valid());
    img.rgba.pop_back();
    CHECK_FALSE(img.valid());
}
