// Maps (.e4m) and floor textures (.eft). Layout: docs/formats/e4m.md.
//
// The .e4m layout is written once, as templates over an archive: `In` reads
// values into the model, `Out` writes them from it. Reader and writer therefore
// cannot disagree about the layout. Model fields are only assigned when reading
// (`if constexpr (IO::kReading)`), so the writer can work on a const map.

#include "oe/codec/legacy/e4m.hpp"
#include "liquid.hpp"

#include "oe/codec/native/baked.hpp"

#include "oe/core/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>
#include <type_traits>
#include <string>
#include <string_view>
#include <utility>

namespace oe::codec::legacy {
namespace {

using model::Map;
using model::MapEntity;
using model::MapEntityKind;
using model::MapObject;
using model::MapObjectKind;
using model::MapPolygon;
using model::PropertyNode;

// Heights: world z = (sample - kHeightZero) / kHeightScale (likely; see the doc).
constexpr double kHeightZero = 32512.0;
constexpr double kHeightScale = 16.0;
constexpr float kTerrainSpacing = 64.0f;
constexpr std::uint32_t kMaxTerrainSide = 4096;
constexpr std::size_t kCellGridSize = 256 * 256;
// Maps expanded by E4M+, twice as long on each side (docs/formats/e4m.md "E4M+ expanded maps"). The
// file has no mark for it besides these sizes.
constexpr std::uint32_t kExpandedTerrainSide = 1025;
constexpr std::size_t kExpandedCellGridSize = 512 * 512;
constexpr std::uint32_t kExpandedFloorSide = 32; // tiles, and chunks, along each side
constexpr std::size_t kEftTableSize = 256;       // in both sizes

constexpr std::uint32_t kEftTileSide = 512;
constexpr std::size_t kEftTileBytes = std::size_t{kEftTileSide / 4} * (kEftTileSide / 4) * 8;

std::string hex(std::size_t v) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    do {
        s.insert(s.begin(), kDigits[v & 15]);
        v >>= 4;
    } while (v != 0);
    return "0x" + s;
}

std::string to_hex(ByteView bytes) {
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    s.reserve(bytes.size() * 2);
    for (const std::uint8_t b : bytes) {
        s += kDigits[b >> 4];
        s += kDigits[b & 15];
    }
    return s;
}

std::optional<Bytes> from_hex(std::string_view s) {
    if (s.size() % 2 != 0) {
        return std::nullopt;
    }
    auto digit = [](char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    };
    Bytes out(s.size() / 2);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int hi = digit(s[2 * i]);
        const int lo = digit(s[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out[i] = static_cast<std::uint8_t>(hi * 16 + lo);
    }
    return out;
}

// --- Archives ------------------------------------------------------------------

class In {
public:
    static constexpr bool kReading = true;

    explicit In(ByteView data) : r_(data) {}

    bool ok() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }
    bool at_end() const noexcept { return r_.at_end(); }
    std::size_t remaining() const noexcept { return r_.remaining(); }
    void fail(const std::string& what) {
        if (ok()) {
            error_ = what + " at byte " + hex(r_.position());
        }
    }

    void u8(std::uint8_t& v) { take(r_.u8(), v); }
    void u16(std::uint16_t& v) { take(r_.u16(), v); }
    void u32(std::uint32_t& v) { take(r_.u32(), v); }
    void i32(std::int32_t& v) { take(r_.i32(), v); }
    void f32(float& v) { take(r_.f32(), v); }

    void bytes(Bytes& out, std::size_t n) {
        auto b = ok() ? r_.bytes(n) : std::nullopt;
        if (!b) {
            truncated();
            return;
        }
        out.assign(b->begin(), b->end());
    }

    // Single-byte string (Windows-1252), u32 length, NUL terminator.
    void lstr8(std::string& s) {
        std::uint32_t n = 0;
        u32(n);
        if (ok() && n >= r_.remaining()) {
            fail("string longer than the file");
        }
        Bytes raw;
        bytes(raw, n);
        std::uint8_t nul = 0;
        u8(nul);
        if (!ok()) {
            return;
        }
        if (nul != 0 || std::find(raw.begin(), raw.end(), std::uint8_t{0}) != raw.end()) {
            fail("malformed single-byte string");
            return;
        }
        s = text::windows1252_to_utf8(std::string_view(reinterpret_cast<const char*>(raw.data()), raw.size()));
    }

    // UTF-16LE string, u32 length in code units, NUL terminator.
    void lstr16(std::string& s) {
        std::uint32_t n = 0;
        u32(n);
        if (ok() && n >= r_.remaining() / 2) {
            fail("string longer than the file");
        }
        Bytes raw;
        bytes(raw, std::size_t{n} * 2);
        std::uint16_t nul = 0;
        u16(nul);
        if (!ok()) {
            return;
        }
        if (nul != 0) {
            fail("UTF-16 string without terminator");
            return;
        }
        s = text::utf16le_to_utf8(raw);
    }

    // Element count of a list whose elements take at least `min_size` bytes.
    void count(std::uint32_t& n, std::size_t min_size) {
        u32(n);
        if (ok() && min_size != 0 && n > r_.remaining() / min_size) {
            fail("count " + std::to_string(n) + " exceeds the file");
        }
    }

private:
    template <class T> void take(std::optional<T> got, T& v) {
        if (!ok()) {
            return;
        }
        if (!got) {
            truncated();
            return;
        }
        v = *got;
    }
    void truncated() { fail("unexpected end of file"); }

    ByteReader r_;
    std::string error_;
};

class Out {
public:
    static constexpr bool kReading = false;

    bool ok() const noexcept { return error_.empty(); }
    const std::string& error() const noexcept { return error_; }
    void fail(const std::string& what) {
        if (ok()) {
            error_ = what;
        }
    }
    Bytes take() { return std::move(out_); }

    void u8(const std::uint8_t& v) { out_.push_back(v); }
    void u16(const std::uint16_t& v) { put(v, 2); }
    void u32(const std::uint32_t& v) { put(v, 4); }
    void i32(const std::int32_t& v) { put(static_cast<std::uint32_t>(v), 4); }
    void f32(const float& v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        put(bits, 4);
    }

    void bytes(const Bytes& b, std::size_t n) {
        if (b.size() != n) {
            fail("byte block of " + std::to_string(b.size()) + " bytes where " + std::to_string(n) +
                 " are stored");
            return;
        }
        out_.insert(out_.end(), b.begin(), b.end());
    }

    void lstr8(const std::string& s) {
        auto raw = text::utf8_to_windows1252(s);
        if (!raw || raw->find('\0') != std::string::npos) {
            fail("'" + s + "' cannot be stored as a Windows-1252 string");
            return;
        }
        u32(static_cast<std::uint32_t>(raw->size()));
        out_.insert(out_.end(), raw->begin(), raw->end());
        u8(0);
    }

    void lstr16(const std::string& s) {
        const Bytes raw = text::utf8_to_utf16le(s);
        u32(static_cast<std::uint32_t>(raw.size() / 2));
        out_.insert(out_.end(), raw.begin(), raw.end());
        u16(0);
    }

