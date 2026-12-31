#include "oe/materials/import.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/exr.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/core/text.hpp"
#include "oe/materials/convert.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <set>
#include <system_error>

namespace oe::materials {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxEntries = 4096;
constexpr std::uint64_t kMaxEntry = std::uint64_t{1} << 30;
constexpr std::uint64_t kMaxTotal = std::uint64_t{4} << 30;

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool one_of(std::string_view value, std::initializer_list<std::string_view> list) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

std::string_view base_of(std::string_view path) {
    const auto at = path.find_last_of("/\\");
    return at == std::string_view::npos ? path : path.substr(at + 1);
}

// Lower case, without the dot; empty without one.
std::string extension(std::string_view path) {
    const std::string_view name = base_of(path);
    const auto dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string() : lower(name.substr(dot + 1));
}

std::string_view without_extension(std::string_view name) {
    const auto dot = name.find_last_of('.');
    return dot == std::string_view::npos ? name : name.substr(0, dot);
}

std::string utf8_text(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// --- zip -----------------------------------------------------------------------------------------

std::uint64_t little(ByteView data, std::uint64_t at, int bytes) {
    std::uint64_t out = 0;
    for (int i = 0; i < bytes; ++i) {
        out |= std::uint64_t{data[static_cast<std::size_t>(at) + static_cast<std::size_t>(i)]} << (8 * i);
    }
    return out;
}

// Whether `count` bytes from `at` lie inside `size`.
bool fits(std::uint64_t at, std::uint64_t count, std::uint64_t size) { return at <= size && count <= size - at; }

struct Directory {
    std::uint64_t offset = 0, size = 0, entries = 0;
};

Result<Directory> find_directory(ByteView data) {
    constexpr std::size_t kEnd = 22;
    if (data.size() < kEnd) return make_error("not a zip archive");
    const std::size_t lowest = data.size() > kEnd + 0xffff ? data.size() - kEnd - 0xffff : 0;
    for (std::size_t at = data.size() - kEnd + 1; at-- > lowest;) {
        if (little(data, at, 4) != 0x06054b50 || !fits(at + kEnd, little(data, at + 20, 2), data.size())) {
            continue;
        }
        Directory out{little(data, at + 16, 4), little(data, at + 12, 4), little(data, at + 10, 2)};
        if (at >= 20 && little(data, at - 20, 4) == 0x07064b50) { // zip64
            const std::uint64_t end = little(data, at - 12, 8);
            if (!fits(end, 56, data.size()) || little(data, end, 4) != 0x06064b50) {
                return make_error("damaged zip64 archive");
            }
            out = {little(data, end + 48, 8), little(data, end + 40, 8), little(data, end + 32, 8)};
        } else if (little(data, at + 4, 2) != 0 || little(data, at + 6, 2) != 0) {
            return make_error("a zip split over several files cannot be read");
        }
        if (!fits(out.offset, out.size, data.size())) return make_error("damaged zip archive");
        return out;
    }
    return make_error("not a zip archive");
}

// A name that stays inside the folder it is unpacked to, on every system.
bool safe_name(std::string_view name) {
    if (name.empty() || name.front() == '/') return false;
    for (const char c : name) {
        // ':' is a drive letter or a stream of NTFS.
        if (static_cast<unsigned char>(c) < 0x20 || c == ':') return false;
    }
    for (std::size_t at = 0; at < name.size();) {
        const auto end = std::min(name.find('/', at), name.size());
        const std::string_view part = name.substr(at, end - at);
        // "..", and what Windows trims to it ("..  ").
        if (!part.empty() && part.find_first_not_of(". ") == std::string_view::npos) return false;
        at = end + 1;
    }
    return true;
}

Result<Bytes> inflate_raw(ByteView packed, std::uint64_t size) {
    z_stream zs{};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return make_error("zlib could not start");
    zs.next_in = const_cast<Bytef*>(packed.data());
    zs.avail_in = static_cast<uInt>(packed.size());
    Bytes out;
    // The size in the header is only a claim: the buffer grows with what really comes out.
    out.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(size, std::uint64_t{packed.size()} * 4 + 65536)));
    std::vector<std::uint8_t> chunk(65536);
    int code = Z_OK;
    while (code == Z_OK) {
        zs.next_out = chunk.data();
        zs.avail_out = static_cast<uInt>(chunk.size());
        code = inflate(&zs, Z_NO_FLUSH);
        const std::size_t got = chunk.size() - zs.avail_out;
        if (got > size - out.size()) {
            code = Z_DATA_ERROR;
            break;
        }
        out.insert(out.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(got));
    }
    inflateEnd(&zs);
    if (code != Z_STREAM_END || out.size() != size) return make_error("damaged compressed data");
    return out;
}

