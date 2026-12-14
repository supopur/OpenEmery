#include "oe/vfs/container.hpp"

#include <zlib.h>

#include <algorithm>
#include <limits>
#include <string>

namespace oe::vfs {
namespace {

constexpr std::uint8_t kMagic[4] = {0xD3, 0xC0, 0x37, 0x13};
constexpr std::uint32_t kField16 = 0xECC83F2C; // constant in every known file

} // namespace

bool is_container(ByteView data) noexcept {
    return data.size() >= kContainerHeaderSize && std::equal(std::begin(kMagic), std::end(kMagic), data.begin());
}

Result<Bytes> unwrap_container(ByteView data, ContainerInfo* info) {
    if (!is_container(data)) {
        return make_error("not a compressed container");
    }
    ByteReader r(data);
    r.skip(4);
    ContainerInfo ci;
    ci.version = *r.u32();
    ci.declared_size = *r.u32();
    ci.field12 = *r.u32();
    ci.field16 = *r.u32();

    Bytes out(ci.declared_size);
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        return make_error("zlib init failed");
    }
    const ByteView stream = data.subspan(kContainerHeaderSize);
    zs.next_in = const_cast<Bytef*>(stream.data());
    zs.avail_in = static_cast<uInt>(std::min<std::size_t>(stream.size(), std::numeric_limits<uInt>::max()));
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());

    int rc = Z_OK;
    while (zs.avail_out > 0) {
        rc = inflate(&zs, Z_SYNC_FLUSH);
        if (rc == Z_STREAM_END || rc == Z_BUF_ERROR) {
            break; // finished, or input exhausted (unfinished stream)
        }
        if (rc != Z_OK) {
            const std::string msg = zs.msg ? zs.msg : "zlib error";
            inflateEnd(&zs);
            return make_error("corrupt container stream: " + msg);
        }
    }
    ci.stream_finished = (rc == Z_STREAM_END);
    ci.actual_size = zs.total_out;
    inflateEnd(&zs);

    if (ci.actual_size < out.size()) {
        out.resize(ci.actual_size);
        ci.short_payload = true;
    }
    if (info) {
        *info = ci;
    }
    return out;
}

Bytes wrap_container(ByteView payload) {
    uLongf bound = compressBound(static_cast<uLong>(payload.size()));
    Bytes out(kContainerHeaderSize + bound);
    compress2(out.data() + kContainerHeaderSize, &bound, payload.data(), static_cast<uLong>(payload.size()),
              Z_BEST_COMPRESSION);
    out.resize(kContainerHeaderSize + bound);
    auto put32 = [&](std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(v >> (8 * i));
        }
    };
    std::copy(std::begin(kMagic), std::end(kMagic), out.begin());
    put32(4, 1);
    put32(8, static_cast<std::uint32_t>(payload.size()));
    put32(12, 0);
    put32(16, kField16);
    return out;
}

} // namespace oe::vfs
