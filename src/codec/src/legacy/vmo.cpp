#include "oe/codec/legacy/vmo.hpp"

#include "oe/core/text.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

namespace oe::codec::legacy {
namespace {

constexpr std::string_view kMagicInt16 = "VMOTA";
constexpr std::string_view kMagicInt32 = "VMOTC";
constexpr std::size_t kMagicSize = 5;
constexpr std::uint8_t kVersion = 1;

// Per clip, after the name: bytes of unknown meaning, zero in every known file.
constexpr std::size_t kReservedSize = 17;
// Per clip, after the key intervals: a u32 of unknown meaning, 1 in every known file...
constexpr std::uint32_t kFlagValue = 1;
// ...followed by this many bytes per key, zero in every known file.
constexpr std::size_t kZeroBytesPerKey = 24;

constexpr std::size_t kMatrixSize = 16 * 4;
// Name terminator, reserved bytes, key count, bone count, flag.
constexpr std::size_t kMinClipSize = 1 + kReservedSize + 2 + 2 + 4;
constexpr std::size_t kMaxCount = std::numeric_limits<std::uint16_t>::max();
// Largest integer magnitude up to which every integer is exactly a float.
constexpr std::int64_t kMaxExactFloatInt = std::int64_t{1} << 24;

std::size_t bounds_size(bool wide) { return 6 * (wide ? 4 : 2); }

// Bytes a clip with these counts needs at least, after its name and reserved bytes.
std::uint64_t clip_body_size(std::uint64_t keys, std::uint64_t bones, bool wide) {
    return keys * bounds_size(wide) + (keys > 0 ? keys - 1 : 0) * 4 + 4 + keys * kZeroBytesPerKey +
           bones * (1 + keys * kMatrixSize);
}

class Reader {
public:
    explicit Reader(ByteView data) : r_(data) {}

    Result<model::SkeletalAnimationSet> file(VmoVariant* variant) {
        model::SkeletalAnimationSet set;
        if (!header(set) || !clips(set)) {
            return Error{error_};
        }
        if (variant) {
            *variant = wide_ ? VmoVariant::Int32Bounds : VmoVariant::Int16Bounds;
        }
        return set;
    }

private:
    bool fail(std::string message) {
        if (error_.empty()) {
            error_ = std::move(message) + " at offset " + std::to_string(r_.position());
        }
        return false;
    }

    bool header(model::SkeletalAnimationSet& set) {
        auto magic = r_.bytes(kMagicSize);
        if (!magic) {
            return fail("truncated magic");
        }
        const std::string_view m(reinterpret_cast<const char*>(magic->data()), magic->size());
        if (m != kMagicInt16 && m != kMagicInt32) {
            return fail("not a .vmo file (bad magic)");
        }
        wide_ = m == kMagicInt32;
        auto version = r_.u8();
        auto n_clips = r_.u16();
        auto total_keys = r_.u32();
        auto n_bones = r_.u32();
        if (!version || !n_clips || !total_keys || !n_bones) {
            return fail("truncated header");
        }
        if (*version != kVersion) {
            return fail("unsupported version " + std::to_string(*version));
        }
        if (*n_clips > r_.remaining() / kMinClipSize) {
            return fail("implausible clip count " + std::to_string(*n_clips));
        }
        if (*n_bones > kMaxCount) {
            return fail("implausible bone count " + std::to_string(*n_bones));
        }
        if (*n_clips == 0 && *n_bones != 0) {
            // The bone count is only kept through the clips.
            return fail("file without clips declares " + std::to_string(*n_bones) + " bones");
        }
        n_bones_ = *n_bones;
        total_keys_ = *total_keys;
        set.clips.resize(*n_clips);
        return true;
    }

    bool clips(model::SkeletalAnimationSet& set) {
        std::uint64_t keys = 0;
        for (auto& c : set.clips) {
            if (!clip(c)) {
                return false;
            }
            keys += c.key_times_ms.size();
        }
        if (keys != total_keys_) {
            return fail("header key total " + std::to_string(total_keys_) + " does not match the clips' " +
                        std::to_string(keys));
        }
        if (!r_.at_end()) {
            return fail(std::to_string(r_.remaining()) + " trailing bytes");
        }
        return true;
    }

    bool cstr(std::string& out, const char* what) {
        std::string raw;
        for (;;) {
            auto c = r_.u8();
            if (!c) {
                return fail(std::string("unterminated ") + what);
            }
            if (*c == 0) {
                break;
            }
            raw.push_back(static_cast<char>(*c));
        }
        out = text::windows1252_to_utf8(raw);
        return true;
    }

    bool all_zero(std::size_t count, const char* what) {
        auto block = r_.bytes(count);
        if (!block) {
            return fail(std::string("truncated ") + what);
        }
        if (std::any_of(block->begin(), block->end(), [](std::uint8_t b) { return b != 0; })) {
            return fail(std::string("non-zero ") + what + " (meaning unknown; zero in every known file)");
        }
        return true;
    }