// --- names ---------------------------------------------------------------------------------------

enum class Kind : std::uint8_t {
    None, Color, NormalGl, Normal, NormalDx, Rough, Gloss, Height, Occlusion, Metal, Arm, Rma, Opacity, Emission,
    Specular
};
constexpr std::size_t kKinds = 15;

bool resolution_or_format(std::string_view token) {
    return one_of(token, {"1k", "2k", "4k", "8k", "16k", "jpg", "jpeg", "png", "exr"});
}

// Lower-case words of a name without its extension: split on everything that is no letter or digit, and
// where a small letter is followed by a capital one. Sizes and formats are left out.
std::vector<std::string> tokens_of(std::string_view name) {
    std::vector<std::string> out;
    std::string word;
    const auto flush = [&] {
        if (!word.empty() && !resolution_or_format(lower(word))) out.push_back(lower(word));
        word.clear();
    };
    char before = 0;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || u >= 0x80;
        if (!letter || (c >= 'A' && c <= 'Z' && before >= 'a' && before <= 'z')) flush();
        if (letter) word += c;
        before = c;
    }
    flush();
    return out;
}

struct Tag {
    Kind kind = Kind::None;
    std::size_t start = 0; // the first of its words
};

Kind single(std::string_view t) {
    if (one_of(t, {"diff", "diffuse", "albedo", "basecolor", "col", "color", "colour"})) return Kind::Color;
    if (t == "normalgl") return Kind::NormalGl;
    if (t == "normaldx") return Kind::NormalDx;
    if (one_of(t, {"normal", "nor", "nrm", "norm"})) return Kind::Normal;
    if (one_of(t, {"rough", "roughness", "rgh"})) return Kind::Rough;
    if (one_of(t, {"gloss", "glossiness", "smoothness"})) return Kind::Gloss;
    if (one_of(t, {"disp", "displacement", "height", "bump"})) return Kind::Height;
    if (one_of(t, {"ao", "occlusion", "ambientocclusion"})) return Kind::Occlusion;
    if (one_of(t, {"metal", "metallic", "metalness", "met"})) return Kind::Metal;
    if (one_of(t, {"arm", "orm"})) return Kind::Arm;
    if (t == "rma") return Kind::Rma;
    if (one_of(t, {"opacity", "alpha", "mask", "transparency"})) return Kind::Opacity;
    if (one_of(t, {"emit", "emission", "emissive"})) return Kind::Emission;
    if (one_of(t, {"spec", "specular"})) return Kind::Specular;
    return Kind::None;
}

// The map word nearest the end wins.
Tag tag_of(const std::vector<std::string>& words) {
    for (std::size_t i = words.size(); i-- > 0;) {
        const std::string& t = words[i];
        if (i > 0) {
            const std::string& p = words[i - 1];
            const bool normal = one_of(p, {"nor", "normal", "nrm", "norm"});
            if (normal && one_of(t, {"gl", "opengl"})) return {Kind::NormalGl, i - 1};
            if (normal && one_of(t, {"dx", "directx"})) return {Kind::NormalDx, i - 1};
            if (p == "base" && one_of(t, {"color", "colour"})) return {Kind::Color, i - 1};
            if (p == "ambient" && t == "occlusion") return {Kind::Occlusion, i - 1};
        }
        if (const Kind kind = single(t); kind != Kind::None) return {kind, i};
    }
    return {Kind::None, words.size()};
}

std::string join(const std::vector<std::string>& words, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count && i < words.size(); ++i) out += (out.empty() ? "" : "_") + words[i];
    return out;
}

// What the pictures of one material have in common.
std::string stem_key(std::string_view file) {
    const auto words = tokens_of(without_extension(base_of(file)));
    return join(words, tag_of(words).start);
}

