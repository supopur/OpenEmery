#include "oe/codec/legacy/vmo.hpp"

#include <doctest/doctest.h>

#include <cstring>
#include <string>
#include <vector>

using namespace oe;
using namespace oe::codec::legacy;
using namespace oe::model;

namespace {

// Builds .vmo bytes by hand, following docs/formats/vmo.md, independently of the writer.
struct Builder {
    Bytes b;
    void u8(std::uint8_t v) { b.push_back(v); }
    void u16(std::uint16_t v) {
        u8(static_cast<std::uint8_t>(v));
        u8(static_cast<std::uint8_t>(v >> 8));
    }
    void u32(std::uint32_t v) {
        u16(static_cast<std::uint16_t>(v));
        u16(static_cast<std::uint16_t>(v >> 16));
    }
    void f32(float f) {
        std::uint32_t v;
        std::memcpy(&v, &f, sizeof v);
        u32(v);
    }
    void str(const std::string& s) {
        b.insert(b.end(), s.begin(), s.end());
        u8(0);
    }
    void zeros(std::size_t n) { b.insert(b.end(), n, 0); }
    void bound(bool wide, int v) {
        if (wide) {
            u32(static_cast<std::uint32_t>(v));
        } else {
            u16(static_cast<std::uint16_t>(v));
        }
    }
};

// Matrix of bone `bone` at key `key`: a rotation-free transform with a translation
// that identifies the bone and key, so a mix-up in the order shows.
void matrix(Builder& w, int bone, int key) {
    const float t[3] = {static_cast<float>(bone) + 0.25f, static_cast<float>(key) - 0.5f,
                        10.0f * static_cast<float>(bone) + static_cast<float>(key)};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            w.f32(c == 3 && r < 3 ? t[r] : (r == c ? 1.0f : 0.0f));
        }
    }
}

struct ClipSpec {
    std::string name;
    std::vector<std::uint32_t> intervals; // size = keys - 1
};

// Two bones; clip 0 "BindPose" with one key, clip 1 "walk" with three keys,
// one of the intervals 0 ms (as in the original files).
Bytes sample_file(bool wide) {
    const std::vector<ClipSpec> clips = {{"BindPose", {}}, {"walk", {33, 0}}};
    const std::vector<std::string> bones = {"anchor", "head"};
    Builder w;
    w.str(wide ? "VMOTC" : "VMOTA");
    w.b.pop_back(); // magic has no terminator
    w.u8(1);
    w.u16(static_cast<std::uint16_t>(clips.size()));
    w.u32(4); // total keys
    w.u32(static_cast<std::uint32_t>(bones.size()));
    for (const auto& c : clips) {
        const int keys = static_cast<int>(c.intervals.size()) + 1;
        w.str(c.name);
        w.zeros(17);
        w.u16(static_cast<std::uint16_t>(keys));
        w.u16(static_cast<std::uint16_t>(bones.size()));
        for (int k = 0; k < keys; ++k) {
            for (int v : {-8, -34, 0, 12, 34, 108}) {
                w.bound(wide, v + k);
            }
        }
        for (auto i : c.intervals) {
            w.u32(i);
        }
        w.u32(1);
        w.zeros(24 * static_cast<std::size_t>(keys));
        for (std::size_t bi = 0; bi < bones.size(); ++bi) {
            w.str(bones[bi]);
            for (int k = 0; k < keys; ++k) {
                matrix(w, static_cast<int>(bi), k);
            }
        }
    }
    return w.b;
}

// Offset of the first byte after the first clip's name in sample_file().
constexpr std::size_t kFirstClipReserved = 16 + sizeof("BindPose");
constexpr std::size_t kFirstClipKeys = kFirstClipReserved + 17;

