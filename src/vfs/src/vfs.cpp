#include "oe/vfs/vfs.hpp"

#include "oe/core/archive_names.hpp"
#include "oe/core/parallel.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <system_error>

#if defined(_WIN32)
#include <cstdio>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#include <sys/types.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace oe::vfs {
namespace {

std::string to_utf8(const std::u8string& s) { return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }

// A large animated model can be tens of MB. Avoid value-initializing every
// byte before overwriting it, particularly costly in checked standard libraries.
// Only append initialized bytes. Small files keep the single-allocation path.
template <class Read>
Result<Bytes> read_contents(const std::filesystem::path& path, std::size_t size, Read read) {
    constexpr std::size_t block = 256 * 1024;
    Bytes data;
    if (size <= block) {
        data.resize(size);
        if (size && !read(data.data(), size)) return make_error("cannot read " + to_utf8(path.u8string()));
    } else {
        data.reserve(size);
        const auto buffer = std::make_unique_for_overwrite<std::uint8_t[]>(block);
        while (data.size() < size) {
            const auto count = std::min(block, size - data.size());
            if (!read(buffer.get(), count)) return make_error("cannot read " + to_utf8(path.u8string()));
            data.insert(data.end(), buffer.get(), buffer.get() + count);
        }
    }
    return data;
}

#if defined(_WIN32)
Result<Bytes> read_file(const std::filesystem::path& p, std::size_t max_bytes) {
    std::FILE* file = nullptr;
    file = _wfsopen(p.c_str(), L"rbN", _SH_DENYNO); // wide path: any name; N: not inherited
    if (!file) {
        return make_error("cannot open " + to_utf8(p.u8string()));
    }
    const std::unique_ptr<std::FILE, int (*)(std::FILE*)> closer(file, &std::fclose);
    std::setvbuf(file, nullptr, _IONBF, 0); // no second stdio buffer
    struct _stat64 info{};
    if (_fstat64(_fileno(file), &info) != 0 || (info.st_mode & _S_IFMT) != _S_IFREG || info.st_size < 0) {
        return make_error("cannot size " + to_utf8(p.u8string()));
    }
    if (static_cast<std::uintmax_t>(info.st_size) > max_bytes)
        return make_error("file exceeds read limit");
    return read_contents(p, static_cast<std::size_t>(info.st_size), [&](std::uint8_t* dst, std::size_t n) {
        return std::fread(dst, 1, n, file) == n;
    });
}
#else
Result<Bytes> read_file(const std::filesystem::path& p, std::size_t max_bytes) {
    struct File {
        int fd;
        ~File() {
            if (fd >= 0)
                ::close(fd);
        }
    } const file{::open(p.c_str(), O_RDONLY | O_CLOEXEC)};
    if (file.fd < 0) {
        return make_error("cannot open " + to_utf8(p.u8string()));
    }
    struct stat info{};
    if (::fstat(file.fd, &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
        return make_error("cannot size " + to_utf8(p.u8string()));
    }
    if (static_cast<std::uintmax_t>(info.st_size) > max_bytes)
        return make_error("file exceeds read limit");
    return read_contents(p, static_cast<std::size_t>(info.st_size), [&](std::uint8_t* dst, std::size_t n) {
        while (n) {
            const ssize_t got = ::read(file.fd, dst, n);
            if (got < 0 && errno == EINTR) continue;
            if (got <= 0) return false;
            dst += got;
            n -= static_cast<std::size_t>(got);
        }
        return true;
    });
}
#endif

Bytes read_head(const std::filesystem::path& p, std::size_t n) {
    std::ifstream in(p, std::ios::binary);
    Bytes head(n);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(n));
    head.resize(static_cast<std::size_t>(in.gcount()));
    return head;
}

std::string lower_ascii(std::string_view s) { return fold_case(s); }


// A regular file found by the walk.
struct Found {
    std::filesystem::path path;
    std::string rel; // from the root, UTF-8, '/' between folders
};

// A stretch of the walk, in the order a recursive_directory_iterator visits: either files already
// listed, or a folder still to be walked. Joined in order they give exactly that sequence.
struct Stretch {
    std::filesystem::path folder; // to be walked; empty: `files` is complete
    std::string prefix;           // of the folder's files, with a trailing '/'
    std::vector<Found> files;
    bool failed = false; // the walk stopped with an error after `files`
};

// Folders nearer to the root than this are listed up front, so that the work splits evenly.
constexpr int kSplitDepth = 2;

// Lists `folder` into `out`. With `split`, folders at kSplitDepth become stretches of their own.
// False: an error ended the walk.
bool walk(const std::filesystem::path& root, const std::filesystem::path& folder, const std::string& prefix,
          int depth, bool split, std::vector<Stretch>& out) {
    std::error_code ec;
    std::filesystem::directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied,
                                           ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code type_ec; // the type usually comes with the directory entry: no stat
        const bool link = it->is_symlink(type_ec);
        if (!link && it->symlink_status(type_ec).type() == std::filesystem::file_type::directory) {
            const std::string inner = prefix + to_utf8(it->path().filename().u8string()) + '/';
            if (split && depth >= kSplitDepth) {
                out.push_back({it->path(), inner, {}, false});
                out.emplace_back(); // what follows it
            } else if (!walk(root, it->path(), inner, depth + 1, split, out)) {
                return false;
            }
            continue;
        }
        if (!it->is_regular_file(type_ec)) { // follows links: players build mod folders with them
            continue;
        }
        // A linked file goes by where it points, seen from the root.
        std::string rel =
            link ? to_utf8(std::filesystem::relative(it->path(), root, type_ec).generic_u8string())
                 : prefix + to_utf8(it->path().filename().u8string());
        out.back().files.push_back({it->path(), std::move(rel)});
    }
    if (ec) {
        out.back().failed = true;
        return false;
    }
    return true;
}

} // namespace