// Pictures of the material itself (a sphere, a thumbnail) and the junk macOS puts into zips.
bool is_preview(std::string_view path) {
    const std::string name = lower(path);
    if (base_of(name).starts_with("._")) return true;
    for (std::size_t at = 0; at < name.size();) {
        const auto end = std::min(name.find('/', at), name.size());
        const std::string_view part = std::string_view(name).substr(at, end - at);
        if (end < name.size() &&
            one_of(part, {"__macosx", "preview", "previews", "thumbnails", "thumbs", "spheres"})) {
            return true;
        }
        at = end + 1;
    }
    const auto words = tokens_of(without_extension(base_of(path)));
    return tag_of(words).kind == Kind::None && std::any_of(words.begin(), words.end(), [](const auto& w) {
               return one_of(w, {"preview", "thumb", "thumbnail", "sphere", "spheres"});
           });
}

std::string material_name_of(std::string_view source) {
    std::string name(base_of(source));
    if (is_picture(name)) {
        const auto words = tokens_of(without_extension(name));
        const Tag tag = tag_of(words);
        // "metal" is as often what the thing is made of.
        if (tag.kind != Kind::None && tag.kind != Kind::Metal && tag.start > 0) name = join(words, tag.start);
    }
    while (is_picture(name) || one_of(extension(name), {"zip", "blend"})) {
        name = std::string(without_extension(name));
    }
    std::string out;
    for (const char c : lower(name)) {
        const bool keep = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (keep) {
            out += c;
        } else if (!out.empty() && out.back() != '_') {
            out += '_';
        }
    }
    const auto trim = [&] {
        while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    };
    for (;;) {
        trim();
        const auto at = out.find_last_of("_-");
        if (at == std::string::npos || !resolution_or_format(std::string_view(out).substr(at + 1))) break;
        out.resize(at);
    }
    while (!out.empty() && (out.front() == '_' || out.front() == '-')) out.erase(out.begin());
    if (out.size() > 64) out.resize(64);
    trim();
    if (one_of(out, {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "lpt1", "lpt2", "lpt3"})) {
        out += "_material";
    }
    return out.empty() ? "material" : out;
}

// A file name every system takes, and that a packed map's ":r" cannot be confused with.
std::string clean_file_name(std::string_view path) {
    std::string out(base_of(path));
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
            c = '_';
        }
    }
    return out.empty() ? "picture" : out;
}

// --- which of several files ----------------------------------------------------------------------

std::uint64_t pixels_of(ByteView data) {
    if (codec::image::is_dds(data)) {
        return data.size() < 20 ? 0 : little(data, 12, 4) * little(data, 16, 4);
    }
    const auto size = codec::image::is_exr(data) ? codec::image::exr_size(data) : codec::image::image_size(data);
    return size ? std::uint64_t{size->width} * size->height : 0;
}

// Heights and normals want every step of the source; the rest the lossless 8-bit file.
int format_rank(const NamedFile& file, bool fine) {
    const std::string ext = extension(file.name);
    const ByteView data(file.data);
    const bool deep = ext == "png" && data.size() > 24 && data[0] == 0x89 && data[24] == 16;
    if (ext == "png") return fine ? (deep ? 6 : 4) : 5;
    if (ext == "exr") return fine ? 5 : 0;
    if (ext == "tga" || ext == "bmp") return 3;
    if (ext == "dds") return 1;
    return 2; // JPEG
}

struct Heights {
    float middle; // half of the picture is lower
    float spread; // between the lowest and the highest tenth
};

std::optional<Heights> heights_of(ByteView data) {
    const auto image = read_picture(data, false, 512);
    if (!image || !image->valid() || image->rgba.empty()) return std::nullopt;
    std::array<std::size_t, 256> counts{};
    for (std::size_t i = 0; i < image->rgba.size(); i += 4) ++counts[image->rgba[i]];
    const auto below = [&](double share) { // the value that so much of the picture is lower than
        const double wanted = share * static_cast<double>(image->rgba.size() / 4);
        std::size_t seen = 0;
        for (std::size_t v = 0; v < counts.size(); ++v) {
            seen += counts[v];
            if (static_cast<double>(seen) > wanted) return static_cast<float>(v) / 255.0f;
        }
        return 1.0f;
    };
    return Heights{std::round(below(0.5) * 1000.0f) / 1000.0f, below(0.9) - below(0.1)};
}

// --- reading from disk ---------------------------------------------------------------------------

Result<Bytes> read_disk(const fs::path& path, std::uint64_t limit) {
    std::error_code ec;
    const std::uintmax_t size = fs::file_size(path, ec);
    if (ec) return make_error("cannot open " + utf8_text(path));
    if (size > limit) return make_error(utf8_text(path) + " is too large");
    std::ifstream in(path, std::ios::binary);
    Bytes data(static_cast<std::size_t>(size));
    if (!in || (size && !in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)))) {
        return make_error("cannot read " + utf8_text(path));
    }
    return data;
}

