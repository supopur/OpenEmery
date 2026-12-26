#include "oe/vfs/vfs.hpp"

#include "oe/core/archive_names.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <system_error>

namespace oe::vfs {
namespace {

Result<Bytes> read_file(const std::filesystem::path& p, std::size_t max_bytes) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) {
        return make_error("cannot open " + p.string());
    }
    const auto size = in.tellg();
    if (size < 0) {
        return make_error("cannot size " + p.string());
    }
    if (static_cast<std::uintmax_t>(size) > max_bytes)
        return make_error("file exceeds read limit");
    in.seekg(0, std::ios::beg);
    Bytes data(static_cast<std::size_t>(size));
    if (size > 0 && !in.read(reinterpret_cast<char*>(data.data()), size)) {
        return make_error("cannot read " + p.string());
    }
    return data;
}

Bytes read_head(const std::filesystem::path& p, std::size_t n) {
    std::ifstream in(p, std::ios::binary);
    Bytes head(n);
    in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(n));
    head.resize(static_cast<std::size_t>(in.gcount()));
    return head;
}

std::string lower_ascii(std::string_view s) { return fold_case(s); }

std::string to_utf8(const std::u8string& s) { return std::string(reinterpret_cast<const char*>(s.data()), s.size()); }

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
        return make_error("not a directory: " + root.string());
    }
    std::unique_ptr<DirectoryMount> m(new DirectoryMount(root));
    if (auto result = m->index(); !result)
        return result.error();
    return m;
}

Result<void> DirectoryMount::index() {
    std::error_code ec;
    std::vector<std::string_view> archive_names;
    for (auto it = std::filesystem::recursive_directory_iterator(
             root_, std::filesystem::directory_options::skip_permission_denied, ec);
         it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) {
            break;
        }
        if (!it->is_regular_file(ec)) { // follows links: players build mod folders with them
            continue;
        }
        const std::string filename = to_utf8(it->path().filename().u8string());
        const Bytes head = filename.starts_with("._") ? read_head(it->path(), 4) : Bytes{};
        if (is_os_metadata(filename, head)) {
            ++stats_.skipped_os_metadata;
            continue;
        }
        const std::string rel = to_utf8(std::filesystem::relative(it->path(), root_, ec).generic_u8string());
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