bool is_os_metadata(std::string_view filename, ByteView head) {
    const std::string lower = lower_ascii(filename);
    if (lower == ".ds_store" || lower == "thumbs.db" || lower == "desktop.ini") {
        return true;
    }
    // Check the magic, not just the name: real game files can start with "._".
    return filename.starts_with("._") && head.size() >= 4 && head[0] == 0x00 && head[1] == 0x05 &&
           head[2] == 0x16 && head[3] == 0x07;
}

Result<std::unique_ptr<DirectoryMount>> DirectoryMount::open(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        return make_error("not a directory: " + to_utf8(root.u8string()));
    }
    std::unique_ptr<DirectoryMount> m(new DirectoryMount(root));
    if (auto result = m->index(); !result)
        return result.error();
    return m;
}

Result<void> DirectoryMount::index() {
    // Walk the folders on every core, then take the files in the order of a single recursive walk:
    // which of two names differing only by case wins must not depend on timing.
    std::vector<Stretch> stretches(1);
    walk(root_, root_, {}, 0, true, stretches);
    parallel_for(stretches.size(), [&](std::size_t i) {
        Stretch& stretch = stretches[i];
        if (stretch.folder.empty()) {
            return;
        }
        std::vector<Stretch> inner(1);
        walk(root_, stretch.folder, stretch.prefix, kSplitDepth + 1, false, inner);
        stretch.files = std::move(inner.front().files);
        stretch.failed = inner.front().failed;
    });

    std::vector<std::string_view> archive_names;
    for (const Stretch& stretch : stretches) {
        for (const Found& found : stretch.files) {
            const std::string filename = to_utf8(found.path.filename().u8string());
            const Bytes head = filename.starts_with("._") ? read_head(found.path, 4) : Bytes{};
            if (is_os_metadata(filename, head)) {
                ++stats_.skipped_os_metadata;
                continue;
            }
            const std::string& rel = found.rel;
            const auto name = normalize(rel);
            auto [pos, inserted] = files_.emplace(fold_case(name), name);
            if (inserted) {
                ++stats_.files;
                if (name != rel)
                    disk_paths_.emplace(pos->first, rel);
                if (pos->first.starts_with("models/") &&
                    std::any_of(rel.begin(), rel.end(), [](unsigned char c) { return c >= 0x80; }))
                    archive_names.push_back(pos->second);
            } else {
                // A Linux directory can contain two different files with canonically equivalent
                // names. Never silently omit one from the content check based on iteration order.
                const auto disk = disk_paths_.find(pos->first);
                const auto& original = disk == disk_paths_.end() ? pos->second : disk->second;
                if (fold_case(original) != fold_case(rel))
                    return make_error("Ambiguous normalized paths: " + original + " and " + rel);
                ++stats_.case_collisions;
            }
        }
        if (stretch.failed) {
            break; // as one walk would: nothing after an error
        }
    }
    const auto decoded = text::decode_german_archive_names(archive_names);
    std::set<std::string> keys;
    for (const auto& name : decoded) {
        const auto key = fold_case(normalize(name));
        if (files_.contains(key) || !keys.insert(key).second)
            return {}; // Never merge distinct files, even if they have identical contents.
    }
    for (std::size_t i = 0; i < decoded.size(); ++i) {
        const auto original = fold_case(archive_names[i]);
        const auto key = fold_case(normalize(decoded[i]));
        // A decomposed Mac name can need both NFC and archive repair.
        auto disk = disk_paths_.extract(original);
        disk_paths_.emplace(key, disk.empty() ? std::string(archive_names[i]) : std::move(disk.mapped()));
        files_.erase(original);
        files_.emplace(key, decoded[i]);
    }
    return {};
}

const std::string* DirectoryMount::find(std::string_view key) const {
    auto it = files_.find(key);
    return it == files_.end() ? nullptr : &it->second;
}

Result<Bytes> DirectoryMount::read_raw(std::string_view key) const {
    constexpr std::size_t kMaxRawFile = 512ULL * 1024 * 1024;
    return read_limited(key, kMaxRawFile);
}

Result<Bytes> DirectoryMount::read_limited(std::string_view key, std::size_t max_bytes) const {
    const auto disk = disk_paths_.find(key);
    const std::string* rel = disk == disk_paths_.end() ? find(key) : &disk->second;
    if (!rel) {
        return make_error("not found: " + std::string(key));
    }
    const std::u8string rel_u8(reinterpret_cast<const char8_t*>(rel->data()), rel->size());
    return read_file(root_ / std::filesystem::path(rel_u8), max_bytes);
}

