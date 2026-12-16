#include "assets.hpp"

#include "oe/editor/asset_index.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <thread>

int cmd_assets(const std::vector<std::string>& args) {
    using namespace oe;
    std::vector<editor::AssetRoot> roots;
    std::filesystem::path cache;
    bool show_missing = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--missing") {
            show_missing = true;
            continue;
        }
        if (args[i] == "--cache" && i + 1 < args.size()) {
            cache = args[++i];
            continue;
        }
        std::filesystem::path folder = args[i];
        if (roots.empty() && std::filesystem::is_directory(folder / "Data")) {
            folder /= "Data";
        }
        if (!std::filesystem::is_directory(folder)) {
            std::fprintf(stderr, "no such folder: %s\n", args[i].c_str());
            return 1;
        }
        roots.push_back({folder, !roots.empty()});
    }
    if (roots.empty()) {
        std::fputs("usage: oe-tool assets [--cache <file>] [--missing] <game dir> [mod dir...]\n", stderr);
        return 2;
    }
    editor::AssetScan scan(roots, cache);
    while (!scan.done()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    const auto index = scan.take();
    if (!index) {
        return 1;
    }
    static constexpr const char* kNames[] = {"prototypes", "models", "textures", "sounds", "maps"};
    std::size_t counts[model::kAssetKinds][2] = {};
    std::size_t references = 0, links = 0, missing = 0, broken = 0;
    for (const auto& a : index->assets()) {
        ++counts[static_cast<std::size_t>(a.kind)][a.mod ? 1 : 0];
        references += a.references.size();
        links += a.uses.size();
        missing += a.missing.size();
        broken += a.broken;
    }
    std::printf("%-11s %8s %8s\n", "", "base", "mod");
    for (std::size_t k = 0; k < model::kAssetKinds; ++k) {
        std::printf("%-11s %8zu %8zu\n", kNames[k], counts[k][0], counts[k][1]);
    }
    std::printf("assets %zu, references %zu, links %zu, missing %zu, unreadable files %zu\n", index->size(),
                references, links, missing, broken);
    std::printf("listed in %.2f s, all read in %.2f s\n", scan.list_seconds(), scan.total_seconds());
    for (const auto& a : index->assets()) {
        if (a.broken) {
            std::printf("unreadable: %s %s: %s\n", a.mod ? "mod" : "base", a.path.c_str(), a.problem.c_str());
        }
    }
    std::vector<std::uint32_t> found;
    const auto from = std::chrono::steady_clock::now();
    index->search("fire", editor::kAllAssetKinds, editor::AssetFrom::All, found);
    std::printf("search \"fire\": %zu in %.2f ms\n", found.size(),
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
    if (show_missing) {
        std::map<std::string, std::size_t> names;
        for (const auto& a : index->assets()) {
            for (const auto r : a.missing) {
                ++names[std::string(kNames[static_cast<std::size_t>(a.kind)]) + ": " + a.references[r]];
            }
        }
        std::vector<std::pair<std::size_t, std::string>> common;
        for (const auto& [name, count] : names) {
            common.emplace_back(count, name);
        }
        std::sort(common.rbegin(), common.rend());
        std::printf("%zu different missing references; the most common:\n", common.size());
        for (std::size_t i = 0; i < common.size() && i < 60; ++i) {
            std::printf("%6zu  %s\n", common[i].first, common[i].second.c_str());
        }
    }
    return 0;
}