// The pictures of `folder` (and of its subfolders, one deep), by path relative to it, sorted.
Result<std::vector<std::pair<std::string, fs::path>>> list_pictures(const fs::path& folder, bool subfolders) {
    std::vector<std::pair<std::string, fs::path>> out;
    std::error_code ec;
    fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code file_error;
        if (it->is_directory(file_error)) {
            if (!subfolders || it.depth() >= 1) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(file_error)) continue;
        std::string name = utf8_text(it->path().lexically_relative(folder));
        if (!is_picture(name)) continue;
        if (out.size() == kMaxEntries) return make_error("more than 4096 pictures in the folder");
        out.emplace_back(std::move(name), it->path());
    }
    if (ec) return make_error(utf8_text(folder) + ": " + ec.message());
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

Result<std::vector<NamedFile>> read_listed(const std::vector<std::pair<std::string, fs::path>>& list) {
    std::vector<NamedFile> out;
    std::uint64_t total = 0;
    for (const auto& [name, path] : list) {
        auto data = read_disk(path, std::min(kMaxEntry, kMaxTotal - total));
        if (!data) return data.error();
        total += data->size();
        out.push_back({name, std::move(*data)});
    }
    return out;
}

} // namespace

Result<std::vector<NamedFile>> read_zip(ByteView data, bool (*wanted)(std::string_view name)) {
    const auto directory = find_directory(data);
    if (!directory) return directory.error();
    if (directory->entries > kMaxEntries) return make_error("more than 4096 files in the zip");

    std::vector<NamedFile> out;
    std::set<std::string> names;
    std::uint64_t at = directory->offset, total = 0;
    const std::uint64_t end = directory->offset + directory->size;
    for (std::uint64_t n = 0; n < directory->entries; ++n) {
        if (!fits(at, 46, end) || little(data, at, 4) != 0x02014b50) return make_error("damaged zip directory");
        const std::uint64_t made_by = little(data, at + 4, 2), flags = little(data, at + 8, 2);
        const std::uint64_t method = little(data, at + 10, 2), crc = little(data, at + 16, 4);
        std::uint64_t packed = little(data, at + 20, 4), size = little(data, at + 24, 4);
        const std::uint64_t name_size = little(data, at + 28, 2), extra_size = little(data, at + 30, 2);
        const std::uint64_t comment_size = little(data, at + 32, 2), attributes = little(data, at + 38, 4);
        std::uint64_t local = little(data, at + 42, 4);
        if (!fits(at + 46, name_size + extra_size + comment_size, end)) return make_error("damaged zip directory");

        std::string name(reinterpret_cast<const char*>(data.data() + at + 46), static_cast<std::size_t>(name_size));
        if (!text::is_valid_utf8(name)) {
            if (flags & 0x800) return make_error("a name in the zip is not UTF-8");
            name = text::windows1252_to_utf8(name);
        }
        std::replace(name.begin(), name.end(), '\\', '/');
        if (!safe_name(name)) return make_error("the zip has a file that would be written outside its folder: " + name);

        // zip64: the fields that do not fit are in an extra field, in this order.
        const std::uint64_t extra_end = at + 46 + name_size + extra_size;
        for (std::uint64_t x = at + 46 + name_size; fits(x, 4, extra_end);) {
            const std::uint64_t id = little(data, x, 2), length = little(data, x + 2, 2);
            if (!fits(x + 4, length, extra_end)) break;
            if (id == 1) {
                std::uint64_t field = x + 4;
                const std::uint64_t field_end = x + 4 + length;
                for (std::uint64_t* value : {&size, &packed, &local}) {
                    if (*value == 0xffffffff && fits(field, 8, field_end)) {
                        *value = little(data, field, 8);
                        field += 8;
                    }
                }
                break;
            }
            x += 4 + length;
        }
        at += 46 + name_size + extra_size + comment_size;

        if (flags & 1) return make_error("the zip is encrypted");
        if ((made_by >> 8) == 3 && ((attributes >> 16) & 0xf000) == 0xa000) {
            return make_error("the zip has a link: " + name);
        }
        if (name.back() == '/' || (wanted && !wanted(name))) continue;
        if (method != 0 && method != 8) return make_error(name + ": packed in a way that cannot be read");
        if (size > kMaxEntry || packed > kMaxEntry + (kMaxEntry >> 8) || size > kMaxTotal - total) {
            return make_error(name + ": too large to unpack");
        }
        if (!names.insert(lower(name)).second) continue;

        if (!fits(local, 30, data.size()) || little(data, local, 4) != 0x04034b50) {
            return make_error(name + ": damaged zip entry");
        }
        const std::uint64_t start = local + 30 + little(data, local + 26, 2) + little(data, local + 28, 2);
        if (!fits(start, packed, data.size())) return make_error(name + ": the zip is cut short");
        const ByteView bytes = data.subspan(static_cast<std::size_t>(start), static_cast<std::size_t>(packed));
        Bytes unpacked;
        if (method == 0) {
            if (packed != size) return make_error(name + ": damaged zip entry");
            unpacked.assign(bytes.begin(), bytes.end());
        } else {
            auto inflated = inflate_raw(bytes, size);
            if (!inflated) return make_error(name + ": " + inflated.error().message);
            unpacked = std::move(*inflated);
        }
        // For a null pointer zlib gives the start value, not the sum.
        const uLong sum = unpacked.empty() ? 0 : crc32(0L, unpacked.data(), static_cast<uInt>(unpacked.size()));
        if (sum != crc) return make_error(name + ": the zip is damaged (checksum)");
        total += size;
        out.push_back({std::move(name), std::move(unpacked)});
    }
    return out;
}

