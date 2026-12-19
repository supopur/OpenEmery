#include "oe/codec/native/baked.hpp"

#include <algorithm>
#include <zlib.h>

namespace oe::codec::native {
namespace {

constexpr std::string_view kMap = "OEMAP001", kPrototype = "OEPRO001";
constexpr std::size_t kMaxFile = 256u << 20, kMaxTotal = 1u << 30, kMaxCount = 100000;

void put(Bytes& out, std::size_t n) {
    for (unsigned i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
    }
}

struct Entry {
    std::uint32_t size;
    ByteView compressed;
};
using Index = std::map<std::string, Entry, std::less<>>;

Result<Index> index_of(ByteView bytes, std::string_view magic) {
    ByteReader in(bytes);
    const auto tag = in.bytes(magic.size());
    const auto count = in.u32();
    if (!tag || !std::equal(tag->begin(), tag->end(), magic.begin()) || !count || !*count ||
        *count > kMaxCount || bytes.size() > kMaxTotal) {
        return make_error("invalid bake header or unsupported version");
    }
    Index index;
    std::size_t total = 0, end = 0;
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto length = in.u32();
        if (!length || *length > 1024) {
            return make_error("bad bake entry name length");
        }
        const auto name = in.bytes(*length);
        const auto size = in.u32(), offset = in.u32(), stored = in.u32();
        if (!name || !size || !*size || *size > kMaxFile || (total += *size) > kMaxTotal ||
            !offset || !stored || !*stored || *offset > bytes.size() || *stored > bytes.size() - *offset ||
            (i && *offset != end)) {
            return make_error("bad bake entry bounds");
        }
        const std::string path(name->begin(), name->end());
        if ((magic == kMap ? !is_map_file(path) : path != "prototype") ||
            (!index.empty() && index.rbegin()->first >= path)) {
            return make_error("bad bake entry path or order");
        }
        index.emplace(path, Entry{*size, bytes.subspan(*offset, *stored)});
        end = *offset + *stored;
    }
    if (end != bytes.size() || index.begin()->second.compressed.data() != bytes.data() + in.position()) {
        return make_error("bad bake directory");
    }
    return index;
}

Result<Bytes> expand(const Entry& entry) {
    Bytes out(entry.size);
    uLongf length = entry.size;
    uLong stored = static_cast<uLong>(entry.compressed.size());
    if (uncompress2(out.data(), &length, entry.compressed.data(), &stored) != Z_OK ||
        length != entry.size || stored != entry.compressed.size()) {
        return make_error("corrupt compressed data");
    }
    return out;
}

Result<Bytes> pack(const FileSet& files, std::string_view magic, ByteView previous, std::size_t* reused) {
    if (files.empty() || files.size() > kMaxCount) {
        return make_error("invalid number of bake inputs");
    }
    const auto cache = index_of(previous, magic);
    std::size_t header = magic.size() + 4, total = 0;
    for (const auto& [path, data] : files) {
        if (path.size() > 1024 || data.empty() || data.size() > kMaxFile ||
            (total += data.size()) > kMaxTotal || (magic == kMap && !is_map_file(path))) {
            return make_error("invalid bake input: " + path);
        }
        header += path.size() + 16;
    }
    Bytes out(magic.begin(), magic.end()), payload;
    put(out, files.size());
    for (const auto& [path, data] : files) {
        const auto start = payload.size();
        if (cache) {
            const auto it = cache->find(path);
            if (it != cache->end() && it->second.size == data.size()) {
                const auto old = expand(it->second);
                if (old && *old == data) {
                    const auto block = it->second.compressed;
                    payload.insert(payload.end(), block.begin(), block.end());
                    if (reused) {
                        ++*reused;
                    }
                }
            }
        }
        if (payload.size() == start) {
            const auto length = static_cast<uLong>(data.size());
            uLongf capacity = compressBound(length);
            payload.resize(start + capacity);
            if (compress2(payload.data() + start, &capacity, data.data(), length, Z_BEST_SPEED) != Z_OK) {
                return make_error("cannot compress " + path);
            }
            payload.resize(start + capacity);
        }
        if (header + payload.size() > kMaxTotal) {
            return make_error("bake exceeds size limit");
        }
        put(out, path.size());
        out.insert(out.end(), path.begin(), path.end());
        put(out, data.size());
        put(out, header + start);
        put(out, payload.size() - start);
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

} // namespace

Result<Bytes> bake_map(const FileSet& files, ByteView previous, std::size_t* reused,
                       NativeMap* decoded) {
    auto map = read_map(files);
    if (!map) {
        return map.error();
    }
    if (decoded) {
        *decoded = std::move(*map);
    }
    return pack(files, kMap, previous, reused);
}

Result<NativeMap> read_baked_map(ByteView bytes) {
    auto index = index_of(bytes, kMap);
    if (!index) {
        return index.error();
    }
    FileSet files;
    for (const auto& [path, entry] : *index) {
        auto file = expand(entry);
        if (!file) {
            return make_error(path + ": " + file.error().message);
        }
        files.emplace(path, std::move(*file));
    }
    return read_map(files);
}

Result<Bytes> bake_prototype(const model::PrototypeDefinition& resolved, ByteView previous,
                             std::size_t* reused) {
    auto flat = resolved;
    flat.extends.clear();
    const auto text = write_prototype(flat);
    return pack({{"prototype", Bytes(text.begin(), text.end())}}, kPrototype, previous, reused);
}

Result<Table> read_baked_prototype(ByteView bytes) {
    auto index = index_of(bytes, kPrototype);
    if (!index) {
        return index.error();
    }
    auto data = expand(index->begin()->second);
    if (!data) {
        return data.error();
    }
    auto table = parse_prototype(std::string_view(reinterpret_cast<const char*>(data->data()), data->size()));
    if (table && !prototype_extends(*table).empty()) {
        return make_error("unresolved baked prototype");
    }
    return table;
}

std::string baked_prototype_path(std::string_view path) {
    if (path.ends_with(".oeproto")) {
        return std::string(path);
    }
    auto file = native_prototype_path(path);
    file.resize(file.size() - 5);
    return file;
}

} // namespace oe::codec::native
