#include "oe/codec/legacy/e4mod.hpp"

#include "oe/core/text.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>

namespace oe::codec::legacy {
namespace {

constexpr std::array<std::uint8_t, 4> kMagic = {'E', '4', 'M', 'P'};
constexpr std::size_t kHeaderSize = 9; // 4-byte magic + 5-byte header fields
constexpr std::uint32_t kMaxStringLen = 1024u * 1024u;
constexpr std::uint32_t kMaxEntries = 1000000u;

std::uint32_t get_u32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

Result<std::uint32_t> read_u32(std::istream& in) {
    std::uint8_t buf[4]{};
    in.read(reinterpret_cast<char*>(buf), 4);
    if (in.gcount() != 4) {
        return make_error("unexpected end of stream reading u32");
    }
    return get_u32(buf);
}

Result<std::string> read_lstr(std::istream& in) {
    auto len = read_u32(in);
    if (!len) {
        return make_error(len.error().message);
    }
    if (*len == 0 || *len > kMaxStringLen) {
        return make_error("invalid string length " + std::to_string(*len));
    }
    std::string raw(*len, '\0');
    in.read(raw.data(), static_cast<std::streamsize>(*len));
    if (static_cast<std::uint32_t>(in.gcount()) != *len) {
        return make_error("unexpected end of stream reading string");
    }
    if (raw.back() != '\0') {
        return make_error("string is not NUL-terminated");
    }
    raw.pop_back();
    return text::windows1252_to_utf8(raw);
}

// Counts one stored path against the limits: a long directory name repeats in every path below it.
Result<void> count_path(std::size_t length, std::size_t& path_bytes) {
    if (length > kMaxE4modPath) {
        return make_error("path too long in archive");
    }
    path_bytes += length;
    if (path_bytes > kMaxE4modPathBytes) {
        return make_error("too many path bytes in archive");
    }
    return {};
}

Result<void> read_dir_node(std::istream& in, const std::string& prefix, bool is_root, E4modPackage& pkg,
                           std::size_t depth, std::size_t& path_bytes) {
    if (depth > 128) {
        return make_error("directory tree exceeds maximum depth");
    }
    auto dir_name = read_lstr(in);
    if (!dir_name) {
        return make_error(dir_name.error().message);
    }
    std::string cur;
    if (is_root) {
        pkg.mod_name = *dir_name;
    } else {
        cur = prefix + *dir_name;
        if (auto counted = count_path(cur.size(), path_bytes); !counted) {
            return counted;
        }
        pkg.dirs.push_back(cur);
        cur.push_back('/');
    }

    auto num_subdirs = read_u32(in);
    if (!num_subdirs) {
        return make_error(num_subdirs.error().message);
    }
    if (*num_subdirs > kMaxEntries) {
        return make_error("too many subdirectories");
    }
    for (std::uint32_t i = 0; i < *num_subdirs; ++i) {
        auto sub = read_lstr(in);
        if (!sub) {
            return make_error(sub.error().message);
        }
    }

    auto num_files = read_u32(in);
    if (!num_files) {
        return make_error(num_files.error().message);
    }
    if (*num_files > kMaxEntries || pkg.files.size() + *num_files > kMaxEntries) {
        return make_error("too many files in archive");
    }
    for (std::uint32_t i = 0; i < *num_files; ++i) {
        auto fname = read_lstr(in);
        if (!fname) {
            return make_error(fname.error().message);
        }
        auto offset = read_u32(in);
        if (!offset) {
            return make_error(offset.error().message);
        }
        auto size = read_u32(in);
        if (!size) {
            return make_error(size.error().message);
        }
        if (auto counted = count_path(cur.size() + fname->size(), path_bytes); !counted) {
            return counted;
        }
        pkg.files.push_back(E4modFileEntry{
            .path = cur + *fname,
            .offset = *offset,
            .size = *size,
        });
    }

    for (std::uint32_t i = 0; i < *num_subdirs; ++i) {
        auto r = read_dir_node(in, cur, false, pkg, depth + 1, path_bytes);
        if (!r) {
            return r;
        }
    }
    return {};
}

Result<Bytes> inflate_chunk(ByteView compressed, std::uint32_t expected_size) {
    if (compressed.size() == expected_size && expected_size > 0 && compressed[0] != 0x78) {
        return Bytes(compressed.begin(), compressed.end());
    }
    Bytes out(expected_size);
    std::uint8_t dummy = 0;
    z_stream zs{};
    if (inflateInit(&zs) != Z_OK) {
        return make_error("zlib init failed");
    }
    zs.next_in = const_cast<Bytef*>(compressed.data());
    zs.avail_in = static_cast<uInt>(std::min<std::size_t>(compressed.size(), std::numeric_limits<uInt>::max()));
    zs.next_out = out.empty() ? &dummy : out.data();
    zs.avail_out = out.empty() ? 1u : static_cast<uInt>(out.size());

    int rc = Z_OK;
    while (rc == Z_OK) {
        rc = inflate(&zs, Z_FINISH);
        if (rc == Z_STREAM_END) {
            break;
        }
        if (rc == Z_OK && zs.avail_out == 0) {
            break;
        }
        if (rc != Z_OK) {
            const std::string msg = zs.msg ? zs.msg : "zlib error";
            inflateEnd(&zs);
            return make_error("corrupt e4mod chunk: " + msg);
        }
    }
    const std::size_t actual = zs.total_out;
    inflateEnd(&zs);
    if (actual != expected_size) {
        return make_error("decompressed chunk size mismatch: expected " + std::to_string(expected_size) +
                          ", got " + std::to_string(actual));
    }
    return out;
}

// CON, NUL, COM1 and the like open a device on Windows, with any extension.
bool is_device_name(std::string_view seg) noexcept {
    std::string_view stem = seg.substr(0, seg.find('.'));
    while (!stem.empty() && stem.back() == ' ') {
        stem.remove_suffix(1);
    }
    if (stem.size() < 3 || stem.size() > 4) {
        return false;
    }
    std::array<char, 3> name{};
    for (std::size_t i = 0; i < name.size(); ++i) {
        name[i] = static_cast<char>(stem[i] >= 'A' && stem[i] <= 'Z' ? stem[i] - 'A' + 'a' : stem[i]);
    }
    const std::string_view base(name.data(), name.size());
    if (stem.size() == 3) {
        return base == "con" || base == "prn" || base == "aux" || base == "nul";
    }
    return (base == "com" || base == "lpt") && stem[3] >= '1' && stem[3] <= '9';
}

bool is_safe_segment(std::string_view seg) noexcept {
    if (seg.empty() || seg == "." || seg == ".." || is_device_name(seg)) {
        return false;
    }
    for (const char c : seg) {
        if (c == '/' || c == '\\' || c == '\0' || c == ':') {
            return false;
        }
    }
    return true;
}

Result<std::filesystem::path> safe_relative_path(std::string_view rel) {
    if (rel.empty()) {
        return make_error("empty archive path");
    }
    std::filesystem::path out;
    std::size_t start = 0;
    while (start <= rel.size()) {
        const std::size_t slash = rel.find('/', start);
        const std::string_view seg =
            (slash == std::string_view::npos) ? rel.substr(start) : rel.substr(start, slash - start);
        if (!is_safe_segment(seg)) {
            return make_error("unsafe path in archive: " + std::string(rel));
        }
        out /= std::filesystem::path(std::u8string(seg.begin(), seg.end()));
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    return out;
}

} // namespace

Result<E4modPackage> read_e4mod_index(std::istream& in) {
    in.seekg(0, std::ios::beg);
    if (!in) {
        return make_error("cannot seek e4mod stream");
    }
    std::uint8_t header[kHeaderSize]{};
    in.read(reinterpret_cast<char*>(header), kHeaderSize);
    if (in.gcount() != static_cast<std::streamsize>(kHeaderSize)) {
        return make_error("truncated e4mod header");
    }
    if (!std::equal(kMagic.begin(), kMagic.end(), header)) {
        return make_error("not an E4MP archive");
    }

    E4modPackage pkg;
    std::size_t path_bytes = 0;
    auto r = read_dir_node(in, "", true, pkg, 0, path_bytes);
    if (!r) {
        return make_error(r.error().message);
    }
    return pkg;
}

Result<E4modPackage> read_e4mod_index(ByteView data) {
    std::string buf(reinterpret_cast<const char*>(data.data()), data.size());
    std::istringstream ss(std::move(buf), std::ios::binary);
    return read_e4mod_index(ss);
}

Result<Bytes> read_e4mod_file(std::istream& in, const E4modFileEntry& entry) {
    in.clear();
    in.seekg(static_cast<std::streamoff>(entry.offset), std::ios::beg);
    if (!in) {
        return make_error("cannot seek to entry " + entry.path);
    }

    Bytes out;
    out.reserve(std::min(entry.size, kMaxE4modChunk)); // grows with what is really there
    std::uint64_t total = 0;
    Bytes cbuf;

    while (true) {
        auto csize = read_u32(in);
        if (!csize) {
            return make_error(entry.path + ": " + csize.error().message);
        }
        auto c_usize = read_u32(in);
        if (!c_usize) {
            return make_error(entry.path + ": " + c_usize.error().message);
        }
        if (*csize > kMaxE4modChunk || *c_usize > kMaxE4modChunk) {
            return make_error(entry.path + ": chunk too large (" + std::to_string(std::max(*csize, *c_usize)) + ")");
        }
        if (total + *c_usize > entry.size) {
            return make_error(entry.path + ": chunks exceed the declared size " + std::to_string(entry.size));
        }
        if (entry.size > 0 && *c_usize == 0) {
            return make_error(entry.path + ": zero-sized chunk before end of file");
        }
        cbuf.resize(*csize);
        if (*csize > 0) {
            in.read(reinterpret_cast<char*>(cbuf.data()), static_cast<std::streamsize>(*csize));
            if (static_cast<std::uint32_t>(in.gcount()) != *csize) {
                return make_error(entry.path + ": truncated chunk data");
            }
        }
        auto dec = inflate_chunk(cbuf, *c_usize);
        if (!dec) {
            return make_error(entry.path + ": " + dec.error().message);
        }
        out.insert(out.end(), dec->begin(), dec->end());
        total += *c_usize;
        if (entry.size == 0 || total >= entry.size) {
            break;
        }
    }

    if (total != entry.size) {
        return make_error(entry.path + ": decompressed size " + std::to_string(total) + " != declared " +
                          std::to_string(entry.size));
    }
    return out;
}

Result<Bytes> read_e4mod_file(ByteView data, const E4modFileEntry& entry) {
    std::string buf(reinterpret_cast<const char*>(data.data()), data.size());
    std::istringstream ss(std::move(buf), std::ios::binary);
    return read_e4mod_file(ss, entry);
}

Result<E4modExtractStats> extract_e4mod(const std::filesystem::path& archive_path,
                                        const std::filesystem::path& out_dir,
                                        const E4modExtractOptions& options) {
    std::ifstream in(archive_path, std::ios::binary);
    if (!in) {
        const std::u8string name = archive_path.u8string();
        return make_error("cannot open archive: " +
                          std::string(reinterpret_cast<const char*>(name.data()), name.size()));
    }
    auto pkg = read_e4mod_index(in);
    if (!pkg) {
        return make_error(pkg.error().message);
    }

    std::filesystem::path root = out_dir;
    if (options.create_mod_subdir) {
        if (!is_safe_segment(pkg->mod_name)) {
            return make_error("unsafe mod name in archive: " + pkg->mod_name);
        }
        root /= std::filesystem::path(std::u8string(pkg->mod_name.begin(), pkg->mod_name.end()));
    }

    // Everything the index asks for is checked before anything is written.
    std::uint64_t declared = 0;
    for (const auto& entry : pkg->files) {
        if (auto rel = safe_relative_path(entry.path); !rel) {
            return make_error(rel.error().message);
        }
        declared += entry.size;
    }
    for (const std::string& d : pkg->dirs) {
        if (auto rel = safe_relative_path(d); !rel) {
            return make_error(rel.error().message);
        }
    }
    if (declared > options.max_total_bytes) {
        return make_error("archive unpacks to " + std::to_string(declared) + " bytes, over the limit of " +
                          std::to_string(options.max_total_bytes));
    }

    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
        return make_error("cannot create output directory: " + ec.message());
    }

