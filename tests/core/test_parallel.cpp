#include "oe/core/parallel.hpp"

#include <doctest/doctest.h>

#include <atomic>
#include <stdexcept>
#include <vector>

TEST_CASE("parallel_for visits every index once, whatever the grain and the threads") {
    for (const std::size_t count : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{1000}}) {
        for (const std::size_t grain : {std::size_t{0}, std::size_t{1}, std::size_t{8}, std::size_t{5000}}) {
            for (const unsigned threads : {0u, 1u, 3u}) {
                std::vector<std::atomic<int>> seen(count);
                oe::parallel_for(count, [&](std::size_t i) { ++seen[i]; }, grain, threads);
                for (const auto& n : seen) {
                    REQUIRE(n == 1);
                }
            }
        }
    }
}

TEST_CASE("parallel_for hands an exception to the caller") {
    CHECK_THROWS_AS(oe::parallel_for(100,
                                     [](std::size_t i) {
                                         if (i == 42) throw std::runtime_error("42");
                                     }),
                    std::runtime_error);
}