    bool bound_value(float& out) {
        std::int64_t v = 0;
        if (wide_) {
            auto x = r_.i32();
            if (!x) {
                return fail("truncated key bounds");
            }
            v = *x;
            if (v > kMaxExactFloatInt || v < -kMaxExactFloatInt) {
                return fail("key bound " + std::to_string(v) + " too large to keep exactly");
            }
        } else {
            auto x = r_.u16();
            if (!x) {
                return fail("truncated key bounds");
            }
            v = static_cast<std::int16_t>(*x);
        }
        out = static_cast<float>(v);
        return true;
    }

    bool clip(model::AnimationClip& c) {
        if (!cstr(c.name, "clip name") || !all_zero(kReservedSize, "reserved clip bytes")) {
            return false;
        }
        auto n_keys = r_.u16();
        auto n_bones = r_.u16();
        if (!n_keys || !n_bones) {
            return fail("truncated clip counts");
        }
        if (*n_bones != n_bones_) {
            return fail("clip '" + c.name + "' has " + std::to_string(*n_bones) + " bones, header says " +
                        std::to_string(n_bones_));
        }
        if (clip_body_size(*n_keys, *n_bones, wide_) > r_.remaining()) {
            return fail("implausible key count " + std::to_string(*n_keys) + " for clip '" + c.name + "'");
        }

        c.key_bounds.resize(*n_keys);
        for (auto& b : c.key_bounds) {
            if (!bound_value(b.min.x) || !bound_value(b.min.y) || !bound_value(b.min.z) ||
                !bound_value(b.max.x) || !bound_value(b.max.y) || !bound_value(b.max.z)) {
                return false;
            }
        }

        // The file stores the step between consecutive keys; the model keeps absolute times.
        c.key_times_ms.reserve(*n_keys);
        std::uint64_t time = 0;
        for (std::size_t k = 0; k < *n_keys; ++k) {
            if (k > 0) {
                auto step = r_.u32();
                if (!step) {
                    return fail("truncated key intervals");
                }
                time += *step;
                if (time > std::numeric_limits<std::uint32_t>::max()) {
                    return fail("clip '" + c.name + "' is too long");
                }
            }
            c.key_times_ms.push_back(static_cast<std::uint32_t>(time));
        }

        auto flag = r_.u32();
        if (!flag) {
            return fail("truncated clip flag");
        }
        if (*flag != kFlagValue) {
            return fail("clip flag " + std::to_string(*flag) + " (meaning unknown; 1 in every known file)");
        }
        if (!all_zero(std::size_t{*n_keys} * kZeroBytesPerKey, "per-key block")) {
            return false;
        }

        c.tracks.resize(*n_bones);
        for (auto& t : c.tracks) {
            if (!cstr(t.bone, "bone name")) {
                return false;
            }
            t.local_transforms.resize(*n_keys);
            for (auto& m : t.local_transforms) {
                for (auto& row : m.m) {
                    for (auto& v : row) {
                        auto f = r_.f32();
                        if (!f) {
                            return fail("truncated bone transform");
                        }
                        v = *f;
                    }
                }
            }
        }
        return true;
    }

    ByteReader r_;
    std::string error_;
    bool wide_ = false;
    std::uint32_t n_bones_ = 0;
    std::uint32_t total_keys_ = 0;
};

// UTF-8 to Windows-1252, the inverse of text::windows1252_to_utf8. Fails on code
// points the code page cannot hold and on NUL (names are NUL-terminated).
bool encode_windows1252(std::string_view utf8, std::string& out) {
    // UTF-8 of each byte 0x80..0xFF; UTF-8 is prefix-free, so at most one entry matches.
    static const std::array<std::string, 128> kHigh = [] {
        std::array<std::string, 128> t;
        for (std::size_t i = 0; i < t.size(); ++i) {
            t[i] = text::windows1252_to_utf8(std::string(1, static_cast<char>(0x80 + i)));
        }
        return t;
    }();
    out.clear();
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        if (c == 0) {
            return false;
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }
        const auto rest = utf8.substr(i);
        const auto it =
            std::find_if(kHigh.begin(), kHigh.end(), [&](const std::string& s) { return rest.starts_with(s); });
        if (it == kHigh.end()) {
            return false;
        }
        out.push_back(static_cast<char>(0x80 + (it - kHigh.begin())));
        i += it->size();
    }
    return true;
}

class Writer {
public:
    explicit Writer(VmoVariant variant) : wide_(variant == VmoVariant::Int32Bounds) {}