    void count(const std::uint32_t& n, std::size_t) { u32(n); }

private:
    void put(std::uint32_t v, int n) {
        for (int i = 0; i < n; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }

    Bytes out_;
    std::string error_;
};

// --- Shared building blocks ----------------------------------------------------

template <class IO> void vec2(IO& io, Vec2& v) {
    io.f32(v.x);
    io.f32(v.y);
}

template <class IO> void vec3(IO& io, Vec3& v) {
    io.f32(v.x);
    io.f32(v.y);
    io.f32(v.z);
}

template <class IO> void aabb(IO& io, Aabb& b) {
    vec3(io, b.min);
    vec3(io, b.max);
}

template <class IO> void mat3(IO& io, Mat3& m) {
    for (auto& row : m.m) {
        for (float& v : row) {
            io.f32(v);
        }
    }
}

template <class IO> void optional_aabb(IO& io, std::optional<Aabb>& b) {
    if constexpr (IO::kReading) {
        Aabb a;
        aabb(io, a);
        b = a;
    } else {
        if (!b) {
            io.fail("missing bounds");
            return;
        }
        aabb(io, *b);
    }
}

// A u32 the format stores as a constant.
template <class IO> void expect_u32(IO& io, std::uint32_t value, const char* what) {
    std::uint32_t v = value;
    io.u32(v);
    if (io.ok() && v != value) {
        io.fail(std::string("unexpected ") + what + " " + hex(v));
    }
}

// A list: u32 count, then the elements.
template <class IO, class T, class F> void list(IO& io, std::vector<T>& v, std::size_t min_size, F&& each) {
    auto n = static_cast<std::uint32_t>(v.size());
    io.count(n, min_size);
    if (!io.ok()) {
        return;
    }
    if constexpr (IO::kReading) {
        v.resize(n);
    }
    for (auto& e : v) {
        each(e);
        if (!io.ok()) {
            return;
        }
    }
}

// Values kept in an `extra` node. Each returns the value, read or written.

template <class IO> const model::Property* extra_for_write(IO& io, const PropertyNode& n, const char* key) {
    const model::Property* p = n.find(key);
    if (p == nullptr) {
        io.fail(std::string("missing extra value '") + key + "'");
    }
    return p;
}

template <class IO, class T, class Field>
T extra_int(IO& io, PropertyNode& n, const char* key, Field field) {
    T v{};
    if constexpr (!IO::kReading) {
        if (extra_for_write(io, n, key) == nullptr) {
            return v;
        }
        const auto got = n.get_int(key);
        if (!got) {
            io.fail(std::string("extra value '") + key + "' is not an integer");
            return v;
        }
        v = static_cast<T>(*got);
    }
    field(v);
    if constexpr (IO::kReading) {
        n.properties.push_back({key, static_cast<std::int32_t>(v)});
    }
    return v;
}

template <class IO> std::uint32_t x_u32(IO& io, PropertyNode& n, const char* key) {
    return extra_int<IO, std::uint32_t>(io, n, key, [&](std::uint32_t& v) { io.u32(v); });
}

template <class IO> std::int32_t x_i32(IO& io, PropertyNode& n, const char* key) {
    return extra_int<IO, std::int32_t>(io, n, key, [&](std::int32_t& v) { io.i32(v); });
}

template <class IO> std::uint8_t x_u8(IO& io, PropertyNode& n, const char* key) {
    return extra_int<IO, std::uint8_t>(io, n, key, [&](std::uint8_t& v) { io.u8(v); });
}

template <class IO> void x_f32(IO& io, PropertyNode& n, const char* key) {
    float v = 0;
    if constexpr (!IO::kReading) {
        if (extra_for_write(io, n, key) == nullptr) {
            return;
        }
        const auto got = n.get_float(key);
        if (!got) {
            io.fail(std::string("extra value '") + key + "' is not a number");
            return;
        }
        v = *got;
    }
    io.f32(v);
    if constexpr (IO::kReading) {
        n.properties.push_back({key, v});
    }
}

template <class IO, class F> void extra_string(IO& io, PropertyNode& n, const char* key, F field) {
    std::string s;
    if constexpr (!IO::kReading) {
        if (extra_for_write(io, n, key) == nullptr) {
            return;
        }
        s = n.get_string(key).value_or("");
    }
    field(s);
    if constexpr (IO::kReading) {
        n.properties.push_back({key, std::move(s)});
    }
}

template <class IO> void x_lstr8(IO& io, PropertyNode& n, const char* key) {
    extra_string(io, n, key, [&](std::string& s) { io.lstr8(s); });
}

template <class IO> void x_lstr16(IO& io, PropertyNode& n, const char* key) {
    extra_string(io, n, key, [&](std::string& s) { io.lstr16(s); });
}

template <class IO> Bytes extra_bytes_for_write(IO& io, const PropertyNode& n, const char* key) {
    if (extra_for_write(io, n, key) == nullptr) {
        return {};
    }
    auto b = from_hex(n.get_string(key).value_or(""));
    if (!b) {
        io.fail(std::string("extra value '") + key + "' is not hex bytes");
        return {};
    }
    return std::move(*b);
}

// A block of `size` bytes whose meaning is unknown, kept as hex.
template <class IO> void x_bytes(IO& io, PropertyNode& n, const char* key, std::size_t size) {
    Bytes b;
    if constexpr (!IO::kReading) {
        b = extra_bytes_for_write(io, n, key);
        if (!io.ok()) {
            return;
        }
    }
    io.bytes(b, size);
    if constexpr (IO::kReading) {
        n.properties.push_back({key, to_hex(b)});
    }
}

// u32 count followed by count items of `item_size` bytes, kept as hex.
template <class IO> void x_blob(IO& io, PropertyNode& n, const char* key, std::size_t item_size) {
    Bytes b;
    std::uint32_t count = 0;
    if constexpr (!IO::kReading) {
        b = extra_bytes_for_write(io, n, key);
        if (b.size() % item_size != 0) {
            io.fail(std::string("extra value '") + key + "' is not a whole number of items");
        }
        if (!io.ok()) {
            return;
        }
        count = static_cast<std::uint32_t>(b.size() / item_size);
    }
    io.count(count, item_size);
    io.bytes(b, std::size_t{count} * item_size);
    if constexpr (IO::kReading) {
        n.properties.push_back({key, to_hex(b)});
    }
}

// A list of records kept as children named `name` of an extra node.
template <class IO, class F>
void x_nodes(IO& io, PropertyNode& parent, const char* name, std::size_t min_size, F&& each) {
    if constexpr (IO::kReading) {
        std::uint32_t n = 0;
        io.count(n, min_size);
        for (std::uint32_t i = 0; i < n && io.ok(); ++i) {
            PropertyNode child;
            child.name = name;
            each(child);
            parent.children.push_back(std::move(child));
        }
    } else {
        std::vector<PropertyNode*> picked;
        for (auto& c : parent.children) {
            if (c.name == name) {
                picked.push_back(&c);
            }
        }
        io.count(static_cast<std::uint32_t>(picked.size()), min_size);
        for (PropertyNode* c : picked) {
            each(*c);
        }
    }
}

template <class IO> void polygon(IO& io, MapPolygon& p, bool always_bounds) {
    const std::uint32_t version = x_u32(io, p.extra, "version");
    if (io.ok() && version != 0x101 && version != 0x102) {
        io.fail("unknown polygon version " + hex(version));
        return;
    }
    list(io, p.points, 12, [&](Vec3& v) { vec3(io, v); });
    const std::uint8_t flag = x_u8(io, p.extra, "flag");
    if (flag != 0 || always_bounds) {
        x_bytes(io, p.extra, "tint", 3);
        optional_aabb(io, p.bounds);
    }
}

template <class IO> void optional_polygon(IO& io, std::optional<MapPolygon>& p, bool always_bounds = false) {
    if constexpr (IO::kReading) {
        p.emplace();
    } else if (!p) {
        io.fail("missing polygon");
        return;
    }
    polygon(io, *p, always_bounds);
}

// --- Terrain ---------------------------------------------------------------------

template <class IO> void terrain(IO& io, model::Heightfield& t) {
    io.u32(t.width);
    io.u32(t.height);
    if (!io.ok()) {
        return;
    }
    if (t.width == 0 || t.height == 0 || t.width > kMaxTerrainSide || t.height > kMaxTerrainSide) {
        io.fail("implausible terrain size " + std::to_string(t.width) + " x " + std::to_string(t.height));
        return;
    }
    const std::size_t samples = std::size_t{t.width} * t.height;
    if constexpr (IO::kReading) {
        if (io.remaining() < samples * 2) {
            io.fail("terrain heights past the end of the file");
            return;
        }
        t.spacing = kTerrainSpacing;
        t.origin = {-kTerrainSpacing * static_cast<float>(t.width - 1) / 2,
                    -kTerrainSpacing * static_cast<float>(t.height - 1) / 2};
        t.heights.resize(samples);
    } else if (t.heights.size() != samples) {
        io.fail("terrain has " + std::to_string(t.heights.size()) + " heights for " +
                std::to_string(samples) + " samples");
        return;
    }
    // The file stores rows from +Y to -Y; the model from -Y to +Y.
    for (std::uint32_t file_row = 0; file_row < t.height; ++file_row) {
        const std::size_t base = std::size_t{t.height - 1 - file_row} * t.width;
        for (std::uint32_t col = 0; col < t.width; ++col) {
            float& z = t.heights[base + col];
            std::uint16_t sample = 0;
            if constexpr (!IO::kReading) {
                const double s = static_cast<double>(z) * kHeightScale + kHeightZero;
                if (!(s >= 0 && s <= 65535 && s == std::floor(s))) {
                    io.fail("terrain height " + std::to_string(z) + " cannot be stored");
                    return;
                }
                sample = static_cast<std::uint16_t>(s);
            }
            io.u16(sample);
            if constexpr (IO::kReading) {
                z = static_cast<float>((sample - kHeightZero) / kHeightScale);
            }
        }
    }
}

// --- Placed objects ----------------------------------------------------------------

constexpr std::pair<MapObjectKind, std::uint32_t> kObjectTypes[] = {
    {MapObjectKind::Object, 0x2},  {MapObjectKind::House, 0x4},        {MapObjectKind::Vehicle, 0x8},
    {MapObjectKind::Person, 0x10}, {MapObjectKind::OpenHouse, 0x2000},
};

std::uint32_t object_type(MapObjectKind kind) {
    for (const auto& [k, code] : kObjectTypes) {
        if (k == kind) {
            return code;
        }
    }
    return 0;
}

template <class IO> void object(IO& io, MapObject& o) {
    std::uint32_t type = object_type(o.kind);
    io.u32(type);
    if constexpr (IO::kReading) {
        const auto* it = std::find_if(std::begin(kObjectTypes), std::end(kObjectTypes),
                                      [&](const auto& e) { return e.second == type; });
        if (io.ok() && it == std::end(kObjectTypes)) {
            io.fail("unknown placed object type " + hex(type));
            return;
        }
        if (io.ok()) {
            o.kind = it->first;
        }
    }
    const std::uint32_t version = x_u32(io, o.extra, "aver");
    if (io.ok() && version != 0x102 && version != 0x103) {
        io.fail("unknown object version " + hex(version));
        return;
    }
    expect_u32(io, type, "repeated object type");
    io.u32(o.id);
    io.lstr16(o.name);
    aabb(io, o.bounds);
    x_u32(io, o.extra, "gover");
    x_u32(io, o.extra, "gflag");
    io.lstr16(o.category);
    io.lstr16(o.prototype);
    x_u32(io, o.extra, "u_placed");
    vec3(io, o.position);
    mat3(io, o.rotation);
    x_u32(io, o.extra, "ua");
    x_u32(io, o.extra, "ub");
    list(io, o.children, 4, [&](std::uint32_t& id) { io.u32(id); });
    x_u32(io, o.extra, "uc");
    io.lstr8(o.animation);
    list(io, o.commands, 5, [&](std::string& s) { io.lstr8(s); });
    x_i32(io, o.extra, "m1");
    x_blob(io, o.extra, "l1", 4);
    x_u32(io, o.extra, "u1");
    x_blob(io, o.extra, "l2", 4);
    x_u8(io, o.extra, "b0");
    io.u32(o.object_flags);
    x_i32(io, o.extra, "m2");
    x_u8(io, o.extra, "b_has_lights");
    x_blob(io, o.extra, "lights", 6);
    x_u8(io, o.extra, "b1");
    x_u8(io, o.extra, "b2");
    x_lstr16(io, o.extra, "tname");
    const std::uint32_t sub_version = x_u32(io, o.extra, "sub_ver");
    if (!io.ok()) {
        return;
    }
    switch (o.kind) {
    case MapObjectKind::Object:
    case MapObjectKind::House:
    case MapObjectKind::OpenHouse:
        if (sub_version != 0x101) {
            io.fail("unknown object sub-version " + hex(sub_version));
        }
        return;
    case MapObjectKind::Vehicle:
        if (sub_version != 0x108) {
            io.fail("unknown vehicle sub-version " + hex(sub_version));
            return;
        }
        x_bytes(io, o.extra, "vehicle_a", 9);
        {
            std::uint8_t parked = o.parked ? 1 : 0;
            io.u8(parked);
            if constexpr (IO::kReading) o.parked = parked != 0;
        }
        io.lstr16(o.path);
        // Older native imports stored the empty middle string as six opaque bytes.
        if constexpr (!IO::kReading) {
            if (o.extra.find("vehicle_str2") == nullptr) {
                x_bytes(io, o.extra, "vehicle_b", 6);
            } else {
                x_lstr16(io, o.extra, "vehicle_str2");
            }
        } else {
            x_lstr16(io, o.extra, "vehicle_str2");
        }
        io.lstr16(o.linked_object);
        x_bytes(io, o.extra, "vehicle_c", 8);
        return;
    case MapObjectKind::Person: {
        if (sub_version != 0x10C) {
            io.fail("unknown person sub-version " + hex(sub_version));
            return;
        }
        x_bytes(io, o.extra, "person_a", 120);
        io.lstr16(o.path);
        x_lstr16(io, o.extra, "person_str2");
        const std::uint32_t person_version = x_u32(io, o.extra, "pver");
        if (io.ok() && person_version != 0x101) {
            io.fail("unknown person block version " + hex(person_version));
            return;
        }
        const std::uint32_t mode = x_u32(io, o.extra, "pmode");
        if (!io.ok()) {
            return;
        }
        if (mode == 1 || mode == 2 || mode == 5) {
            x_bytes(io, o.extra, "person_b", 5);
            if (x_u8(io, o.extra, "b_no_hall") == 0) {
                x_lstr8(io, o.extra, "waiting_point");
                x_bytes(io, o.extra, "person_c", 9);
            } else {
                x_bytes(io, o.extra, "person_c", 14);
            }
        } else if (mode == 3) {
            x_bytes(io, o.extra, "person_b", 48);
        } else if (mode == 4) {
            x_bytes(io, o.extra, "person_b", 16);
        } else {
            io.fail("unknown person mode " + std::to_string(mode));
        }
        return;
    }
    }
}

// --- Entity sections ---------------------------------------------------------------

std::uint32_t entity_type(MapEntityKind kind) {
    switch (kind) {
    case MapEntityKind::Liquid: return 0x20;
    case MapEntityKind::VirtualObject: return 0x40;
    case MapEntityKind::Path: return 0x100;
    case MapEntityKind::FireObject: return 0x80;
    case MapEntityKind::Trigger: return 0x800;
    case MapEntityKind::Street: return 0x1000;
    case MapEntityKind::SpawnPoint: return 0x4000;
    case MapEntityKind::DetailPolygon: return 0x8000;
    case MapEntityKind::WaitingPoint: return 0x10000;
    case MapEntityKind::Sound: return 0x20000;
    case MapEntityKind::Volume: return 0x40000;
    case MapEntityKind::StoppingPoint: return 0x80000;
    case MapEntityKind::Decal: return 0x100000;
    }
    return 0;
}

// The typed view of a waiting point's 77 bytes: bbox (24), version u32, direction (12),
// centre (12), radius f32, a byte, the type byte, ... (docs/formats/e4m.md).
std::optional<model::MapWaitingPoint> waiting_point_view(const PropertyNode& extra) {
    const auto b = from_hex(extra.get_string("data").value_or(""));
    if (!b || b->size() < 58) {
        return std::nullopt;
    }
    auto f32 = [&](std::size_t at) {
        const std::uint32_t u = static_cast<std::uint32_t>((*b)[at]) | static_cast<std::uint32_t>((*b)[at + 1]) << 8 |
                                static_cast<std::uint32_t>((*b)[at + 2]) << 16 |
                                static_cast<std::uint32_t>((*b)[at + 3]) << 24;
        float v;
        std::memcpy(&v, &u, 4);
        return std::isfinite(v) ? v : 0.0f;
    };
    model::MapWaitingPoint w;
    w.direction = {f32(28), f32(32), f32(36)};
    w.centre = {f32(40), f32(44), f32(48)};
    w.radius = f32(52);
    w.type = (*b)[57];
    if (w.type == 6 || w.type == 7) {
        w.active = (*b)[56] != 0;
        if (b->size() >= 77) w.click_radius = f32(73);
    }
    return w;
}

// Where some entities are, read from the bytes their records keep: a decal's placement, a fire
// object's position and box, a volume's box. Nothing of this is written back from these fields.
void place_entities(model::Map& map) {
    const auto floats = [](const PropertyNode& extra, const char* key, std::size_t at,
                           std::span<float> out) {
        const auto b = from_hex(extra.get_string(key).value_or(""));
        if (!b || b->size() < at + out.size() * 4) {
            return false;
        }
        for (std::size_t i = 0; i < out.size(); ++i) {
            std::uint32_t u = 0;
            for (std::size_t k = 0; k < 4; ++k) {
                u |= static_cast<std::uint32_t>((*b)[at + i * 4 + k]) << (8 * k);
            }
            std::memcpy(&out[i], &u, 4);
            if (!std::isfinite(out[i])) {
                return false;
            }
        }
        return true;
    };
    for (model::MapEntity& e : map.entities) {
        float v[6];
        if (e.kind == model::MapEntityKind::Decal) {
            // 24 bytes: an angle, 64, 256, then the position (docs/formats/e4m.md, "Decals").
            if (floats(e.extra, "placement", 12, std::span(v, 3))) {
                e.points = {{v[0], v[1], v[2]}};
            }
        } else if (e.kind == model::MapEntityKind::FireObject) {
            if (floats(e.extra, "b48", 28, std::span(v, 3))) {
                e.points = {{v[0], v[1], v[2]}};
            }
            if (floats(e.extra, "b48", 0, v)) {
                e.bounds = Aabb{{v[0], v[1], v[2]}, {v[3], v[4], v[5]}};
            }
        } else if (e.kind == model::MapEntityKind::Volume) {
            // Bridge installation volume: oriented half extents, centre,
            // rotation matrix, then the world-space box. The first box in
            // this record is zero in all three campaign placements; editor
            // builds that knew only the first one wrote their box there.
            const auto box = [&](std::size_t at) {
                if (!floats(e.extra, "data", at, v) ||
                    std::all_of(v, v + 6, [](float f) { return f == 0; })) {
                    return false;
                }
                e.bounds = Aabb{{v[0], v[1], v[2]}, {v[3], v[4], v[5]}};
                return true;
            };
            if (!box(84)) {
                box(0);
            }
            float span[15];
            if (floats(e.extra, "data", 24, span) && span[0] > 0 && span[0] <= 100000 &&
                std::abs(span[3]) <= 1e6f && std::abs(span[4]) <= 1e6f && std::abs(span[5]) <= 1e6f &&
                std::abs(std::hypot(span[6], span[9]) - 1) < 0.01f) {
                const float dx = span[0] * span[6], dy = span[0] * span[9];
                e.points = {{span[3] - dx, span[4] - dy, span[5]}, {span[3] + dx, span[4] + dy, span[5]}};
                // The half extent across the span: half the width of the deck.
                if (span[1] > 0 && span[1] <= 100000) {
                    e.widths = {span[1]};
                }
            }
        }
    }
    if (const auto env = from_hex(map.extra.get_string("environment").value_or(""));
        env && env->size() >= 23 * 4) {
        const auto i32 = [&](std::size_t index) {
            std::uint32_t u = 0;
            for (std::size_t k = 0; k < 4; ++k) {
                u |= static_cast<std::uint32_t>((*env)[index * 4 + k]) << (8 * k);
            }
            return static_cast<std::int32_t>(u);
        };
        auto& sc = map.legacy_scoring;
        std::size_t idx = 0;
        for (model::LegacyScoreRow* row :
             {&sc.injuries, &sc.deaths, &sc.burnt_houses, &sc.burnt_vehicles,
              &sc.burnt_objects, &sc.minutes, &sc.budget}) {
            row->min = i32(idx++);
            row->max = i32(idx++);
            row->factor = i32(idx++);
        }
        sc.medal = i32(idx++);
        sc.medal_score = i32(idx++);
        sc.valid = true;
    }
}

// The common start of an entity record: version, type, id, name.
template <class IO> void actor_header(IO& io, MapEntity& e) {
    const std::uint32_t version = x_u32(io, e.extra, "aver");
    if (io.ok() && version != 0x102 && version != 0x103) {
        io.fail("unknown entity version " + hex(version));
        return;
    }
    expect_u32(io, entity_type(e.kind), "entity type");
    io.u32(e.id);
    io.lstr16(e.name);
}

// A section: u32 count, then the entities of one kind, in model order.
template <class IO, class F> void section(IO& io, Map& m, MapEntityKind kind, F&& body) {
    constexpr std::size_t kMinEntity = 18; // version, type, id, empty name
    if constexpr (IO::kReading) {
        std::uint32_t n = 0;
        io.count(n, kMinEntity);
        for (std::uint32_t i = 0; i < n && io.ok(); ++i) {
            MapEntity e;
            e.kind = kind;
            body(e);
            m.entities.push_back(std::move(e));
        }
    } else {
        const auto n = static_cast<std::uint32_t>(
            std::count_if(m.entities.begin(), m.entities.end(), [&](const MapEntity& e) { return e.kind == kind; }));
        io.count(n, kMinEntity);
        for (auto& e : m.entities) {
            if (e.kind == kind && io.ok()) {
                body(e);
            }
        }
    }
}

// The entity's mesh with one material; nullptr (and a failure) when writing an
// entity that has none.
template <class IO> model::Mesh* entity_mesh(IO& io, MapEntity& e) {
    if constexpr (IO::kReading) {
        e.mesh.emplace();
        e.mesh->materials.emplace_back();
    } else if (!e.mesh || e.mesh->materials.size() != 1) {
        io.fail("entity '" + e.name + "' needs a mesh with one material");
        return nullptr;
    }
    return &*e.mesh;
}

template <class IO> void decal(IO& io, MapEntity& e) {
    actor_header(io, e);
    optional_aabb(io, e.bounds);
    const std::uint32_t version = x_u32(io, e.extra, "dver");
    if (io.ok() && version != 0x102) {
        io.fail("unknown decal version " + hex(version));
        return;
    }
    model::Mesh* mesh_ptr = entity_mesh(io, e);
    if (mesh_ptr == nullptr || !io.ok()) {
        return;
    }
    model::Mesh& mesh = *mesh_ptr;
    io.lstr16(mesh.materials[0].texture);
    x_bytes(io, e.extra, "placement", 24);
    auto n_vertices = static_cast<std::uint32_t>(mesh.vertices.size());
    auto n_indices = static_cast<std::uint32_t>(mesh.triangles.size() * 3);
    auto n_triangles = static_cast<std::uint32_t>(mesh.triangles.size());
    io.count(n_vertices, 32);
    io.count(n_indices, 2);
    io.u32(n_triangles);
    if (!io.ok()) {
        return;
    }
    if (static_cast<std::uint64_t>(n_indices) != static_cast<std::uint64_t>(n_triangles) * 3) {
        io.fail("decal has " + std::to_string(n_indices) + " indices for " + std::to_string(n_triangles) +
                " triangles");
        return;
    }
    if (n_vertices > 0x10000) {
        io.fail("decal has more vertices than 16-bit indices can address");
        return;
    }
    if constexpr (IO::kReading) {
        mesh.vertices.resize(n_vertices);
        mesh.triangles.resize(n_triangles);
    }
    for (auto& v : mesh.vertices) {
        vec3(io, v.position);
        vec2(io, v.uv);
        vec3(io, v.normal);
    }
    for (auto& t : mesh.triangles) {
        for (std::uint32_t& index : t.vertices) {
            auto i16 = static_cast<std::uint16_t>(index);
            if constexpr (!IO::kReading) {
                if (index >= n_vertices) {
                    io.fail("decal triangle index out of range");
                    return;
                }
            }
            io.u16(i16);
            if constexpr (IO::kReading) {
                if (io.ok() && i16 >= n_vertices) {
                    io.fail("decal triangle index out of range");
                    return;
                }
                index = i16;
            }
        }
    }
    aabb(io, mesh.bounds);
}

// Detail polygons store unindexed triangles: three vertices each.
template <class IO> void detail_polygon(IO& io, MapEntity& e) {
    actor_header(io, e);
    x_bytes(io, e.extra, "b28", 28);
    optional_polygon(io, e.area);
    x_bytes(io, e.extra, "b20", 20);
    model::Mesh* mesh_ptr = entity_mesh(io, e);
    if (mesh_ptr == nullptr || !io.ok()) {
        return;
    }
    model::Mesh& mesh = *mesh_ptr;
    io.lstr8(mesh.materials[0].texture);
    x_bytes(io, e.extra, "b5", 5);
    auto n_triangles = static_cast<std::uint32_t>(mesh.triangles.size());
    io.count(n_triangles, 108);
    if (!io.ok()) {
        return;
    }
    if constexpr (IO::kReading) {
        mesh.vertices.resize(std::size_t{n_triangles} * 3);
        mesh.vertex_colors.resize(mesh.vertices.size());
        mesh.triangles.resize(n_triangles);
        for (std::uint32_t t = 0; t < n_triangles; ++t) {
            mesh.triangles[t].vertices = {3 * t, 3 * t + 1, 3 * t + 2};
        }
    } else if (mesh.vertex_colors.size() != mesh.vertices.size()) {
        io.fail("detail polygon '" + e.name + "' needs a color per vertex");
        return;
    }
    for (auto& t : mesh.triangles) {
        for (const std::uint32_t index : t.vertices) {
            if (index >= mesh.vertices.size()) {
                io.fail("detail polygon triangle index out of range");
                return;
            }
            auto& v = mesh.vertices[index];
            vec3(io, v.position);
            io.u32(mesh.vertex_colors[index]);
            vec2(io, v.uv);
            vec3(io, v.normal);
        }
    }
}

// --- The whole map -------------------------------------------------------------------

template <class IO> void map_layout(IO& io, Map& m) {
    std::uint32_t magic = 0x4D334D45; // "EM3M"
    io.u32(magic);
    if (io.ok() && magic != 0x4D334D45) {
        io.fail("not a map (no EM3M magic)");
        return;
    }
    x_u32(io, m.extra, "v1");
    const std::uint32_t version = x_u32(io, m.extra, "v2");
    if (!io.ok()) {
        return;
    }
    if (version != 0x105 && (version < 0x122 || version > 0x124)) {
        io.fail("unsupported map version " + hex(version));
        return;
    }
    if (version >= 0x124) {
        x_u8(io, m.extra, "hdr_byte");
    }
    x_u32(io, m.extra, "v3");
    terrain(io, m.terrain);
    io.lstr8(m.floor_texture);
    if (version == 0x105) {
        x_bytes(io, m.extra, "legacy_tail", 52);
        return;
    }

    if constexpr (IO::kReading) {
        m.boundaries.resize(2);
    } else if (m.boundaries.size() != 2) {
        io.fail("a map has exactly two boundary polygons");
        return;
    }
    for (auto& p : m.boundaries) {
        polygon(io, p, false);
    }

    // Object and precache counts come first, then the precache list, then the objects.
    auto n_objects = static_cast<std::uint32_t>(m.objects.size());
    io.count(n_objects, 100);
    list(io, m.precache, 6, [&](std::string& s) { io.lstr16(s); });
    if (!io.ok()) {
        return;
    }
    if constexpr (IO::kReading) {
        m.objects.resize(n_objects);
    }
    for (auto& o : m.objects) {
        object(io, o);
        if (!io.ok()) {
            return;
        }
    }

    section(io, m, MapEntityKind::Liquid, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        x_u32(io, e.extra, "u0");
        optional_polygon(io, e.area, true);
        // An open liquid stores two transverse widths and a centreline flag.
        // Closed polygons keep the same record but use their outline directly.
        if constexpr (IO::kReading) {
            x_bytes(io, e.extra, "b12", 12);
            promote_liquid_widths(e);
        } else if (e.widths.size() == 2) {
            io.f32(e.widths[0]);
            io.f32(e.widths[1]);
            std::uint32_t river = 1;
            io.u32(river);
        } else {
            x_bytes(io, e.extra, "b12", 12);
        }
        io.lstr8(e.reference);
        x_bytes(io, e.extra, "b6", 6);
    });
    section(io, m, MapEntityKind::VirtualObject, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        const std::uint32_t vover = x_u32(io, e.extra, "vover");
        x_f32(io, e.extra, "height");
        io.lstr8(e.reference);
        optional_polygon(io, e.area);
        if (vover < 0x104) {
            x_bytes(io, e.extra, "tail", 2);
        } else if constexpr (!IO::kReading) {
            if (e.extra.find("tail")) {
                // Older native imports kept the prefix and empty string together.
                x_bytes(io, e.extra, "tail", 8);
            } else {
                x_bytes(io, e.extra, "tail_prefix", 3);
                x_lstr8(io, e.extra, "tail_name");
            }
        } else {
            x_bytes(io, e.extra, "tail_prefix", 3);
            x_lstr8(io, e.extra, "tail_name");
        }
    });
    section(io, m, MapEntityKind::Path, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        x_bytes(io, e.extra, "b8", 8);
        list(io, e.points, 12, [&](Vec3& v) { vec3(io, v); });
        x_bytes(io, e.extra, "b28", 28);
        io.u32(e.path_mode);
        const std::size_t open = e.points.empty() ? 0 : e.points.size() - 1;
        const bool closed = e.path_mode == 2 && !e.points.empty();
        const std::size_t segments = open + (closed ? 1 : 0);
        if constexpr (IO::kReading) {
            e.widths.resize(segments);
        } else if (e.widths.empty() && e.extra.find("tail")) {
            // Native documents imported before path offsets were decoded.
            x_bytes(io, e.extra, "tail", 4 * (segments + 1) + 1);
            return;
        } else if (e.widths.size() != segments) {
            io.fail("a path needs one lane offset per segment");
            return;
        }
        for (std::size_t i = 0; i < open; ++i) {
            io.f32(e.widths[i]);
        }
        // On loops the closing offset follows the speed.
        x_f32(io, e.extra, "speed");
        if (closed) io.f32(e.widths.back());
        x_u8(io, e.extra, "flag");
    });
    section(io, m, MapEntityKind::FireObject, [&](MapEntity& e) {
        actor_header(io, e);
        x_bytes(io, e.extra, "b48", 48);
        io.lstr8(e.reference);
        x_bytes(io, e.extra, "b4", 4);
        for (const char* group : {"particles_a", "particles_b"}) {
            x_nodes(io, e.extra, group, 29, [&](PropertyNode& p) {
                x_lstr8(io, p, "name");
                x_bytes(io, p, "data", 24);
            });
        }
    });
    // Two sections no known map uses; their records are unknown.
    expect_u32(io, 0, "count of 0x200 records");
    expect_u32(io, 0, "count of 0x400 records");
    section(io, m, MapEntityKind::Trigger, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        x_u32(io, e.extra, "ver");
        x_f32(io, e.extra, "height");
        x_u32(io, e.extra, "flags");
        io.lstr16(e.reference);
        optional_polygon(io, e.area);
    });
    section(io, m, MapEntityKind::Street, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        x_bytes(io, e.extra, "b8", 8);
        list(io, e.points, 12, [&](Vec3& v) { vec3(io, v); });
        x_bytes(io, e.extra, "b28", 28);
        // One width per point (one value if there are none).
        if constexpr (IO::kReading) {
            e.widths.resize(std::max<std::size_t>(1, e.points.size()));
        } else if (e.widths.size() != std::max<std::size_t>(1, e.points.size())) {
            io.fail("a street has one width per point (one if it has no points)");
            return;
        }
        for (float& w : e.widths) {
            io.f32(w);
        }
    });
    section(io, m, MapEntityKind::SpawnPoint, [&](MapEntity& e) {
        actor_header(io, e);
        x_bytes(io, e.extra, "b24", 24); // zeros in every file (an empty bbox, likely)
        x_u32(io, e.extra, "sver");      // 0x103
        io.u32(e.spawn.kind);
        io.f32(e.spawn.interval);
        io.f32(e.spawn.limit);
        x_u8(io, e.extra, "flag_a"); // 1 in every file
        io.u8(e.spawn.active);
        io.lstr16(e.reference); // the path
        x_lstr16(io, e.extra, "str2");
        if constexpr (IO::kReading) {
            e.points.resize(1);
        } else if (e.points.size() != 1) {
            io.fail("a spawn point has one position");
            return;
        }
        vec3(io, e.points[0]);
        x_f32(io, e.extra, "radius"); // 100 in every file
        list(io, e.spawns, 10, [&](model::MapSpawnChoice& c) {
            io.lstr16(c.prototype);
            io.f32(c.weight);
        });
        io.f32(e.spawn.speed);
        x_u32(io, e.extra, "tail_u32");
    });

    // The clock the map starts at: u32 hours, minutes, seconds.
    if constexpr (IO::kReading) {
        x_bytes(io, m.extra, "time", 12);
        if (const auto t = from_hex(m.extra.get_string("time").value_or("")); t && t->size() == 12) {
            const auto u32 = [&](std::size_t at) {
                return static_cast<std::uint32_t>((*t)[at]) | static_cast<std::uint32_t>((*t)[at + 1]) << 8 |
                       static_cast<std::uint32_t>((*t)[at + 2]) << 16 |
                       static_cast<std::uint32_t>((*t)[at + 3]) << 24;
            };
            if (u32(0) < 24 && u32(4) < 60 && u32(8) < 60) {
                m.start_time = u32(0) * 3600.0 + u32(4) * 60.0 + u32(8);
            }
        }
    } else if (m.start_time) {
        const auto seconds = static_cast<std::uint32_t>(*m.start_time) % 86400u;
        Bytes t;
        for (const std::uint32_t v : {seconds / 3600, seconds / 60 % 60, seconds % 60}) {
            for (int shift = 0; shift < 32; shift += 8) {
                t.push_back(static_cast<Bytes::value_type>(v >> shift & 0xff));
            }
        }
        io.bytes(t, 12);
    } else {
        x_bytes(io, m.extra, "time", 12);
    }
    x_blob(io, m.extra, "entry_points", 44);
    x_bytes(io, m.extra, "env_a", 23);
    io.lstr8(m.time_gradient);

    section(io, m, MapEntityKind::DetailPolygon, [&](MapEntity& e) { detail_polygon(io, e); });
    section(io, m, MapEntityKind::WaitingPoint, [&](MapEntity& e) {
        actor_header(io, e);
        x_bytes(io, e.extra, "data", 77);
        if constexpr (std::decay_t<decltype(io)>::kReading) {
            e.waiting = waiting_point_view(e.extra);
        }
    });
    section(io, m, MapEntityKind::Sound, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        x_u32(io, e.extra, "u0");
        optional_polygon(io, e.area);
        io.lstr16(e.reference);
    });

    x_bytes(io, m.extra, "start_camera", 24);
    x_nodes(io, m.extra, "camera", 29, [&](PropertyNode& c) {
        x_lstr8(io, c, "name");
        x_bytes(io, c, "data", 24);
    });
    list(io, m.groups, 9, [&](model::MapGroup& g) {
        io.lstr8(g.name);
        list(io, g.members, 6, [&](std::string& s) { io.lstr16(s); });
    });
    io.lstr8(m.preset);

    section(io, m, MapEntityKind::Volume, [&](MapEntity& e) {
        const std::uint32_t sub = x_u32(io, e.extra, "sub_ver");
        if (io.ok() && sub != 0x102) {
            io.fail("unknown volume version " + hex(sub));
            return;
        }
        actor_header(io, e);
        x_bytes(io, e.extra, "data", 118);
    });
    section(io, m, MapEntityKind::StoppingPoint, [&](MapEntity& e) {
        actor_header(io, e);
        optional_aabb(io, e.bounds);
        const std::uint32_t sub = x_u32(io, e.extra, "sub_ver");
        if (io.ok() && sub != 0x102) {
            io.fail("unknown stopping point version " + hex(sub));
            return;
        }
        x_bytes(io, e.extra, "b60", 60);
        optional_polygon(io, e.area);
        io.lstr16(e.reference);
        x_bytes(io, e.extra, "tail", 5);
    });

    x_bytes(io, m.extra, "minimap", 16);
    expect_u32(io, 3, "pair list mode");
    for (const char* key : {"pairs_0", "pairs_1", "pairs_2"}) {
        x_blob(io, m.extra, key, 8);
    }
    // Older imports stored the empty length and terminator as pairs_3 and pairs_flag.
    if constexpr (IO::kReading) {
        std::string label;
        io.lstr8(label);
        if (label.empty()) {
            m.extra.set("pairs_3", std::string{});
            m.extra.set("pairs_flag", 0);
        } else {
            m.extra.set("minimap_label", std::move(label));
        }
    } else if (m.extra.get_string("minimap_label")) {
        x_lstr8(io, m.extra, "minimap_label");
    } else {
        x_blob(io, m.extra, "pairs_3", 8);
        x_u8(io, m.extra, "pairs_flag");
    }

    section(io, m, MapEntityKind::Decal, [&](MapEntity& e) { decal(io, e); });

    x_bytes(io, m.extra, "environment", 125);
    const bool expanded =
        m.terrain.width == kExpandedTerrainSide && m.terrain.height == kExpandedTerrainSide;
    io.bytes(m.cell_grid, expanded ? kExpandedCellGridSize : kCellGridSize);
    x_nodes(io, m.extra, "post_grid", 6, [&](PropertyNode& p) {
        x_lstr8(io, p, "name");
        const std::uint8_t flag = x_u8(io, p, "flag");
        if (io.ok() && flag > 1) {
            io.fail("unknown post-grid entry flag " + std::to_string(flag));
            return;
        }
        x_bytes(io, p, "data", flag == 0 ? 8 : 76);
    });
    // The current vector and speed factors follow the extra records on every full map.
    // Older native imports only retain the bytes in the original extra property.
    if constexpr (IO::kReading) {
        Bytes raw;
        io.bytes(raw, 20);
        if (!io.ok()) return;
        m.extra.set("freeplay_bounds", to_hex(raw));
        In current(raw);
        vec3(current, m.environment.current_direction);
        current.f32(m.environment.current_min);
        current.f32(m.environment.current_max);
    } else if (m.environment.current_direction == Vec3{} && m.environment.current_min == 0 &&
               m.environment.current_max == 0 && m.extra.get_string("freeplay_bounds")) {
        x_bytes(io, m.extra, "freeplay_bounds", 20);
    } else {
        vec3(io, m.environment.current_direction);
        io.f32(m.environment.current_min);
        io.f32(m.environment.current_max);
    }
    if (version >= 0x123) {
        x_bytes(io, m.extra, "freeplay_camera", 24);
        list(io, m.regions, 21, [&](model::MapRegion& r) {
            io.lstr8(r.name);
            vec3(io, r.position);
            io.u32(r.id);
        });
    }
    // Most maps have no mission conditions. Keep their original extra layout,
    // including the zero count, for compatibility with existing native imports.
    bool extended = false;
    if constexpr (IO::kReading) {
        extended = io.remaining() > 16;
    } else {
        extended = m.extra.find("trailer_prefix") != nullptr;
    }
    if (!extended) {
        x_bytes(io, m.extra, "trailer", 16);
        return;
    }
    x_bytes(io, m.extra, "trailer_prefix", 4);
    x_nodes(io, m.extra, "mission_condition", 37, [&](PropertyNode& condition) {
        expect_u32(io, 0x104, "mission condition version");
        x_lstr8(io, condition, "name");
        x_u32(io, condition, "type");
        x_lstr16(io, condition, "label");
        x_bytes(io, condition, "parameters", 12);
        x_lstr8(io, condition, "message");
        x_u8(io, condition, "flag");
    });
    x_bytes(io, m.extra, "trailer_suffix", 8);
}

} // namespace

