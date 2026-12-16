#pragma once
// Reading and writing protocol values (docs/multiplayer.md "Encoding"): little-endian,
// counts and ids as varints, every read bounds-checked. A struct is sent by listing its
// members in `template <class A> void fields(A&, T&)` in this namespace; an enum needs an
// `enum_max(A&, E)` here, and larger values are refused.

#include "oe/core/bytes.hpp"
#include "oe/core/math.hpp"
#include "oe/sim/ids.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace oe::net::wire {

inline constexpr std::size_t kMaxString = 1u << 20;

class Writer {
  public:
    explicit Writer(Bytes& out) : out_(out) {}
    Bytes& raw() { return out_; }
    template <class... T> void operator()(const T&... v) { (put(v), ...); }

    void u8(std::uint8_t v) { out_.push_back(v); }
    void varint(std::uint64_t v) {
        while (v >= 0x80) {
            out_.push_back(static_cast<std::uint8_t>(v | 0x80));
            v >>= 7;
        }
        out_.push_back(static_cast<std::uint8_t>(v));
    }

    void put(bool v) { u8(v ? 1 : 0); }
    void put(std::uint8_t v) { u8(v); }
    void put(std::uint16_t v) { varint(v); }
    void put(std::uint32_t v) { varint(v); }
    void put(std::uint64_t v) { varint(v); }
    void put(std::int32_t v) {
        varint((static_cast<std::uint32_t>(v) << 1) ^ static_cast<std::uint32_t>(v >> 31));
    }
    void put(float v) {
        std::uint32_t bits;
        std::memcpy(&bits, &v, 4);
        for (int i = 0; i < 4; ++i) {
            out_.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
        }
    }
    void put(double v) {
        std::uint64_t bits;
        std::memcpy(&bits, &v, 8);
        for (int i = 0; i < 8; ++i) {
            out_.push_back(static_cast<std::uint8_t>(bits >> (8 * i)));
        }
    }
    void put(const std::string& s) {
        varint(s.size());
        out_.insert(out_.end(), s.begin(), s.end());
    }
    void put(sim::ObjectId v) { varint(v.value); }
    void put(sim::PlayerId v) { varint(v.value); }
    void put(sim::FireId v) { varint(v.value); }
    void put(Vec3 v) {
        put(v.x);
        put(v.y);
        put(v.z);
    }
    void put(const Mat3& m) {
        for (const auto& row : m.m) {
            for (const float v : row) {
                put(v);
            }
        }
    }
    template <class T> void put(const std::vector<T>& v) {
        varint(v.size());
        for (const T& item : v) {
            put(item);
        }
    }
    template <class T, std::size_t N> void put(const std::array<T, N>& v) {
        for (const T& item : v) {
            put(item);
        }
    }
    template <class T> void put(const std::optional<T>& v) {
        put(v.has_value());
        if (v) {
            put(*v);
        }
    }
    template <class A, class B> void put(const std::pair<A, B>& v) {
        put(v.first);
        put(v.second);
    }
    template <class E>
        requires std::is_enum_v<E>
    void put(E v) {
        u8(static_cast<std::uint8_t>(v));
    }
    template <class T>
        requires std::is_class_v<T>
    void put(const T& v) {
        fields(*this, const_cast<T&>(v)); // fields() lists members for writing and reading alike
    }

  private:
    Bytes& out_;
};

class Reader {
  public:
    // `finite`: refuse numbers that are not finite (what a server takes from a client).
    explicit Reader(ByteReader& in, bool finite = false) : in_(in), finite_(finite) {}
    template <class... T> void operator()(T&... v) { (get(v), ...); }
    bool ok() const { return error_ == nullptr; }
    ByteReader& raw() { return in_; }
    const char* error() const { return error_ ? error_ : ""; }
    void fail(const char* what) {
        if (!error_) {
            error_ = what;
        }
    }

