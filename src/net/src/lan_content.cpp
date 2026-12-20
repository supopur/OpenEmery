#include "oe/net/lan.hpp"

#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <openssl/evp.h>

#include <algorithm>
#include <array>

namespace oe::net {

Result<LanGame> lan_game(const vfs::Vfs& vfs, std::string_view map) {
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
    for (std::size_t i = 0; i < vfs.mount_count(); ++i) {
        const auto& mount = vfs.mount(i);
        std::vector<std::string> paths;
        mount.for_each([&](const std::string& path) {
            auto key = vfs::fold_case(vfs::normalize(path));
            // An install can have many GB of personal captures at the root of Data.
            // Keep numbered textures in subfolders and every asset supplied by a mod.
            const bool capture = key.size() > 4 && key.ends_with(".tga") &&
                                 key.find_first_not_of("0123456789") == key.size() - 4;
            if (key.starts_with(".git/") || key.starts_with("save/") ||
                (i == 0 && (capture || key == "updatenotify"))) {
                return;
            }
            paths.push_back(std::move(key));
        });
        std::sort(paths.begin(), paths.end());
        if (!number(paths.size())) {
            return make_error("could not check mount");
        }
        for (const auto& key : paths) {
            auto bytes = mount.read_raw(key);
            if (!bytes) {
                return bytes.error();
            }
            if (!number(key.size()) || !EVP_DigestUpdate(hash.get(), key.data(), key.size()) ||
                !number(bytes->size()) || !EVP_DigestUpdate(hash.get(), bytes->data(), bytes->size())) {
                return make_error("could not check " + key);
            }
        }
    }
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