void promote_liquid_widths(model::MapEntity& entity) {
    if (!entity.widths.empty() || entity.extra.get_int("u0") != 0x105) return;
    const auto bytes = from_hex(entity.extra.get_string("b12").value_or(""));
    if (!bytes || bytes->size() != 12) return;
    In fields(*bytes);
    float first = 0, second = 0;
    std::uint32_t river = 0;
    fields.f32(first);
    fields.f32(second);
    fields.u32(river);
    if (river != 1 || !std::isfinite(first) || !std::isfinite(second) || first < 0 || second < 0) return;
    entity.widths = {first, second};
    std::erase_if(entity.extra.properties, [](const auto& property) { return property.key == "b12"; });
}

Result<model::Map> read_e4m(ByteView data) {
    // A baked mod holds the native map under the name missions and scripts use. It was converted
    // from an `.e4m` 1:1: no separate object scale and no floor (the `.eft` is still read).
    if (native::is_baked_map(data)) {
        auto baked = native::read_baked_map(data);
        if (!baked) {
            return make_error(baked.error().message);
        }
        return std::move(baked->map);
    }
    In in(data);
    Map m;
    map_layout(in, m);
    if (in.ok() && !in.at_end()) {
        in.fail(std::to_string(in.remaining()) + " unread bytes");
    }
    if (!in.ok()) {
        return make_error(in.error());
    }
    place_entities(m);
    return m;
}