    std::uint8_t u8() {
        if (const auto v = in_.u8(); ok() && v) {
            return *v;
        }
        fail("truncated");
        return 0;
    }
    std::uint64_t varint() {
        std::uint64_t v = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            const std::uint8_t b = u8();
            v |= static_cast<std::uint64_t>(b & 0x7f) << shift;
            if ((b & 0x80) == 0) {
                return v;
            }
        }
        fail("number too long");
        return 0;
    }
    // A count of items that take at least a byte each.
    std::size_t count() {
        const std::uint64_t n = varint();
        if (n > in_.remaining()) {
            fail("list longer than the message");
            return 0;
        }
        return static_cast<std::size_t>(n);
    }

    void get(bool& v) {
        const std::uint8_t b = u8();
        if (b > 1) {
            fail("bad boolean");
        }
        v = b == 1;
    }
    void get(std::uint8_t& v) { v = u8(); }
    void get(std::uint16_t& v) { v = narrow<std::uint16_t>(varint()); }
    void get(std::uint32_t& v) { v = narrow<std::uint32_t>(varint()); }
    void get(std::uint64_t& v) { v = varint(); }
    void get(std::int32_t& v) {
        const std::uint32_t u = narrow<std::uint32_t>(varint());
        v = static_cast<std::int32_t>((u >> 1) ^ (~(u & 1) + 1));
    }
    void get(float& v) {
        const auto got = in_.f32();
        if (!got) {
            fail("truncated");
            return;
        }
        v = *got;
        if (finite_ && !std::isfinite(v)) {
            fail("number is not finite");
        }
    }
    void get(double& v) {
        const auto got = in_.u64();
        if (!got) {
            fail("truncated");
            return;
        }
        std::memcpy(&v, &*got, 8);
        if (finite_ && !std::isfinite(v)) {
            fail("number is not finite");
        }
    }
    void get(std::string& s) {
        const std::size_t n = count();
        if (n > kMaxString) {
            fail("string too long");
            return;
        }
        const auto bytes = in_.bytes(n);
        if (!ok() || !bytes) {
            fail("truncated");
            return;
        }
        s.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }
    void get(sim::ObjectId& v) { get(v.value); }
    void get(sim::PlayerId& v) { get(v.value); }
    void get(sim::FireId& v) { get(v.value); }
    void get(Vec3& v) {
        get(v.x);
        get(v.y);
        get(v.z);
    }
    void get(Mat3& m) {
        for (auto& row : m.m) {
            for (float& v : row) {
                get(v);
            }
        }
    }
    template <class T> void get(std::vector<T>& v) {
        const std::size_t n = count();
        v.resize(n);
        for (std::size_t i = 0; i < n && ok(); ++i) {
            get(v[i]);
        }
    }
    template <class T, std::size_t N> void get(std::array<T, N>& v) {
        for (T& item : v) {
            get(item);
        }
    }
    template <class T> void get(std::optional<T>& v) {
        bool has = false;
        get(has);
        if (has) {
            get(v.emplace());
        } else {
            v.reset();
        }
    }
    template <class A, class B> void get(std::pair<A, B>& v) {
        get(v.first);
        get(v.second);
    }
    template <class E>
        requires std::is_enum_v<E>
    void get(E& v) {
        const std::uint8_t b = u8();
        if (b > static_cast<std::uint8_t>(enum_max(*this, E{}))) {
            fail("enum value out of range");
            return;
        }
        v = static_cast<E>(b);
    }
    template <class T>
        requires std::is_class_v<T>
    void get(T& v) {
        fields(*this, v);
    }

  private:
    template <class T> T narrow(std::uint64_t v) {
        if (v > static_cast<std::uint64_t>(static_cast<T>(~T{0}))) {
            fail("number out of range");
            return 0;
        }
        return static_cast<T>(v);
    }

    ByteReader& in_;
    bool finite_;
    const char* error_ = nullptr;
};

} // namespace oe::net::wire
