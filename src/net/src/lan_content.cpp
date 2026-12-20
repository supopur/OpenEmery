#include "oe/net/lan.hpp"

#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <boost/asio/post.hpp>
#include <boost/asio/thread_pool.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <future>

namespace oe::net {
namespace {
// Work on the temporary buffer only. A script editor can change line endings
// or insert blank lines without changing what the server runs. Keep other
// bytes (including spaces in strings) and line-sensitive sources intact.
void normalize_script(Bytes& bytes) {
    if (bytes.empty())
        return;
    const std::string_view source(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (source.find('\0') != source.npos || source.find("__LINE__") != source.npos ||
        source.find("\\\n") != source.npos || source.find("\\\r") != source.npos ||
        source.find("R\"(") != source.npos)
        return;

    std::size_t written = 0;
    for (std::size_t start = 0; start < source.size();) {
        const auto end = source.find('\n', start);
        auto line = source.substr(start, end - start);
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        if (line.find_first_not_of(" \t") != line.npos) {
            for (const char c : line)
                bytes[written++] = static_cast<std::uint8_t>(c);
            if (end != source.npos)
                bytes[written++] = '\n';
        }
        if (end == source.npos)
            break;
        start = end + 1;
    }
    bytes.resize(written);
}
} // namespace

Result<LanGame> lan_game(const vfs::Vfs& vfs, std::string_view map,
                         const std::function<bool(std::size_t, std::size_t)>& progress) {
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!hash || !EVP_DigestInit_ex(hash.get(), EVP_sha256(), nullptr)) {
        return make_error("could not initialize content check");
    }
    const auto number = [&](std::uint64_t n) {
        std::array<unsigned char, 8> bytes{};
        for (auto& b : bytes) {
            b = static_cast<unsigned char>(n);
            n >>= 8;
        }
        return EVP_DigestUpdate(hash.get(), bytes.data(), bytes.size());
    };
    std::vector<std::vector<std::string>> layers(vfs.mount_count());
    std::size_t total = 0, checked = 0;
    for (std::size_t i = 0; i < vfs.mount_count(); ++i) {
        const auto& mount = vfs.mount(i);
        auto& paths = layers[i];
        mount.for_each([&](const std::string& path) {
            auto key = vfs::fold_case(vfs::normalize(path));
            // An install can have many GB of personal captures at the root of Data.
            // Keep numbered textures in subfolders and every asset supplied by a mod.
            const bool capture = key.size() > 4 && key.ends_with(".tga") &&
                                 key.find_first_not_of("0123456789") == key.size() - 4;
            if (key.starts_with(".git/") || key.starts_with("save/") ||
                (i == 0 && (capture || key == "updatenotify" || key == "ui/desktop.xml"))) {
                return;
            }
            paths.push_back(std::move(key));
        });
        std::sort(paths.begin(), paths.end());
        total += paths.size();
    }

    // Overlap small file opens and reads, but always feed the digest in the same
    // order. Bound queued payloads to 12 MiB. The pool joins before layers die.
    std::optional<boost::asio::thread_pool> readers;
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const auto& mount = vfs.mount(i);
        const auto& paths = layers[i];
        if (!number(paths.size())) {
            return make_error("could not check mount");
        }
        const auto* dir = dynamic_cast<const vfs::DirectoryMount*>(&mount);
        std::array<std::future<Result<Bytes>>, 12> ahead;
        const auto queue = [&](std::size_t index) {
            const auto& key = paths[index];
            std::packaged_task<Result<Bytes>()> read([dir, &key] { return dir->read_limited(key, 1 << 20); });
            ahead[index % ahead.size()] = read.get_future();
            boost::asio::post(*readers, [task = std::move(read)]() mutable { task(); });
        };
        if (dir && paths.size() >= ahead.size()) {
            if (!readers)
                readers.emplace(4);
            for (std::size_t j = 0; j < ahead.size(); ++j)
                queue(j);
        }
        for (std::size_t j = 0; j < paths.size(); ++j) {
            if (progress && !progress(checked, total))
                return make_error("File check cancelled");
            const auto& key = paths[j];
            auto& pending = ahead[j % ahead.size()];
            auto bytes = pending.valid() ? pending.get() : mount.read_raw(key);
            if (dir && j + ahead.size() < paths.size())
                queue(j + ahead.size());
            if (!bytes && dir && paths.size() >= ahead.size())
                bytes = mount.read_raw(key); // large file or a real read error
            if (!bytes) {
                return bytes.error();
            }
            if (key.starts_with("scripts/") && key.ends_with(".script"))
                normalize_script(*bytes);
            if (!number(key.size()) || !EVP_DigestUpdate(hash.get(), key.data(), key.size()) ||
                !number(bytes->size()) || !EVP_DigestUpdate(hash.get(), bytes->data(), bytes->size())) {
                return make_error("could not check " + key);
            }
            ++checked;
        }
    }
    if (progress && !progress(checked, total))
        return make_error("File check cancelled");
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    if (!EVP_DigestFinal_ex(hash.get(), digest.data(), &length)) {
        return make_error("could not finish content check");
    }
    const auto path = vfs::parse(map);
    const auto key = (path.device == "base" ? "base:" : "") + vfs::fold_case(path.path);
    return LanGame{key, std::string(reinterpret_cast<const char*>(digest.data()), length)};
}

} // namespace oe::net