Result<Bytes> write_e4m(const model::Map& m) {
    Out out;
    // The layout templates take a mutable map but only assign to it when reading.
    map_layout(out, const_cast<Map&>(m));
    if (!out.ok()) {
        return make_error(out.error());
    }
    return out.take();
}

Result<model::TerrainTexture> read_eft(ByteView data) {
    ByteReader r(data);
    const auto reserved = r.u32();
    const auto version = r.u32();
    const auto tiles_x = r.u32();
    const auto tiles_y = r.u32();
    if (!tiles_y) {
        return make_error("floor texture header truncated");
    }
    if (*reserved != 0 || *version != 0x101) {
        return make_error("not a floor texture (header " + hex(*reserved) + ", version " + hex(*version) + ")");
    }
    if (*tiles_x == 0 || *tiles_y == 0 || *tiles_x > 64 || *tiles_y > 64) {
        return make_error("implausible tile grid " + std::to_string(*tiles_x) + " x " + std::to_string(*tiles_y));
    }
    model::TerrainTexture t;
    t.tiles_x = *tiles_x;
    t.tiles_y = *tiles_y;
    for (auto& entry : t.chunk_tiles) {
        const auto v = r.i32();
        if (!v) {
            return make_error("floor texture chunk table truncated");
        }
        entry = *v;
    }
    // An E4M+ floor has a tile for each of its 1,024 chunks, more than the table can name: the tiles
    // lie row by row, first row at +Y (likely; no converted map with content has been checked).
    if (t.tiles_x == kExpandedFloorSide && t.tiles_y == kExpandedFloorSide) {
        t.chunks = {kExpandedFloorSide, kExpandedFloorSide};
        t.chunk_tiles.resize(t.chunks.count());
        for (std::size_t i = 0; i < t.chunk_tiles.size(); ++i) {
            t.chunk_tiles[i] = static_cast<std::int32_t>(i);
        }
    }
    const std::size_t n_tiles = std::size_t{t.tiles_x} * t.tiles_y;
    if (r.remaining() != n_tiles * kEftTileBytes) {
        return make_error("floor texture has " + std::to_string(r.remaining()) + " tile bytes, expected " +
                          std::to_string(n_tiles * kEftTileBytes));
    }
    t.tiles.reserve(n_tiles);
    for (std::size_t i = 0; i < n_tiles; ++i) {
        const auto bytes = r.bytes(kEftTileBytes);
        t.tiles.push_back({model::PixelFormat::Bc1, kEftTileSide, kEftTileSide, Bytes(bytes->begin(), bytes->end())});
    }
    return t;
}

