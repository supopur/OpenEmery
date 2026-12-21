#include "oe/ui/ticker.hpp"

#include <doctest/doctest.h>

#include <string>

using oe::ui::Ticker;

namespace {
float ten_per_byte(const std::string& s) {
    return 10.0f * static_cast<float>(s.size());
}
} // namespace

TEST_CASE("Ticker: a new text joins behind the line without moving it") {
    Ticker ticker;
    ticker.add("first message", 100, ten_per_byte);
    REQUIRE(ticker.items().size() == 1);
    CHECK(ticker.items()[0].x == 100); // enters from the right
    ticker.advance(0.1);
    const float x = ticker.items()[0].x;
    CHECK(x == doctest::Approx(100 - Ticker::kSpeed * 0.1));
    ticker.add("second", 100, ten_per_byte);
    CHECK(ticker.items()[0].x == x);
    CHECK(ticker.items()[1].x == doctest::Approx(x + ticker.items()[0].width));
    CHECK(ticker.items()[1].text == "   +   second");
}

TEST_CASE("Ticker: every text runs off the left edge whole, and a long frame does not jump") {
    Ticker ticker;
    ticker.add("abc", 100, ten_per_byte);
    ticker.advance(60.0); // counts as one longest step
    REQUIRE(ticker.items().size() == 1);
    CHECK(ticker.items()[0].x == doctest::Approx(100 - Ticker::kSpeed * Ticker::kLongestStep));
    int steps = 0;
    while (!ticker.items().empty() && steps < 1000) {
        CHECK(ticker.items()[0].x + ticker.items()[0].width > 0);
        ticker.advance(0.05);
        ++steps;
    }
    CHECK(ticker.items().empty());
    ticker.add("later", 100, ten_per_byte);
    CHECK(ticker.items()[0].x == 100);
    CHECK(ticker.items()[0].text == "later"); // nothing before it: no "+"
}

TEST_CASE("Ticker: the speed does not depend on the frame rate") {
    Ticker slow, fast;
    slow.add("abc", 500, ten_per_byte);
    fast.add("abc", 500, ten_per_byte);
    for (int i = 0; i < 60; ++i) {
        slow.advance(1.0 / 30.0);
    }
    for (int i = 0; i < 288; ++i) {
        fast.advance(1.0 / 144.0);
    }
    CHECK(slow.items()[0].x == doctest::Approx(500 - 2.0 * Ticker::kSpeed).epsilon(0.001));
    CHECK(fast.items()[0].x == doctest::Approx(slow.items()[0].x).epsilon(0.001));
}

TEST_CASE("Ticker: tutorial speed controls existing messages") {
    Ticker ticker;
    ticker.add("message", 100, ten_per_byte);
    ticker.advance(0.1, 0);
    CHECK(ticker.items().front().x == 100);
    ticker.advance(0.1, 90);
    CHECK(ticker.items().front().x == doctest::Approx(91));
}
