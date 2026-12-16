#pragma once
// The editor's asset database (docs/editor-plan.md 0c): every asset of the base game and the open
// mod, what each one names and who names it ("where used"), and search.
//
// Listing files is quick; reading them for their references is not, so it is a second step that
// reuses what a cache file says about files that have not changed. AssetScan runs both on a
// thread of its own and hands out finished, immutable indexes.

#include "oe/core/result.hpp"
#include "oe/model/asset.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace oe::editor {

// A folder with assets. The base game comes first; a mod after it hides files of the same name.
struct AssetRoot {
    std::filesystem::path folder;
    bool mod = false;
};

struct Asset {
    std::string path; // in its root, '/' between folders, as stored
    model::AssetKind kind = model::AssetKind::Prototype;
    bool mod = false; // of the mod, not of the base game
    std::uint64_t size = 0;
    std::int64_t modified = 0;           // the file system's time, only to notice changes
    std::vector<std::string> references; // as written in the file
    bool broken = false;                 // could not be read for its references
    std::string problem;                 // why, if broken

    // Filled by AssetIndex::link().
    std::vector<std::uint32_t> uses, used_by;
    std::vector<std::uint32_t> missing; // indexes into `references` that name nothing

    // The file name without folders; for a native map, its folder's.
    std::string_view name() const;
};

// The path to read an asset by from the files its roots are mounted in: the game's own as "base:",
// so that a mod's file of the same name does not take its place.
inline std::string asset_vfs_path(const Asset& asset) {
    return asset.mod ? asset.path : "base:" + asset.path;
}

enum class AssetFrom : std::uint8_t { All, Mod, Base };
inline constexpr unsigned kAllAssetKinds = (1u << model::kAssetKinds) - 1;
inline constexpr unsigned asset_kind_bit(model::AssetKind kind) {
    return 1u << static_cast<unsigned>(kind);
}

class AssetIndex {
  public:
    // Takes assets in any order; of two with one path (without case) the later wins.
    void add(Asset asset);
    // Sorts and resolves every reference. Call after the last add; positions change.
    void link();

    const std::vector<Asset>& assets() const { return assets_; }
    std::size_t size() const { return assets_.size(); }
    // By path, without case; "mod:" or "base:" in front is allowed. size() if there is none.
    std::size_t find(std::string_view path) const;
    // What `reference` in the file of asset `from` means, or size().
    std::size_t resolve(std::size_t from, std::string_view reference) const;

    // Assets whose path has every word of `query` (without case), of the kinds in the mask. Those
    // whose name begins with the first word come first, then those with it in the name.
    void search(std::string_view query, unsigned kinds, AssetFrom from,
                std::vector<std::uint32_t>& out) const;

    // The listing and what was read from each file, for the next start.
    Result<void> save(const std::filesystem::path& file) const;
    // `linked` false: only to look files up in, without resolving their references.
    static Result<AssetIndex> load(const std::filesystem::path& file, bool linked = true);

  private:
    std::vector<Asset> assets_;       // sorted by folded path after link()
    std::vector<std::string> folded_; // parallel to assets_
    std::unordered_map<std::string, std::uint32_t> by_path_;
};

// Every asset file under the roots, without references. Folders starting with '.' are skipped.
AssetIndex list_assets(const std::vector<AssetRoot>& roots);

// Fills in the references of every asset: from `cache` for files of the same size and time, by
// reading the others on `threads` threads. `done` counts assets; `stop` ends early.
void read_asset_references(AssetIndex& index, const std::vector<AssetRoot>& roots, const AssetIndex* cache,
                           unsigned threads, std::atomic<std::size_t>& done, const std::atomic<bool>& stop);

// Lists and then reads on a thread of its own.
class AssetScan {
  public:
    // `cache`: the file to reuse and to write; empty for none.
    AssetScan(std::vector<AssetRoot> roots, std::filesystem::path cache);
    ~AssetScan();
    AssetScan(const AssetScan&) = delete;
    AssetScan& operator=(const AssetScan&) = delete;

    // A newer index than the last one taken, or null. The first has no references yet.
    std::shared_ptr<const AssetIndex> take();
    bool done() const { return done_.load(); }
    std::size_t read() const { return read_.load(); }   // assets whose references are known
    std::size_t total() const { return total_.load(); } // assets listed
    double list_seconds() const { return list_seconds_.load(); }
    double total_seconds() const { return total_seconds_.load(); }

  private:
    void run(const std::vector<AssetRoot>& roots, const std::filesystem::path& cache);
    void publish(std::shared_ptr<const AssetIndex> index);

    std::mutex mutex_;
    std::shared_ptr<const AssetIndex> ready_;
    std::atomic<bool> done_{false}, stop_{false};
    std::atomic<std::size_t> read_{0}, total_{0};
    std::atomic<double> list_seconds_{0}, total_seconds_{0};
    std::thread thread_;
};

} // namespace oe::editor