bool is_picture(std::string_view name) {
    return one_of(extension(name), {"png", "jpg", "jpeg", "tga", "bmp", "dds", "exr"});
}

Result<std::vector<NamedFile>> open_source(const std::filesystem::path& path) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        const auto list = list_pictures(path, true);
        if (!list) return list.error();
        if (list->empty()) return make_error("no pictures in " + utf8_text(path));
        return read_listed(*list);
    }
    if (!fs::is_regular_file(path, ec)) return make_error("no such file: " + utf8_text(path));
    const std::string file = utf8_text(path.filename());
    if (extension(file) == "zip") {
        const auto data = read_disk(path, kMaxTotal / 2);
        if (!data) return data.error();
        return read_zip(*data, &is_picture);
    }
    if (!is_picture(file)) return make_error("not a zip, a folder or a picture: " + utf8_text(path));
    const fs::path folder = path.has_parent_path() ? path.parent_path() : fs::path(".");
    const auto beside = list_pictures(folder, false);
    if (!beside) return beside.error();
    const std::string stem = stem_key(file);
    std::vector<std::pair<std::string, fs::path>> list{{file, path}};
    for (const auto& entry : *beside) {
        if (entry.first != file && !stem.empty() && stem_key(entry.first) == stem && !is_preview(entry.first)) {
            list.push_back(entry);
        }
    }
    return read_listed(list);
}