    Result<Bytes> file(const model::SkeletalAnimationSet& set) {
        if (set.clips.size() > kMaxCount) {
            return make_error("too many clips: " + std::to_string(set.clips.size()));
        }
        const std::size_t n_bones = set.clips.empty() ? 0 : set.clips.front().tracks.size();
        if (n_bones > kMaxCount) {
            return make_error("too many bones: " + std::to_string(n_bones));
        }
        std::uint64_t total_keys = 0;
        for (const auto& c : set.clips) {
            total_keys += c.key_times_ms.size();
        }
        const auto magic = wide_ ? kMagicInt32 : kMagicInt16;
        out_.insert(out_.end(), magic.begin(), magic.end());
        out_.push_back(kVersion);
        u16(static_cast<std::uint16_t>(set.clips.size()));
        u32(static_cast<std::uint32_t>(total_keys)); // < 65535 * 65535, cannot overflow
        u32(static_cast<std::uint32_t>(n_bones));
        for (const auto& c : set.clips) {
            if (!clip(c, n_bones)) {
                return Error{error_};
            }
        }
        return std::move(out_);
    }

private:
    bool fail(std::string message) {
        error_ = std::move(message);
        return false;
    }

    void u16(std::uint16_t v) {
        out_.push_back(static_cast<std::uint8_t>(v));
        out_.push_back(static_cast<std::uint8_t>(v >> 8));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            out_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
        }
    }

    bool cstr(const std::string& s, const char* what) {
        std::string raw;
        if (!encode_windows1252(s, raw)) {
            return fail(std::string(what) + " '" + s + "' contains NUL or characters outside Windows-1252");
        }
        out_.insert(out_.end(), raw.begin(), raw.end());
        out_.push_back(0);
        return true;
    }

    bool bound_value(float v, const std::string& clip) {
        const double lo = wide_ ? -2147483648.0 : -32768.0;
        const double hi = wide_ ? 2147483647.0 : 32767.0;
        if (!std::isfinite(v) || std::trunc(v) != v || v < lo || v > hi) {
            return fail("key bound " + std::to_string(v) + " of clip '" + clip +
                        "' is not an integer in range");
        }
        if (wide_) {
            u32(static_cast<std::uint32_t>(static_cast<std::int32_t>(v)));
        } else {
            u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(v)));
        }
        return true;
    }

    bool clip(const model::AnimationClip& c, std::size_t n_bones) {
        const std::size_t n_keys = c.key_times_ms.size();
        if (n_keys > kMaxCount) {
            return fail("clip '" + c.name + "' has too many keys: " + std::to_string(n_keys));
        }
        if (c.key_bounds.size() != n_keys) {
            return fail("clip '" + c.name + "' has " + std::to_string(c.key_bounds.size()) +
                        " key bounds for " + std::to_string(n_keys) + " keys");
        }
        if (c.tracks.size() != n_bones) {
            return fail("clip '" + c.name + "' has " + std::to_string(c.tracks.size()) +
                        " tracks, the first clip " + std::to_string(n_bones));
        }
        if (n_keys > 0 && c.key_times_ms.front() != 0) {
            return fail("clip '" + c.name + "' does not start at time 0");
        }
        if (!std::is_sorted(c.key_times_ms.begin(), c.key_times_ms.end())) {
            return fail("clip '" + c.name + "' has decreasing key times");
        }
        for (const auto& t : c.tracks) {
            if (t.local_transforms.size() != n_keys) {
                return fail("track '" + t.bone + "' of clip '" + c.name + "' has " +
                            std::to_string(t.local_transforms.size()) + " transforms for " +
                            std::to_string(n_keys) + " keys");
            }
        }

        if (!cstr(c.name, "clip name")) {
            return false;
        }
        out_.insert(out_.end(), kReservedSize, 0);
        u16(static_cast<std::uint16_t>(n_keys));
        u16(static_cast<std::uint16_t>(n_bones));
        for (const auto& b : c.key_bounds) {
            for (const float v : {b.min.x, b.min.y, b.min.z, b.max.x, b.max.y, b.max.z}) {
                if (!bound_value(v, c.name)) {
                    return false;
                }
            }
        }
        for (std::size_t k = 1; k < n_keys; ++k) {
            u32(c.key_times_ms[k] - c.key_times_ms[k - 1]);
        }
        u32(kFlagValue);
        out_.insert(out_.end(), n_keys * kZeroBytesPerKey, 0);
        for (const auto& t : c.tracks) {
            if (!cstr(t.bone, "bone name")) {
                return false;
            }
            for (const auto& m : t.local_transforms) {
                for (const auto& row : m.m) {
                    for (const float v : row) {
                        std::uint32_t bits;
                        std::memcpy(&bits, &v, sizeof bits);
                        u32(bits);
                    }
                }
            }
        }
        return true;
    }

    bool wide_;
    Bytes out_;
    std::string error_;
};

} // namespace

Result<model::SkeletalAnimationSet> read_vmo(ByteView data, VmoVariant* variant) {
    return Reader(data).file(variant);
}

Result<Bytes> write_vmo(const model::SkeletalAnimationSet& set, VmoVariant variant) {
    return Writer(variant).file(set);
}

} // namespace oe::codec::legacy