Result<Bytes> write_eft(const model::TerrainTexture& t) {
    if (t.tiles.size() != std::size_t{t.tiles_x} * t.tiles_y) {
        return make_error("floor texture needs tiles_x * tiles_y tiles");
    }
    if (t.chunk_tiles.size() != t.chunks.count()) {
        return make_error("floor texture needs one table entry for each chunk");
    }
    if (t.chunks != model::GridSize{16, 16}) {
        const model::GridSize expanded{kExpandedFloorSide, kExpandedFloorSide};
        bool in_order = t.chunks == expanded && t.tiles_x == expanded.x && t.tiles_y == expanded.y;
        for (std::size_t i = 0; in_order && i < t.chunk_tiles.size(); ++i) {
            in_order = t.chunk_tiles[i] == static_cast<std::int32_t>(i);
        }
        if (!in_order) {
            return make_error("floor texture holds 16 x 16 chunks, or 32 x 32 with their tiles in order");
        }
    }
    Bytes out;
    out.reserve(16 + kEftTableSize * 4 + t.tiles.size() * kEftTileBytes);
    auto u32 = [&](std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    };
    u32(0);
    u32(0x101);
    u32(t.tiles_x);
    u32(t.tiles_y);
    for (std::size_t i = 0; i < kEftTableSize; ++i) {
        u32(static_cast<std::uint32_t>(t.chunk_tiles[i]));
    }
    for (const auto& tile : t.tiles) {
        if (tile.format != model::PixelFormat::Bc1 || tile.width != kEftTileSide || tile.height != kEftTileSide ||
            tile.data.size() != kEftTileBytes) {
            return make_error("floor texture tiles must be 512 x 512 BC1");
        }
        out.insert(out.end(), tile.data.begin(), tile.data.end());
    }
    return out;
}