Result<Proposal> propose(std::vector<NamedFile> files, std::string_view source_name) {
    std::sort(files.begin(), files.end(), [](const NamedFile& a, const NamedFile& b) { return a.name < b.name; });
    Proposal out;
    out.name = material_name_of(source_name);

    struct Best {
        const NamedFile* file = nullptr;
        std::uint64_t pixels = 0;
        int rank = 0;
    };
    std::array<Best, kKinds> best;
    std::vector<const NamedFile*> untagged;
    std::size_t pictures = 0;
    for (const NamedFile& file : files) {
        if (!is_picture(file.name) || is_preview(file.name)) continue;
        ++pictures;
        const Kind kind = tag_of(tokens_of(without_extension(base_of(file.name)))).kind;
        if (kind == Kind::None) {
            untagged.push_back(&file);
            continue;
        }
        if (kind == Kind::Specular) {
            out.unused.push_back(file.name);
            out.notes.push_back(std::string(base_of(file.name)) + ": specular maps are not used.");
            continue;
        }
        const bool fine = kind == Kind::Height || kind == Kind::Normal || kind == Kind::NormalGl ||
                          kind == Kind::NormalDx;
        const Best found{&file, pixels_of(file.data), format_rank(file, fine)};
        Best& slot = best[static_cast<std::size_t>(kind)];
        if (!slot.file || found.pixels > slot.pixels || (found.pixels == slot.pixels && found.rank > slot.rank)) {
            slot = found;
        }
    }
    const auto of = [&](Kind kind) -> const NamedFile* { return best[static_cast<std::size_t>(kind)].file; };

    const NamedFile* color = of(Kind::Color);
    if (!color && untagged.size() == 1) {
        color = untagged.front();
        untagged.clear();
        out.notes.push_back(std::string(base_of(color->name)) + " is used as the base colour.");
    }
    // One picture alone, "rusty_metal.png": the word says what it shows, not which map it is.
    const NamedFile* metal = of(Kind::Metal);
    if (!color && pictures == 1 && metal) {
        const auto words = tokens_of(without_extension(base_of(metal->name)));
        if (words[tag_of(words).start] == "metal") {
            color = metal;
            metal = nullptr;
            out.notes.push_back(std::string(base_of(color->name)) + " is used as the base colour.");
        }
    }
    if (!color) return make_error("no base colour picture found");
    for (const NamedFile* file : untagged) out.unused.push_back(file->name);

    std::vector<std::pair<const NamedFile*, std::string>> taken;
    std::set<std::string> used_names;
    const auto use = [&](const NamedFile* file, char channel = 0) {
        for (const auto& [from, name] : taken) {
            if (from == file) return model::MapRef{name, channel};
        }
        const std::string wanted = clean_file_name(file->name);
        std::string name = wanted;
        for (int n = 2; !used_names.insert(lower(name)).second; ++n) name = std::to_string(n) + "_" + wanted;
        taken.emplace_back(file, name);
        return model::MapRef{name, channel};
    };

    model::SurfaceMaterial& m = out.material;
    m.base_color = use(color);

    const NamedFile* normal = of(Kind::NormalGl) ? of(Kind::NormalGl) : of(Kind::Normal);
    if (!normal && of(Kind::NormalDx)) {
        normal = of(Kind::NormalDx);
        m.normal_directx = true;
        out.notes.push_back("The normal map is a DirectX one.");
    }
    if (normal) m.normal = use(normal);

    const NamedFile* arm = of(Kind::Arm);
    const NamedFile* rma = arm ? nullptr : of(Kind::Rma);
    if (const NamedFile* f = of(Kind::Rough)) {
        m.roughness = use(f);
    } else if (arm) {
        m.roughness = use(arm, 'g');
    } else if (rma) {
        m.roughness = use(rma, 'r');
    } else if (const NamedFile* gloss = of(Kind::Gloss)) {
        m.roughness = use(gloss);
        m.gloss = true;
        out.notes.push_back("Roughness comes from the gloss map, inverted.");
    }
    if (const NamedFile* f = of(Kind::Occlusion)) {
        m.occlusion = use(f);
    } else if (arm) {
        m.occlusion = use(arm, 'r');
    } else if (rma) {
        m.occlusion = use(rma, 'b');
    }
    if (metal) {
        m.metallic = use(metal);
    } else if (arm) {
        m.metallic = use(arm, 'b');
    } else if (rma) {
        m.metallic = use(rma, 'g');
    }
    if (!m.metallic.empty()) m.metallic_value = 1;
    if (const NamedFile* f = of(Kind::Opacity)) {
        m.alpha = use(f);
        m.alpha_mode = model::MaterialAlpha::Cutout;
        out.notes.push_back("The opacity map cuts holes.");
    }
    if (const NamedFile* f = of(Kind::Emission)) {
        m.emission = use(f);
        m.emission_strength = 1;
    }
    if (const NamedFile* f = of(Kind::Height)) {
        m.height = use(f);
        if (const auto heights = heights_of(f->data)) {
            m.height_level = heights->middle;
            // A map says nothing about centimetres, and most use only a part of its range. What differs should
            // be about 2.5 % of the size deep: 5 cm of 2 m of cobbles.
            const float deep = m.size_m[0] * 100 * 0.025f / std::max(heights->spread, 0.1f);
            m.height_cm = std::round(std::clamp(deep, 0.5f, m.size_m[0] * 100 * 0.08f) * 2) / 2;
            char text[128];
            std::snprintf(text, sizeof text, "Depth set to %.1f cm and height level to %.2f, by the height map.",
                          static_cast<double>(m.height_cm), static_cast<double>(m.height_level));
            out.notes.emplace_back(text);
        } else {
            out.notes.push_back("The height map could not be read.");
        }
    }

    for (const auto& [from, name] : taken) {
        // `from` points into `files`, whose data is not looked at after this.
        out.files.push_back({name, std::move(files[static_cast<std::size_t>(from - files.data())].data)});
    }
    return out;
}

} // namespace oe::materials
