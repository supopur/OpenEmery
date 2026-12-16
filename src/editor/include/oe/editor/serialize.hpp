#pragma once
// Writing what oe::ByteReader reads: the binary form of commands and journals.

#include "oe/core/bytes.hpp"

#include <bit>
#include <optional>
#include <string>
#include <string_view>

namespace oe::editor {

class ByteWriter {
  public:
    void u8(std::uint8_t v) { out_.push_back(v); }
    void u32(std::uint32_t v) { little(v); }
    void u64(std::uint64_t v) { little(v); }
    void f32(float v) { u32(std::bit_cast<std::uint32_t>(v)); }
    void bytes(ByteView v) { out_.insert(out_.end(), v.begin(), v.end()); }
    // A length and the characters.
    void text(std::string_view v) {
        u32(static_cast<std::uint32_t>(v.size()));
        out_.insert(out_.end(), v.begin(), v.end());
    }

    const Bytes& data() const { return out_; }
    Bytes take() { return std::move(out_); }

  private:
    template <class T> void little(T v) {
        for (std::size_t i = 0; i < sizeof(T); ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }
    Bytes out_;
};

inline std::optional<std::string> read_text(ByteReader& in) {
    const auto size = in.u32();
    if (!size) {
        return std::nullopt;
    }
    const auto v = in.bytes(*size);
    if (!v) {
        return std::nullopt;
    }
    return std::string(v->begin(), v->end());
}

} // namespace oe::editor
