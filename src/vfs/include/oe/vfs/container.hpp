#pragma once
// The original game's compressed container: 20-byte header (magic D3 C0 37 13)
// followed by a zlib stream. Any file may be wrapped. See docs/formats/container.md.

#include "oe/core/bytes.hpp"
#include "oe/core/result.hpp"

#include <cstdint>

namespace oe::vfs {

inline constexpr std::size_t kContainerHeaderSize = 20;

struct ContainerInfo {
    std::uint32_t version = 0;
    std::uint32_t declared_size = 0;
    std::uint32_t field12 = 0;
    std::uint32_t field16 = 0;
    std::size_t actual_size = 0;
    bool stream_finished = false; // zlib stream had a final block
    bool short_payload = false;   // fewer bytes than declared (accepted, see container.md)
};

bool is_container(ByteView data) noexcept;

// Unwraps a container. Unfinished (sync-flushed) streams are accepted; a payload
// shorter than declared is returned as-is with info->short_payload set.
// Fails on a bad header or corrupt zlib data.
Result<Bytes> unwrap_container(ByteView data, ContainerInfo* info = nullptr);

// Wraps data in a container (finished zlib stream), for tests and for writing legacy files.
Bytes wrap_container(ByteView payload);

} // namespace oe::vfs
