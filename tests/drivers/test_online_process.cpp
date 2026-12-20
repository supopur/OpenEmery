#include "oe/drivers/online_process.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdlib>
#include <thread>

TEST_CASE("online: the game can send a request and read the helper reply over SDL pipes") {
    using namespace std::chrono_literals;
    // The host handshake is local. Avoid the default DNS lookup and never send a publish request.
#ifdef _WIN32
    REQUIRE(_putenv_s("OE_DIRECTORY", "127.0.0.1:1") == 0);
#else
    REQUIRE(setenv("OE_DIRECTORY", "127.0.0.1:1", 1) == 0);
#endif
    auto helper = oe::drivers::OnlineProcess::start({"host", "auto", "private", "open", "Test", "Base"});
    REQUIRE_MESSAGE(helper, (helper ? "" : helper.error().message));
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < deadline) {
        auto reply = (*helper)->poll();
        REQUIRE_MESSAGE(reply, (reply ? "" : reply.error().message));
        if (*reply) {
            const auto& fields = **reply;
            REQUIRE(fields.size() == 2);
            CHECK(fields[0] == "host");
            CHECK(fields[1].size() == 48);
            return;
        }
        std::this_thread::sleep_for(5ms);
    }
    FAIL("No reply from the internet helper");
}
