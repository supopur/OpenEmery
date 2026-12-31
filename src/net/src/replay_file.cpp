// The .oereplay file and its chunks. Layout: "OEREPLAY", u32 format, u32 protocol, u32 head size,
// u32 head CRC-32, the head (info, welcomes, chunk index), then the chunks, each zlib-compressed.
// All numbers are little-endian. Nothing read is trusted.

#include "oe/net/protocol.hpp"
#include "oe/net/replay.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

namespace oe::net {
namespace {

constexpr std::array<std::uint8_t, 8> kMagic = {'O', 'E', 'R', 'E', 'P', 'L', 'A', 'Y'};
constexpr std::size_t kPrefix = 24;
constexpr std::size_t kMaxHead = std::size_t{32} << 20;
constexpr std::size_t kMaxPicture = std::size_t{16} << 20;
constexpr std::size_t kMaxChunk = std::size_t{256} << 20; // raw
constexpr std::size_t kMaxFile = std::size_t{2} << 30;
constexpr std::size_t kMaxChunks = 100000;
// No zlib stream expands further than this.
constexpr std::size_t kMaxRatio = 1100;

void put_u8(Bytes& out, std::uint8_t v) {
    out.push_back(v);
}
void put_u32(Bytes& out, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}
void put_u64(Bytes& out, std::uint64_t v) {
    put_u32(out, static_cast<std::uint32_t>(v));
    put_u32(out, static_cast<std::uint32_t>(v >> 32));
}
void put_f64(Bytes& out, double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof bits);
    put_u64(out, bits);
}
void put_blob(Bytes& out, ByteView v) {
    put_u32(out, static_cast<std::uint32_t>(v.size()));
    out.insert(out.end(), v.begin(), v.end());
}
void put_text(Bytes& out, const std::string& v) {
    put_blob(out, ByteView(reinterpret_cast<const std::uint8_t*>(v.data()), v.size()));
}

// Reads with a sticky failure, so a caller checks once.
struct In {
    ByteReader reader;
    bool ok = true;

