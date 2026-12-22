#include "oe/editor/asset_folders.hpp"

#include "oe/vfs/path.hpp"

#include <algorithm>
#include <unordered_map>

namespace oe::editor {

void AssetFolders::build(const AssetIndex& index, unsigned kinds, AssetFrom from) {
    folders_.assign(1, AssetFolder{});
    std::unordered_map<std::string, std::uint32_t> by_path{{std::string(), 0}};
    const std::vector<Asset>& assets = index.assets();
    for (std::uint32_t i = 0; i < assets.size(); ++i) {
        const Asset& a = assets[i];
        if (!(kinds & asset_kind_bit(a.kind)) || (from == AssetFrom::Mod && !a.mod) ||
            (from == AssetFrom::Base && a.mod)) {
            continue;
        }
        // A native map is shown as one thing: its folder is not opened.
        std::string_view path = a.path;
        if (a.kind == model::AssetKind::Map && vfs::fold_case(path).ends_with("/map.toml")) {
            path.remove_suffix(std::string_view("/map.toml").size());
        }
        std::uint32_t at = 0;
        std::size_t start = 0;
        for (std::size_t slash = path.find('/'); slash != std::string_view::npos;
             start = slash + 1, slash = path.find('/', start)) {
            const std::string name(path.substr(start, slash - start));
            const auto [found, fresh] = by_path.try_emplace(vfs::fold_case(path.substr(0, slash)),
                                                            static_cast<std::uint32_t>(folders_.size()));
            if (fresh) {
                AssetFolder folder;
                folder.name = name;
                folder.path = at == 0 ? name : folders_[at].path + "/" + name;
                folder.parent = at;
                folders_[at].folders.push_back(found->second);
                folders_.push_back(std::move(folder));
            } else if (a.mod) {
                folders_[found->second].name = name;
            }
            at = found->second;
        }
        folders_[at].assets.push_back(i);
        for (std::uint32_t up = at;; up = folders_[up].parent) {
            ++folders_[up].total;
            folders_[up].mod |= a.mod;
            if (up == 0) {
                break;
            }
        }
    }
    for (AssetFolder& folder : folders_) {
        std::sort(folder.folders.begin(), folder.folders.end(), [this](std::uint32_t l, std::uint32_t r) {
            return vfs::fold_case(folders_[l].name) < vfs::fold_case(folders_[r].name);
        });
        std::sort(folder.assets.begin(), folder.assets.end(), [&](std::uint32_t l, std::uint32_t r) {
            return vfs::fold_case(assets[l].name()) < vfs::fold_case(assets[r].name());
        });
    }
}

std::uint32_t AssetFolders::find(std::string_view path) const {
    const std::string wanted = vfs::fold_case(path);
    std::uint32_t at = 0;
    for (bool deeper = true; deeper;) {
        deeper = false;
        for (const std::uint32_t child : folders_[at].folders) {
            const std::string here = vfs::fold_case(folders_[child].path);
            if (wanted == here || wanted.starts_with(here + "/")) {
                at = child;
                deeper = true;
                break;
            }
        }
    }
    return at;
}

} // namespace oe::editor