void check_sample(const SkeletalAnimationSet& set) {
    REQUIRE(set.clips.size() == 2);
    CHECK(set.clips[0].name == "BindPose");
    CHECK(set.clips[0].key_times_ms == std::vector<std::uint32_t>{0});
    const AnimationClip& walk = set.clips[1];
    CHECK(walk.name == "walk");
    CHECK(walk.key_times_ms == std::vector<std::uint32_t>{0, 33, 33});
    REQUIRE(walk.key_bounds.size() == 3);
    CHECK(walk.key_bounds[2] == Aabb{{-6, -32, 2}, {14, 36, 110}});
    REQUIRE(walk.tracks.size() == 2);
    CHECK(walk.tracks[0].bone == "anchor");
    CHECK(walk.tracks[1].bone == "head");
    REQUIRE(walk.tracks[1].local_transforms.size() == 3);
    const Mat4& m = walk.tracks[1].local_transforms[2];
    CHECK(m.m[0][3] == 1.25f);
    CHECK(m.m[1][3] == 1.5f);
    CHECK(m.m[2][3] == 12.0f);
    CHECK(m.m[3] == std::array<float, 4>{0, 0, 0, 1});
    CHECK(m.m[0][0] == 1.0f);
}

} // namespace

TEST_CASE("both variants read into the same model and write back byte for byte") {
    const Bytes narrow = sample_file(false);
    const Bytes wide = sample_file(true);
    VmoVariant vn{}, vw{};
    auto a = read_vmo(narrow, &vn);
    auto c = read_vmo(wide, &vw);
    REQUIRE_MESSAGE(a.ok(), a.error().message);
    REQUIRE_MESSAGE(c.ok(), c.error().message);
    CHECK(vn == VmoVariant::Int16Bounds);
    CHECK(vw == VmoVariant::Int32Bounds);
    check_sample(*a);
    CHECK(*a == *c);

    auto wa = write_vmo(*a, VmoVariant::Int16Bounds);
    auto wc = write_vmo(*c, VmoVariant::Int32Bounds);
    REQUIRE(wa.ok());
    REQUIRE(wc.ok());
    CHECK(*wa == narrow);
    CHECK(*wc == wide);
}

TEST_CASE("truncation at every offset fails cleanly") {
    for (bool wide : {false, true}) {
        const Bytes full = sample_file(wide);
        for (std::size_t cut = 0; cut < full.size(); ++cut) {
            const ByteView part(full.data(), cut);
            CHECK_MESSAGE(!read_vmo(part).ok(), "cut at " << cut);
        }
        Bytes longer = full;
        longer.push_back(0);
        auto r = read_vmo(longer);
        REQUIRE(!r.ok());
        CHECK(r.error().message.find("trailing") != std::string::npos);
    }
}

TEST_CASE("bad magic and version are rejected") {
    Bytes b = sample_file(false);
    b[4] = 'B';
    CHECK(!read_vmo(b).ok());
    b = sample_file(false);
    b[5] = 2;
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("version") != std::string::npos);
}

TEST_CASE("implausible counts fail before allocating") {
    Bytes b = sample_file(true);
    b[6] = 0xFF; // clip count 0xFFFF
    b[7] = 0xFF;
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("implausible clip count") != std::string::npos);

    b = sample_file(true);
    b[kFirstClipKeys] = 0xFF; // key count of clip 0
    b[kFirstClipKeys + 1] = 0xFF;
    r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("implausible key count") != std::string::npos);

    b = sample_file(true);
    b[0x0e] = 1; // header bone count 65538
    r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("implausible bone count") != std::string::npos);
}

TEST_CASE("inconsistent counts are rejected") {
    Bytes b = sample_file(false);
    b[0x0c] = 3; // header bone count
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("bones") != std::string::npos);

    // No clips but a bone count: the model could not keep it.
    Builder w;
    w.str("VMOTA");
    w.b.pop_back();
    w.u8(1);
    w.u16(0);
    w.u32(0);
    w.u32(20);
    CHECK(!read_vmo(w.b).ok());
}

