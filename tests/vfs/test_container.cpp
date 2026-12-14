#include "oe/vfs/container.hpp"

#include <doctest/doctest.h>
#include <zlib.h>

#include <string>

using namespace oe::vfs;

TEST_CASE("container round trip") {
    const std::string text = "[VNUM=1.43]\r\n// test payload\r\n";
    const oe::ByteView payload(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    const oe::Bytes wrapped = wrap_container(payload);
    CHECK(is_container(wrapped));
    ContainerInfo info;
    auto out = unwrap_container(wrapped, &info);
    REQUIRE(out.ok());
    CHECK(std::string(out->begin(), out->end()) == text);
    CHECK(info.version == 1);
    CHECK(info.stream_finished);
    CHECK_FALSE(info.short_payload);
}

TEST_CASE("unfinished (sync-flushed) stream is accepted") {
    const std::string text(5000, 'x');
    oe::Bytes z(compressBound(static_cast<uLong>(text.size())) + 64);
    z_stream zs{};
    deflateInit(&zs, 9);
    zs.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    zs.avail_in = static_cast<uInt>(text.size());
    zs.next_out = z.data();
    zs.avail_out = static_cast<uInt>(z.size());
    deflate(&zs, Z_SYNC_FLUSH); // no Z_FINISH: like some files of the original game
    z.resize(zs.total_out);
    deflateEnd(&zs);

    oe::Bytes file = wrap_container({});
    file.resize(kContainerHeaderSize);
    file[8] = static_cast<std::uint8_t>(text.size() & 0xFF);
    file[9] = static_cast<std::uint8_t>(text.size() >> 8);
    file.insert(file.end(), z.begin(), z.end());

    ContainerInfo info;
    auto out = unwrap_container(file, &info);
    REQUIRE(out.ok());
    CHECK(out->size() == text.size());
    CHECK_FALSE(info.stream_finished);
}

TEST_CASE("short payload is returned with a flag") {
    const std::string text = "abc";
    oe::Bytes file = wrap_container({reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    file[8] = 10; // declare more than the stream holds
    ContainerInfo info;
    auto out = unwrap_container(file, &info);
    REQUIRE(out.ok());
    CHECK(out->size() == 3);
    CHECK(info.short_payload);
}

TEST_CASE("bad data is rejected") {
    CHECK_FALSE(unwrap_container(oe::Bytes{1, 2, 3}).ok());
    oe::Bytes file = wrap_container({});
    file.resize(kContainerHeaderSize);
    file[8] = 16; // declared size
    file.insert(file.end(), {0x12, 0x34, 0x56});
    CHECK_FALSE(unwrap_container(file).ok());
}