    E4modExtractStats stats;
    stats.mod_name = pkg->mod_name;

    for (const std::string& d : pkg->dirs) {
        auto rel = safe_relative_path(d);
        if (!rel) {
            return make_error(rel.error().message);
        }
        if (std::filesystem::create_directories(root / *rel, ec)) {
            ++stats.dirs_created;
        }
        if (ec) {
            return make_error("cannot create directory " + d + ": " + ec.message());
        }
    }

    for (const auto& entry : pkg->files) {
        auto rel = safe_relative_path(entry.path);
        if (!rel) {
            return make_error(rel.error().message);
        }
        const std::filesystem::path dst = root / *rel;
        if (!options.overwrite && std::filesystem::exists(dst, ec)) {
            continue;
        }
        std::filesystem::create_directories(dst.parent_path(), ec);
        if (ec) {
            return make_error("cannot create parent directory for " + entry.path + ": " + ec.message());
        }
        auto data = read_e4mod_file(in, entry);
        if (!data) {
            return make_error(data.error().message);
        }
        std::ofstream out(dst, std::ios::binary | std::ios::trunc);
        if (!out) {
            return make_error("cannot create output file: " + entry.path);
        }
        if (!data->empty()) {
            out.write(reinterpret_cast<const char*>(data->data()), static_cast<std::streamsize>(data->size()));
            if (!out) {
                return make_error("cannot write output file: " + entry.path);
            }
        }
        ++stats.files_written;
        stats.bytes_written += data->size();
    }

