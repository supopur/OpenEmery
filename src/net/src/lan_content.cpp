#include "oe/net/lan.hpp"

#include "oe/vfs/container.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace oe::net {
namespace {

constexpr std::size_t kSha256Bytes = 32;

bool hash_u64(EVP_MD_CTX* ctx, std::uint64_t n) {
    std::array<unsigned char, 8> bytes{};
    for (auto& b : bytes) {
        b = static_cast<unsigned char>(n);
        n >>= 8;
    }
    return EVP_DigestUpdate(ctx, bytes.data(), bytes.size()) == 1;
}

// Normalize plain text (XML, TOML, XML prototypes) so Windows, macOS and Linux
// produce the same digest regardless of BOM, CRLF/CR/LF or blank-line differences.
// Binary files (including binary .e4p and UTF-16) contain NUL bytes and stay untouched.
void normalize_text(Bytes& bytes) {
    if (bytes.empty())
        return;
    std::size_t start = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF)
        start = 3;
    const std::string_view text(reinterpret_cast<const char*>(bytes.data() + start), bytes.size() - start);
    if (text.find('\0') != text.npos)
        return;

    // Not in place: a last line without a line end makes the result one byte longer.
    Bytes out;
    out.reserve(bytes.size() + 1);
    for (std::size_t i = 0; i < text.size();) {
        const auto end = text.find_first_of("\r\n", i);
        auto line = text.substr(i, end == text.npos ? text.npos : end - i);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
            line.remove_suffix(1);
        if (line.find_first_not_of(" \t") != line.npos) {
            for (const char c : line)
                out.push_back(static_cast<std::uint8_t>(c));
            out.push_back('\n');
        }
        if (end == text.npos)
            break;
        i = end + 1;
        if (text[end] == '\r' && i < text.size() && text[i] == '\n')
            ++i;
    }
    bytes = std::move(out);
}

// Only files that actually affect gameplay alignment between host and guest:
// prototypes, unit definitions, gameplay specs and crew tables.
// Textures, audio, video, models, UI, localization (Lang/), scripts (server-only),
// saves, tools and OS junk are intentionally excluded.
bool is_gameplay_file(std::string_view key) {
    if (key.starts_with("prototypes/") && key.ends_with(".e4p"))
        return true;
    if (key.starts_with("units/") && (key == "units/unit.xml" || key.ends_with("/unit.xml")))
        return true;
    if (key == "strings/command_childs.xml")
        return true;
    if (key.starts_with("specs/") && key.ends_with(".xml")) {
        const auto name = key.substr(6);
        if (name.find('/') != name.npos)
            return false;
        return name == "materials.xml" || name == "terrain.xml" || name == "campaign.xml" ||
               name == "vehicles.xml" || name.starts_with("freeplay") || name.starts_with("fp_params_");
    }
    return false;
}

bool is_native_map_gameplay_file(std::string_view rel) {
    if (rel == "minimap.png" || rel.starts_with("floor/"))
        return false;
    return rel == "cells.png" || rel.ends_with(".toml") || rel.ends_with("/height.png");
}

void add_selected_map(const vfs::Vfs& vfs, const vfs::ParsedPath& parsed,
                      std::map<std::string, const vfs::Mount*>& effective) {
    auto stem = vfs::fold_case(parsed.path);
    if (stem.empty() || stem == "flat" || vfs.mount_count() == 0)
        return;
    for (const std::string_view suffix : {".oemap", "/map.toml", ".e4m"}) {
        if (stem.ends_with(suffix)) {
            stem.resize(stem.size() - suffix.size());
            break;
        }
    }
    const std::array<std::string, 3> candidates{stem + ".oemap", stem + "/map.toml", stem + ".e4m"};
    const auto* mount = vfs.find_mount(candidates, parsed.device == "base");
    if (!mount)
        return;
    if (mount->find(candidates[0])) {
        effective[candidates[0]] = mount;
        return;
    }
    if (mount->find(candidates[1])) {
        const std::string prefix = stem + "/";
        mount->for_each([&](const std::string& path) {
            auto key = vfs::fold_case(vfs::normalize(path));
            if (key.size() <= prefix.size() || !key.starts_with(prefix))
                return;
            if (is_native_map_gameplay_file(std::string_view(key).substr(prefix.size())))
                effective[std::move(key)] = mount;
        });
        return;
    }
    if (mount->find(candidates[2])) {
        effective[candidates[2]] = mount;
    }
}

} // namespace

Result<vfs::ContentHash> content_digest(std::string_view key, Bytes data) {
    if (vfs::is_container(data)) {
        if (auto unwrapped = vfs::unwrap_container(data))
            data = std::move(*unwrapped);
    }
    if (key.ends_with(".xml") || key.ends_with(".toml") || key.ends_with(".e4p"))
        normalize_text(data);

    // One context per thread: the game check digests thousands of files.
    thread_local const std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> ctx(EVP_MD_CTX_new(),
                                                                                   EVP_MD_CTX_free);
    vfs::ContentHash digest{};
    unsigned int len = 0;
    if (!ctx || !EVP_DigestInit_ex(ctx.get(), EVP_sha256(), nullptr) || !hash_u64(ctx.get(), key.size()) ||
        !EVP_DigestUpdate(ctx.get(), key.data(), key.size()) || !hash_u64(ctx.get(), data.size()) ||
        !EVP_DigestUpdate(ctx.get(), data.data(), data.size()) ||
        !EVP_DigestFinal_ex(ctx.get(), digest.data(), &len) || len != kSha256Bytes) {
        return make_error("could not check " + std::string(key));
    }
    return digest;
}