void DirectoryMount::for_each(const std::function<void(const std::string&)>& fn) const {
    for (const auto& [key, rel] : files_) {
        fn(rel);
    }
}

std::string DirectoryMount::folder_name() const {
    // "mods/x/" and "mods/x" both give "x".
    std::filesystem::path p = root_.lexically_normal();
    if (!p.has_filename()) {
        p = p.parent_path();
    }
    const std::u8string name = p.filename().u8string();
    return std::string(reinterpret_cast<const char*>(name.data()), name.size());
}

void Vfs::add_mount(std::string name, std::unique_ptr<Mount> mount) {
    mounts_.push_back(Entry{std::move(name), std::move(mount)});
}

Result<std::string> Vfs::resolve_key(std::string_view virtual_path, bool* base_only) const {
    ParsedPath p = parse(virtual_path);
    // "mod:" means: the active mod stack, then the base game, i.e. the whole stack.
    // "base:" means the base game only: the first mount. The other devices of the
    // original ("lang", "local") are not mapped yet.
    if (!p.device.empty() && p.device != "mod" && p.device != "base") {
        return make_error("unsupported device '" + p.device + ":' in " + std::string(virtual_path));
    }
    *base_only = p.device == "base";
    return fold_case(p.path);
}

const Mount* Vfs::find_mount(std::span<const std::string> keys, bool base_only) const {
    for (std::size_t n = base_only && !mounts_.empty() ? 1 : mounts_.size(); n > 0; --n) {
        const auto* mount = mounts_[n - 1].mount.get();
        for (const auto& key : keys) {
            if (mount->find(key)) {
                return mount;
            }
        }
    }
    return nullptr;
}

bool Vfs::exists(std::string_view virtual_path) const {
    bool base_only = false;
    auto key = resolve_key(virtual_path, &base_only);
    if (!key) {
        return false;
    }
    const auto first = base_only && !mounts_.empty() ? std::prev(mounts_.rend()) : mounts_.rbegin();
    for (auto it = first; it != mounts_.rend(); ++it) {
        if (it->mount->find(*key)) {
            return true;
        }
    }
    return false;
}

Result<Bytes> Vfs::read_raw(std::string_view virtual_path, ReadInfo* info) const {
    bool base_only = false;
    auto key = resolve_key(virtual_path, &base_only);
    if (!key) {
        return key.error();
    }
    const auto first = base_only && !mounts_.empty() ? std::prev(mounts_.rend()) : mounts_.rbegin();
    for (auto it = first; it != mounts_.rend(); ++it) {
        if (const std::string* stored = it->mount->find(*key)) {
            if (info) {
                info->mount_name = it->name;
                info->stored_path = *stored;
            }
            return it->mount->read_raw(*key);
        }
    }
    return make_error("not found: " + std::string(virtual_path));
}

Result<Bytes> Vfs::read(std::string_view virtual_path, ReadInfo* info) const {
    ReadInfo local;
    ReadInfo* ri = info ? info : &local;
    auto raw = read_raw(virtual_path, ri);
    if (!raw) {
        return raw;
    }
    if (!is_container(*raw)) {
        ri->was_container = false;
        return raw;
    }
    ri->was_container = true;
    return unwrap_container(*raw, &ri->container);
}

std::optional<FileView> Vfs::share(std::string_view virtual_path) const {
    bool base_only = false;
    const auto key = resolve_key(virtual_path, &base_only);
    if (!key) {
        return std::nullopt;
    }
    const auto first = base_only && !mounts_.empty() ? std::prev(mounts_.rend()) : mounts_.rbegin();
    for (auto it = first; it != mounts_.rend(); ++it) {
        if (it->mount->find(*key)) {
            auto file = it->mount->share(*key);
            return file && !is_container(file->bytes) ? file : std::nullopt;
        }
    }
    return std::nullopt;
}

std::vector<LayerFile> Vfs::read_layers(std::string_view path) const {
    std::vector<LayerFile> out;
    bool base_only = false;
    const auto key = resolve_key(path, &base_only);
    if (!key) {
        return out;
    }
    for (const Entry& e : mounts_) {
        if (!e.mount->find(*key)) {
            continue;
        }
        Result<Bytes> data = e.mount->read_raw(*key);
        if (data && is_container(*data)) {
            ContainerInfo info;
            data = unwrap_container(*data, &info);
        }
        out.push_back({e.name, e.mount->folder_name(), std::move(data)});
    }
    return out;
}

std::vector<std::string> Vfs::list() const {
    std::set<std::string> seen_keys;
    std::vector<std::string> out;
    for (auto it = mounts_.rbegin(); it != mounts_.rend(); ++it) {
        it->mount->for_each([&](const std::string& rel) {
            if (seen_keys.insert(fold_case(normalize(rel))).second) {
                out.push_back(rel);
            }
        });
    }
    return out;
}

} // namespace oe::vfs