    template <class T> T take(std::optional<T> v) {
        if (!v) {
            ok = false;
            return T{};
        }
        return *v;
    }
    std::uint8_t u8() { return take(reader.u8()); }
    std::uint32_t u32() { return take(reader.u32()); }
    std::uint64_t u64() { return take(reader.u64()); }
    double f64() {
        const std::uint64_t bits = u64();
        double v = 0;
        std::memcpy(&v, &bits, sizeof v);
        if (!std::isfinite(v)) {
            ok = false;
            return 0;
        }
        return v;
    }
    ByteView blob(std::size_t most = kMaxChunk) {
        const std::uint32_t size = u32();
        if (!ok || size > most) {
            ok = false;
            return {};
        }
        return take(reader.bytes(size));
    }
    std::string text() {
        const ByteView v = blob(std::size_t{1} << 16);
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
    // A count of entries of at least `least` bytes each.
    std::size_t count(std::size_t least) {
        const std::uint32_t n = u32();
        if (!ok || n > reader.remaining() / least) {
            ok = false;
            return 0;
        }
        return n;
    }
};

std::uint32_t checksum(ByteView data) {
    uLong crc = crc32(0L, nullptr, 0);
    if (!data.empty()) {
        crc = crc32(crc, data.data(), static_cast<uInt>(data.size()));
    }
    return static_cast<std::uint32_t>(crc);
}

struct IndexEntry {
    ReplayChunk chunk;
    std::uint32_t packed = 0, raw = 0, crc = 0;
};
struct Head {
    ReplayInfo info;
    std::vector<Bytes> welcomes;
    std::vector<IndexEntry> index;
};
struct Prefix {
    std::uint32_t protocol = 0, head_size = 0, head_crc = 0;
};

Result<Prefix> read_prefix(ByteView data, std::size_t file_size) {
    if (data.size() < kPrefix || !std::equal(kMagic.begin(), kMagic.end(), data.begin())) {
        return make_error("not a replay");
    }
    In in{ByteReader(data.subspan(kMagic.size()))};
    const std::uint32_t format = in.u32();
    Prefix p;
    p.protocol = in.u32();
    p.head_size = in.u32();
    p.head_crc = in.u32();
    if (format != kReplayFormat) {
        return make_error("replay of another format version");
    }
    if (p.head_size > kMaxHead || file_size < kPrefix || p.head_size > file_size - kPrefix) {
        return make_error("replay is cut short or damaged");
    }
    return p;
}

Result<Head> read_head(ByteView data, const Prefix& prefix, std::size_t file_size) {
    if (checksum(data) != prefix.head_crc) {
        return make_error("replay head is damaged");
    }
    In in{ByteReader(data)};
    Head head;
    ReplayInfo& info = head.info;
    info.protocol = prefix.protocol;
    info.map = in.text();
    for (std::size_t i = 0, n = in.count(8); i < n && in.ok; ++i) {
        std::string name = in.text();
        std::string fingerprint = in.text();
        info.mods.push_back({std::move(name), std::move(fingerprint)});
    }
    info.player = in.text();
    info.date = in.text();
    info.length = in.f64();
    info.tick_rate = in.u32();
    const ByteView picture = in.blob(kMaxPicture);
    info.picture.assign(picture.begin(), picture.end());
    for (std::size_t i = 0, n = in.count(20); i < n && in.ok; ++i) {
        ReplayBookmark b;
        b.time = in.f64();
        b.tick = in.u64();
        b.text = in.text();
        info.bookmarks.push_back(std::move(b));
    }
    for (std::size_t i = 0, n = in.count(4); i < n && in.ok; ++i) {
        const ByteView w = in.blob(kMaxHead);
        head.welcomes.emplace_back(w.begin(), w.end());
    }
    const std::size_t chunks = in.count(41);
    if (chunks > kMaxChunks) {
        return make_error("replay has too many chunks");
    }
    std::size_t total = 0;
    double previous = 0;
    for (std::size_t i = 0; i < chunks && in.ok; ++i) {
        IndexEntry e;
        e.chunk.start = in.f64();
        e.chunk.end = in.f64();
        e.chunk.first_tick = in.u64();
        e.chunk.welcome = in.u32();
        e.chunk.restart = in.u8() != 0;
        e.packed = in.u32();
        e.raw = in.u32();
        e.crc = in.u32();
        if (e.chunk.start < previous || e.chunk.end < e.chunk.start || e.chunk.welcome >= head.welcomes.size() ||
            e.raw > kMaxChunk || e.raw > static_cast<std::size_t>(e.packed) * kMaxRatio + 64) {
            return make_error("replay chunk index is damaged");
        }
        previous = e.chunk.start;
        total += e.packed;
        head.index.push_back(std::move(e));
    }
    if (!in.ok || !in.reader.at_end() || head.index.empty() || info.length < 0) {
        return make_error("replay head is damaged");
    }
    if (total != file_size - kPrefix - data.size()) {
        return make_error("replay is cut short or damaged");
    }
    return head;
}

std::filesystem::path utf8_path(const std::string& path) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(path.data()), path.size()));
}

bool read_bytes(std::ifstream& file, Bytes& out, std::size_t size) {
    out.resize(size);
    if (size == 0) {
        return true;
    }
    file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    return static_cast<bool>(file);
}

// Opens `path` and gives its size.
Result<std::size_t> open_file(const std::string& path, std::ifstream& file) {
    const auto name = utf8_path(path);
    std::error_code error;
    const auto size = std::filesystem::file_size(name, error);
    if (error || size > kMaxFile) {
        return make_error("cannot read " + path);
    }
    file.open(name, std::ios::binary);
    if (!file) {
        return make_error("cannot open " + path);
    }
    return static_cast<std::size_t>(size);
}

} // namespace

// --- Chunks ---------------------------------------------------------------------

ReplayChunkData::ReplayChunkData(Packed packed) : packed_(std::move(packed)), size_(packed_.bytes.size()) {}
ReplayChunkData::ReplayChunkData(std::function<Content()> build, std::size_t estimate)
    : build_(std::move(build)), size_(estimate) {}