TEST_CASE("mismatched header key total is accepted when clips and EOF are valid") {
    for (std::uint8_t total : {std::uint8_t{0}, std::uint8_t{5}, std::uint8_t{99}}) {
        Bytes b = sample_file(false);
        b[0x08] = total; // header total keys (actual sum is 4)
        auto r = read_vmo(b);
        REQUIRE_MESSAGE(r.ok(), r.error().message);
        check_sample(*r);
    }

    Bytes b = sample_file(false);
    b[0x08] = 5;
    b.push_back(0);
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("trailing") != std::string::npos);
}

TEST_CASE("fields of unknown meaning must have their known values") {
    Bytes b = sample_file(false);
    b[kFirstClipReserved + 5] = 1;
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("reserved") != std::string::npos);

    // Clip 0 of the narrow sample: 1 key, so 12 bytes of bounds, no intervals, then the flag.
    const std::size_t flag = kFirstClipKeys + 4 + 12;
    b = sample_file(false);
    b[flag] = 2;
    r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("flag") != std::string::npos);

    b = sample_file(false);
    b[flag + 4 + 23] = 7;
    r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("per-key block") != std::string::npos);
}

TEST_CASE("wide bounds that a float cannot hold exactly are rejected") {
    Bytes b = sample_file(true);
    const std::size_t first_bound = kFirstClipKeys + 4;
    b[first_bound + 3] = 0x40; // 0x40000000 + low bytes
    auto r = read_vmo(b);
    REQUIRE(!r.ok());
    CHECK(r.error().message.find("key bound") != std::string::npos);
}

TEST_CASE("writer validates the model") {
    auto base = read_vmo(sample_file(false));
    REQUIRE(base.ok());

    SkeletalAnimationSet s = *base;
    s.clips[1].key_bounds[0].min.x = 0.5f;
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].key_bounds[0].max.z = 40000.0f;
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());
    auto wide = write_vmo(s, VmoVariant::Int32Bounds);
    REQUIRE(wide.ok());
    auto back = read_vmo(*wide);
    REQUIRE(back.ok());
    CHECK(*back == s);

    s = *base;
    s.clips[1].tracks.pop_back();
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].tracks[0].local_transforms.pop_back();
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].key_bounds.pop_back();
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].key_times_ms = {5, 33, 33};
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].key_times_ms = {0, 33, 20};
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].name = "walk 消防";
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());

    s = *base;
    s.clips[1].tracks[0].bone = std::string("a\0b", 3);
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());
}

TEST_CASE("names are Windows-1252 in the file and UTF-8 in the model") {
    auto base = read_vmo(sample_file(false));
    REQUIRE(base.ok());
    SkeletalAnimationSet s = *base;
    s.clips[1].name = "Žebřík€é"; // ř is not in Windows-1252
    CHECK(!write_vmo(s, VmoVariant::Int16Bounds).ok());
    s.clips[1].name = "Žeb€é";
    auto bytes = write_vmo(s, VmoVariant::Int16Bounds);
    REQUIRE(bytes.ok());
    const std::string expected = "\x8E"
                                 "eb\x80\xE9";
    const std::string file(bytes->begin(), bytes->end());
    CHECK(file.find(expected + '\0') != std::string::npos);
    auto back = read_vmo(*bytes);
    REQUIRE(back.ok());
    CHECK(*back == s);
}

TEST_CASE("an empty set and a clip without keys round-trip") {
    SkeletalAnimationSet s;
    auto bytes = write_vmo(s, VmoVariant::Int32Bounds);
    REQUIRE(bytes.ok());
    CHECK(bytes->size() == 16);
    auto back = read_vmo(*bytes);
    REQUIRE(back.ok());
    CHECK(*back == s);

    s.clips.push_back(AnimationClip{"empty", {}, {}, {BoneTrack{"root", {}}}});
    bytes = write_vmo(s, VmoVariant::Int16Bounds);
    REQUIRE(bytes.ok());
    back = read_vmo(*bytes);
    REQUIRE(back.ok());
    CHECK(*back == s);
}