bool is_gameplay_content(std::string_view key) {
    if (is_gameplay_file(key))
        return true;
    if (!key.starts_with("maps/") || key.find("/floor/") != key.npos || key.ends_with("/minimap.png"))
        return false;
    return key.ends_with(".e4m") || key.ends_with(".oemap") || key.ends_with(".toml") ||
           key.ends_with("/cells.png") || key.ends_with("/height.png");
}

Result<LanGame> lan_game(const vfs::Vfs& vfs, std::string_view map,
                         const std::function<bool(std::size_t, std::size_t)>& progress) {
    // Collect effective (top-most mount wins) gameplay files only.
    std::map<std::string, const vfs::Mount*> effective;
    for (std::size_t i = 0; i < vfs.mount_count(); ++i) {
        const auto& mount = vfs.mount(i);
        mount.for_each([&](const std::string& path) {
            auto key = vfs::fold_case(vfs::normalize(path));
            if (is_gameplay_file(key))
                effective[std::move(key)] = &mount;
        });
    }
    const auto parsed = vfs::parse(map);
    add_selected_map(vfs, parsed, effective);

    std::vector<std::pair<std::string, const vfs::Mount*>> entries;
    entries.reserve(effective.size());
    for (auto& [key, mount] : effective)
        entries.emplace_back(std::move(key), mount);

    const std::size_t total = entries.size();
    if (progress && !progress(0, total))
        return make_error("File check cancelled");

    // Hash every file in parallel across all CPU cores (parallel I/O, container
    // decompression, text normalization and SHA-256), then combine the sorted
    // per-file digests deterministically.
    std::vector<vfs::ContentHash> digests(total);
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> done{0};
    std::atomic<bool> stop{false};
    std::mutex error_mutex;
    std::string error_message;

    const auto set_error = [&](std::string msg) {
        std::lock_guard lock(error_mutex);
        if (error_message.empty())
            error_message = std::move(msg);
        stop.store(true, std::memory_order_relaxed);
    };

    const std::size_t hw = std::max<std::size_t>(4, std::thread::hardware_concurrency());
    const std::size_t worker_count = total == 0 ? 0 : std::min<std::size_t>(total, hw);
    std::atomic<std::size_t> active{worker_count};

    auto worker_fn = [&] {
        for (;;) {
            if (stop.load(std::memory_order_relaxed))
                break;
            const std::size_t idx = next.fetch_add(1, std::memory_order_relaxed);
            if (idx >= total)
                break;
            const auto& [key, mount] = entries[idx];
            // A baked mod carries the digest. An edited pack could lie, but so could an edited
            // client: this finds mismatches, it is not anti-cheat.
            const auto* pack = dynamic_cast<const vfs::PackMount*>(mount);
            const auto* info = pack ? pack->info(key) : nullptr;
            if (info && info->hash != vfs::ContentHash{}) {
                digests[idx] = info->hash;
            } else {
                auto bytes = mount->read_raw(key);
                if (!bytes) {
                    set_error(bytes.error().message);
                    break;
                }
                const auto digest = content_digest(key, std::move(*bytes));
                if (!digest) {
                    set_error(digest.error().message);
                    break;
                }
                digests[idx] = *digest;
            }
            done.fetch_add(1, std::memory_order_relaxed);
        }
        active.fetch_sub(1, std::memory_order_release);
    };

    std::vector<std::jthread> pool;
    pool.reserve(worker_count);
    for (std::size_t w = 0; w < worker_count; ++w)
        pool.emplace_back(worker_fn);

    while (active.load(std::memory_order_acquire) > 0) {
        if (progress && !progress(done.load(std::memory_order_relaxed), total)) {
            stop.store(true, std::memory_order_relaxed);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    pool.clear(); // join all workers before reading error_message / digests

    if (!error_message.empty())
        return make_error(error_message);
    if (stop.load(std::memory_order_relaxed))
        return make_error("File check cancelled");
    if (progress && !progress(total, total))
        return make_error("File check cancelled");

    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> root(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!root || !EVP_DigestInit_ex(root.get(), EVP_sha256(), nullptr) || !hash_u64(root.get(), total)) {
        return make_error("could not finish content check");
    }
    for (const auto& d : digests) {
        if (!EVP_DigestUpdate(root.get(), d.data(), d.size()))
            return make_error("could not finish content check");
    }
    std::array<unsigned char, EVP_MAX_MD_SIZE> final_digest{};
    unsigned int length = 0;
    if (!EVP_DigestFinal_ex(root.get(), final_digest.data(), &length)) {
        return make_error("could not finish content check");
    }
    const auto key = (parsed.device == "base" ? "base:" : "") + vfs::fold_case(parsed.path);
    return LanGame{key, std::string(reinterpret_cast<const char*>(final_digest.data()), length)};
}

} // namespace oe::net