    return stats;
}

Result<E4modInstall> install_e4mod(const std::filesystem::path& archive_path,
                                   const std::filesystem::path& mods_folder) {
    namespace fs = std::filesystem;
    const fs::path staging = mods_folder / ".installing";
    std::error_code ec;
    fs::remove_all(staging, ec); // what an interrupted install left
    E4modExtractOptions options;
    auto stats = extract_e4mod(archive_path, staging, options);
    if (!stats) {
        fs::remove_all(staging, ec);
        return make_error(stats.error().message);
    }
    // extract_e4mod has checked that the name is one safe segment; a leading dot would hide the mod.
    const std::string& name = stats->mod_name;
    if (name.starts_with('.')) {
        fs::remove_all(staging, ec);
        return make_error("unsafe mod name in archive: " + name);
    }
    const fs::path part{std::u8string(name.begin(), name.end())};
    E4modInstall out{name, mods_folder / part, {}};
    const auto fail = [&](const std::string& what, const std::error_code& why) {
        std::error_code ignored;
        fs::remove_all(staging, ignored);
        return make_error(what + ": " + why.message());
    };
    if (fs::exists(out.folder, ec)) {
        const fs::path keep = mods_folder / ".previous" / part;
        fs::remove_all(keep, ec);
        fs::create_directories(keep.parent_path(), ec);
        if (ec) return fail("cannot keep the installed copy", ec);
        fs::rename(out.folder, keep, ec);
        if (ec) return fail("cannot replace the installed copy", ec);
        out.previous = keep;
    }
    fs::rename(staging / part, out.folder, ec);
    if (ec) {
        const std::error_code why = ec;
        if (!out.previous.empty()) fs::rename(out.previous, out.folder, ec);
        return fail("cannot move the mod into place", why);
    }
    fs::remove_all(staging, ec);
    return out;
}

} // namespace oe::codec::legacy