const ReplayChunkData::Packed& ReplayChunkData::packed() {
    std::call_once(once_, [this] {
        if (!build_) {
            return;
        }
        const Content content = build_();
        build_ = nullptr;
        Bytes raw;
        put_blob(raw, content.full);
        put_u32(raw, static_cast<std::uint32_t>(content.messages.size()));
        for (const Message& m : content.messages) {
            put_u32(raw, m.time_us);
            put_blob(raw, *m.data);
        }
        uLongf length = compressBound(static_cast<uLong>(raw.size()));
        Bytes packed(length);
        // On failure the chunk stays empty, which reading reports.
        if (raw.size() <= kMaxChunk &&
            compress2(packed.data(), &length, raw.data(), static_cast<uLong>(raw.size()), 3) == Z_OK) {
            packed.resize(length);
            packed.shrink_to_fit();
            packed_ = {std::move(packed), static_cast<std::uint32_t>(raw.size())};
        }
        size_.store(packed_.bytes.size());
    });
    return packed_;
}

Result<ReplayChunkData::Content> ReplayChunkData::content() {
    const Packed& p = packed();
    if (p.bytes.empty() || p.raw_size == 0 || p.raw_size > kMaxChunk ||
        p.raw_size > p.bytes.size() * kMaxRatio + 64) {
        return make_error("corrupt replay chunk");
    }
    Bytes raw(p.raw_size);
    uLongf length = static_cast<uLongf>(raw.size());
    if (uncompress(raw.data(), &length, p.bytes.data(), static_cast<uLong>(p.bytes.size())) != Z_OK ||
        length != p.raw_size) {
        return make_error("corrupt replay chunk");
    }
    static const auto state_type = static_cast<std::uint8_t>(ServerMessage{State{}}.index());
    const auto is_state = [](ByteView v) { return !v.empty() && v[0] == state_type; };
    In in{ByteReader(raw)};
    Content out;
    const ByteView full = in.blob();
    if (!in.ok || !is_state(full)) {
        return make_error("corrupt replay chunk");
    }
    out.full.assign(full.begin(), full.end());
    std::uint32_t previous = 0;
    for (std::size_t i = 0, n = in.count(8); i < n; ++i) {
        const std::uint32_t time = in.u32();
        const ByteView data = in.blob();
        if (!in.ok || time < previous || !is_state(data)) {
            return make_error("corrupt replay chunk");
        }
        previous = time;
        out.messages.push_back({time, std::make_shared<const Bytes>(data.begin(), data.end())});
    }
    if (!in.ok || !in.reader.at_end()) {
        return make_error("corrupt replay chunk");
    }
    return out;
}

// --- Files ----------------------------------------------------------------------