std::vector<model::MapEntryPoint> map_entry_points(const model::Map& map) {
    std::vector<model::MapEntryPoint> out;
    const auto bytes = from_hex(map.extra.get_string("entry_points").value_or(""));
    if (!bytes) {
        return out;
    }
    // u32 (258), u32 exit (0 entry, 1 exit), u32 medium (0 land, 1 water, 2 air),
    // position 3f, direction 3f, distance f32, u32 vehicle_type (VehicleType or 500).
    constexpr std::size_t kSize = 44;
    for (std::size_t at = 0; at + kSize <= bytes->size(); at += kSize) {
        float f[11];
        std::memcpy(f, bytes->data() + at, sizeof f);
        model::MapEntryPoint e{{f[3], f[4], f[5]}, {f[6], f[7], f[8]}, f[9]};
        std::uint32_t u[3]{};
        std::memcpy(u, bytes->data() + at, sizeof u);
        e.kind = u[0];
        e.exit = u[1] != 0;
        e.medium = u[2];
        std::memcpy(&e.vehicle_type, bytes->data() + at + 40, 4);
        bool finite = true;
        for (int k = 3; k < 10; ++k) {
            finite = finite && std::isfinite(f[k]) && std::fabs(f[k]) < 1e7f;
        }
        if (finite) {
            out.push_back(e);
        }
    }
    return out;
}

void set_entry_points(model::Map& map, const std::vector<model::MapEntryPoint>& points) {
    Bytes bytes(points.size() * 44, 0);
    for (std::size_t i = 0; i < points.size(); ++i) {
        const model::MapEntryPoint& p = points[i];
        std::uint8_t* at = bytes.data() + i * 44;
        const std::uint32_t u[3] = {p.kind, p.exit ? 1u : 0u, p.medium};
        std::memcpy(at, u, sizeof u);
        const float f[7] = {p.position.x, p.position.y, p.position.z, p.direction.x,
                            p.direction.y, p.direction.z, p.distance};
        std::memcpy(at + 12, f, sizeof f);
        std::memcpy(at + 40, &p.vehicle_type, 4);
    }
    map.extra.set("entry_points", to_hex(bytes));
}

namespace {

std::string camera_hex(const model::MapCameraView& c) {
    const float f[6] = {c.position.x, c.position.y, c.position.z, c.yaw, c.pitch, c.roll};
    Bytes bytes(sizeof f);
    std::memcpy(bytes.data(), f, sizeof f);
    return to_hex(bytes);
}

} // namespace

void set_cameras(model::Map& map, const std::vector<model::MapCameraView>& cameras) {
    model::PropertyNode& extra = map.extra;
    std::erase_if(extra.children, [](const model::PropertyNode& n) { return n.name == "camera"; });
    extra.child_groups.clear();
    for (const model::MapCameraView& c : cameras) {
        model::PropertyNode node;
        node.name = "camera";
        node.properties = {{"name", c.name}, {"data", camera_hex(c)}};
        extra.children.push_back(std::move(node));
    }
}