Result<void> write_replay(const std::string& path, const Replay& replay) {
    const ReplayInfo& info = replay.info;
    if (replay.chunks.empty() || replay.chunks.size() > kMaxChunks || info.picture.size() > kMaxPicture) {
        return make_error("replay cannot be written");
    }
    Bytes head;
    put_text(head, info.map);
    put_u32(head, static_cast<std::uint32_t>(info.mods.size()));
    for (const ReplayMod& m : info.mods) {
        put_text(head, m.name);
        put_text(head, m.fingerprint);
    }
    put_text(head, info.player);
    put_text(head, info.date);
    put_f64(head, info.length);
    put_u32(head, info.tick_rate);
    put_blob(head, info.picture);
    put_u32(head, static_cast<std::uint32_t>(info.bookmarks.size()));
    for (const ReplayBookmark& b : info.bookmarks) {
        put_f64(head, b.time);
        put_u64(head, b.tick);
        put_text(head, b.text);
    }
    put_u32(head, static_cast<std::uint32_t>(replay.welcomes.size()));
    for (const Bytes& w : replay.welcomes) {
        put_blob(head, w);
    }
    put_u32(head, static_cast<std::uint32_t>(replay.chunks.size()));
    std::size_t total = 0;
    for (const ReplayChunk& c : replay.chunks) {
        if (!c.data || c.data->packed().bytes.empty()) {
            return make_error("replay chunk cannot be compressed");
        }
        const ReplayChunkData::Packed& p = c.data->packed();
        put_f64(head, c.start);
        put_f64(head, c.end);
        put_u64(head, c.first_tick);
        put_u32(head, c.welcome);
        put_u8(head, c.restart ? 1 : 0);
        put_u32(head, static_cast<std::uint32_t>(p.bytes.size()));
        put_u32(head, p.raw_size);
        put_u32(head, checksum(p.bytes));
        total += p.bytes.size();
    }
    if (head.size() > kMaxHead || total > kMaxFile - kPrefix - head.size()) {
        return make_error("replay is too large");
    }
    Bytes prefix(kMagic.begin(), kMagic.end());
    put_u32(prefix, kReplayFormat);
    put_u32(prefix, info.protocol);
    put_u32(prefix, static_cast<std::uint32_t>(head.size()));
    put_u32(prefix, checksum(head));

    const auto name = utf8_path(path);
    const auto temporary = utf8_path(path + ".tmp");
    std::error_code error;
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        const auto put = [&file](const Bytes& bytes) {
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        };
        put(prefix);
        put(head);
        for (const ReplayChunk& c : replay.chunks) {
            put(c.data->packed().bytes);
        }
        file.close();
        if (!file) {
            std::filesystem::remove(temporary, error);
            return make_error("cannot write " + path);
        }
    }
    std::filesystem::rename(temporary, name, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return make_error("cannot write " + path);
    }
    return {};
}

Result<Replay> parse_replay(ByteView file) {
    if (file.size() > kMaxFile) {
        return make_error("replay is too large");
    }
    const auto prefix = read_prefix(file, file.size());
    if (!prefix) {
        return prefix.error();
    }
    if (prefix->protocol != kProtocolVersion) {
        return make_error("replay of another version of the game (protocol " + std::to_string(prefix->protocol) +
                          ")");
    }
    auto head = read_head(file.subspan(kPrefix, prefix->head_size), *prefix, file.size());
    if (!head) {
        return head.error();
    }
    for (const Bytes& w : head->welcomes) {
        const auto message = decode_server(w);
        if (!message || !std::holds_alternative<Welcome>(*message)) {
            return make_error("replay welcome is damaged");
        }
    }
    Replay out;
    out.info = std::move(head->info);
    out.welcomes = std::move(head->welcomes);
    std::size_t at = kPrefix + prefix->head_size;
    for (IndexEntry& e : head->index) {
        const ByteView packed = file.subspan(at, e.packed);
        at += e.packed;
        if (checksum(packed) != e.crc) {
            return make_error("replay chunk is damaged");
        }
        e.chunk.data = std::make_shared<ReplayChunkData>(
            ReplayChunkData::Packed{Bytes(packed.begin(), packed.end()), e.raw});
        out.chunks.push_back(std::move(e.chunk));
    }
    return out;
}

Result<Replay> load_replay(const std::string& path) {
    std::ifstream file;
    const auto size = open_file(path, file);
    if (!size) {
        return size.error();
    }
    Bytes bytes;
    if (!read_bytes(file, bytes, *size)) {
        return make_error("cannot read " + path);
    }
    return parse_replay(bytes);
}

Result<ReplayInfo> read_replay_info(const std::string& path) {
    std::ifstream file;
    const auto size = open_file(path, file);
    if (!size) {
        return size.error();
    }
    Bytes start;
    if (!read_bytes(file, start, std::min(*size, kPrefix))) {
        return make_error("cannot read " + path);
    }
    const auto prefix = read_prefix(start, *size);
    if (!prefix) {
        return prefix.error();
    }
    Bytes data;
    if (!read_bytes(file, data, prefix->head_size)) {
        return make_error("cannot read " + path);
    }
    auto head = read_head(data, *prefix, *size);
    if (!head) {
        return head.error();
    }
    return std::move(head->info);
}

} // namespace oe::net