std::optional<model::MapCameraView> map_start_camera(const model::Map& map) {
    const auto bytes = from_hex(map.extra.get_string("start_camera").value_or(""));
    float f[6];
    if (!bytes || bytes->size() != sizeof f) {
        return std::nullopt;
    }
    std::memcpy(f, bytes->data(), sizeof f);
    if (!std::all_of(std::begin(f), std::end(f), [](float v) { return std::isfinite(v) && std::fabs(v) < 1e7f; })) {
        return std::nullopt;
    }
    return model::MapCameraView{"", {f[0], f[1], f[2]}, f[3], f[4], f[5]};
}

void set_start_camera(model::Map& map, const std::optional<model::MapCameraView>& camera) {
    if (camera) {
        map.extra.set("start_camera", camera_hex(*camera));
    }
}

std::vector<model::MapCameraView> map_cameras(const model::Map& map) {
    std::vector<model::MapCameraView> out;
    for (const auto& node : map.extra.children) {
        if (node.name != "camera") {
            continue;
        }
        const auto name = node.get_string("name");
        const auto bytes = from_hex(node.get_string("data").value_or(""));
        float f[6]; // position, yaw, pitch, roll
        if (!name || !bytes || bytes->size() != sizeof f) {
            continue;
        }
        std::memcpy(f, bytes->data(), sizeof f);
        if (std::all_of(std::begin(f), std::end(f), [](float v) { return std::isfinite(v) && std::fabs(v) < 1e7f; })) {
            out.push_back({*name, {f[0], f[1], f[2]}, f[3], f[4], f[5]});
        }
    }
    return out;
}

} // namespace oe::codec::legacy
