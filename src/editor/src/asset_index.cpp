#include "oe/editor/asset_index.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/editor/serialize.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <numeric>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace oe::editor {
namespace {

constexpr std::string_view kMagic = "OEASSET2";

std::string key_of(std::string_view path) {
    return vfs::fold_case(vfs::parse(path).path);
}

} // namespace

std::string_view Asset::name() const {
    std::string_view p = path;
    if (kind == model::AssetKind::Map && is_native_map(p)) {
        p = p.substr(0, p.find_last_of('/')); // a native map is called by its folder
    }
    const auto slash = p.find_last_of('/');
    return slash == std::string_view::npos ? p : p.substr(slash + 1);
}

void AssetIndex::add(Asset asset) {
    std::string key = key_of(asset.path);
    const auto [at, added] = by_path_.emplace(key, static_cast<std::uint32_t>(assets_.size()));
    if (added) {
        assets_.push_back(std::move(asset));
        folded_.push_back(std::move(key));
    } else {
        assets_[at->second] = std::move(asset);
    }
}

void AssetIndex::link() {
    std::vector<std::uint32_t> order(assets_.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(),
              [this](std::uint32_t a, std::uint32_t b) { return folded_[a] < folded_[b]; });
    std::vector<Asset> assets;
    std::vector<std::string> folded;
    assets.reserve(order.size());
    folded.reserve(order.size());
    for (const std::uint32_t i : order) {
        by_path_[folded_[i]] = static_cast<std::uint32_t>(assets.size());
        assets.push_back(std::move(assets_[i]));
        folded.push_back(std::move(folded_[i]));
    }
    assets_ = std::move(assets);
    folded_ = std::move(folded);

    for (auto& a : assets_) {
        a.uses.clear();
        a.used_by.clear();
        a.missing.clear();
    }
    for (std::uint32_t i = 0; i < assets_.size(); ++i) {
        Asset& a = assets_[i];
        for (std::uint32_t r = 0; r < a.references.size(); ++r) {
            const std::size_t to = resolve(i, a.references[r]);
            if (to == assets_.size()) {
                a.missing.push_back(r);
            } else if (to != i && std::find(a.uses.begin(), a.uses.end(), to) == a.uses.end()) {
                a.uses.push_back(static_cast<std::uint32_t>(to));
                assets_[to].used_by.push_back(i);
            }
        }
    }
}

std::size_t AssetIndex::find(std::string_view path) const {
    const auto it = by_path_.find(key_of(path));
    return it == by_path_.end() ? assets_.size() : it->second;
}

std::size_t AssetIndex::resolve(std::size_t from, std::string_view reference) const {
    for (const auto& candidate : codec::legacy::reference_candidates(assets_[from].path, reference)) {
        const std::size_t found = find(candidate);
        if (found != assets_.size()) {
            return found;
        }
        // A prototype that has only its native file is still referred to as ".e4p".
        if (candidate.size() > 4 && vfs::fold_case(candidate).ends_with(".e4p")) {
            const std::size_t native =
                find(candidate.substr(0, candidate.size() - 4) + codec::native::kPrototypeExtension);
            if (native != assets_.size()) {
                return native;
            }
        }
    }
    return assets_.size();
}

void AssetIndex::search(std::string_view query, unsigned kinds, AssetFrom from,
                        std::vector<std::uint32_t>& out) const {
    out.clear();
    const std::string folded_query = vfs::fold_case(query);
    std::vector<std::string_view> words;
    for (std::size_t at = 0; at < folded_query.size();) {
        const std::size_t space = std::min(folded_query.find(' ', at), folded_query.size());
        if (space > at) {
            words.push_back(std::string_view(folded_query).substr(at, space - at));
        }
        at = space + 1;
    }
    std::vector<std::uint32_t> in_name, elsewhere;
    for (std::uint32_t i = 0; i < assets_.size(); ++i) {
        const Asset& a = assets_[i];
        if (!(kinds & asset_kind_bit(a.kind)) || (from == AssetFrom::Mod && !a.mod) ||
            (from == AssetFrom::Base && a.mod)) {
            continue;
        }
        const std::string_view path = folded_[i];
        if (!std::all_of(words.begin(), words.end(),
                         [path](std::string_view w) { return path.find(w) != std::string_view::npos; })) {
            continue;
        }
        if (words.empty()) {
            out.push_back(i);
            continue;
        }
        const auto slash = path.find_last_of('/');
        const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
        const auto at = name.find(words.front());
        (at == 0 ? out : at != std::string_view::npos ? in_name : elsewhere).push_back(i);
    }
    out.insert(out.end(), in_name.begin(), in_name.end());
    out.insert(out.end(), elsewhere.begin(), elsewhere.end());
}

Result<void> AssetIndex::save(const std::filesystem::path& file) const {
    ByteWriter out;
    out.bytes({reinterpret_cast<const std::uint8_t*>(kMagic.data()), kMagic.size()});
    out.u32(static_cast<std::uint32_t>(assets_.size()));
    for (const Asset& a : assets_) {
        out.u8(static_cast<std::uint8_t>(a.kind));
        out.u8(static_cast<std::uint8_t>((a.mod ? 1 : 0) | (a.broken ? 2 : 0)));
        out.u64(a.size);
        out.u64(static_cast<std::uint64_t>(a.modified));
        out.text(a.path);
        out.u32(static_cast<std::uint32_t>(a.references.size()));
        for (const auto& r : a.references) {
            out.text(r);
        }
        if (a.broken) {
            out.text(a.problem);
        }
    }
    return write_file_atomic(file, out.data());
}

Result<AssetIndex> AssetIndex::load(const std::filesystem::path& file, bool linked) {
    auto data = read_file(file, std::size_t{256} << 20);
    if (!data) {
        return data.error();
    }
    ByteReader in(*data);
    const auto magic = in.bytes(kMagic.size());
    const auto count = in.u32();
    if (!magic || !std::equal(magic->begin(), magic->end(), kMagic.begin()) || !count) {
        return make_error("not an asset cache of this version");
    }
    AssetIndex index;
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto kind = in.u8();
        const auto flags = in.u8();
        const auto size = in.u64();
        const auto modified = in.u64();
        auto path = read_text(in);
        const auto references = in.u32();
        if (!kind || *kind >= model::kAssetKinds || !flags || !size || !modified || !path || !references) {
            return make_error("a damaged asset cache");
        }
        Asset a;
        a.kind = static_cast<model::AssetKind>(*kind);
        a.mod = (*flags & 1) != 0;
        a.broken = (*flags & 2) != 0;
        a.size = *size;
        a.modified = static_cast<std::int64_t>(*modified);
        a.path = std::move(*path);
        for (std::uint32_t r = 0; r < *references; ++r) {
            auto text = read_text(in);
            if (!text) {
                return make_error("a damaged asset cache");
            }
            a.references.push_back(std::move(*text));
        }
        if (a.broken) {
            auto problem = read_text(in);
            if (!problem) {
                return make_error("a damaged asset cache");
            }
            a.problem = std::move(*problem);
        }
        index.add(std::move(a));
    }
    if (linked) {
        index.link();
    }
    return index;
}

namespace {

// The size and time of all of a native map's files, so that a change to any is noticed.
Asset native_map_asset(const std::filesystem::path& folder, std::string path, bool mod) {
    Asset a;
    a.path = std::move(path);
    a.kind = model::AssetKind::Map;
    a.mod = mod;
    std::error_code error;
    using Iterator = std::filesystem::recursive_directory_iterator;
    for (Iterator it(folder, error); !error && it != Iterator(); it.increment(error)) {
        std::error_code ignored;
        if (it->is_regular_file(ignored)) {
            a.size += it->file_size(ignored);
            a.modified =
                std::max(a.modified,
                         static_cast<std::int64_t>(it->last_write_time(ignored).time_since_epoch().count()));
        }
    }
    return a;
}

Result<std::vector<std::string>> native_map_references(const std::filesystem::path& folder) {
    const auto files = read_map_folder(folder, false);
    if (!files) {
        return files.error();
    }
    auto native = codec::native::read_map(*files);
    if (!native) {
        return native.error();
    }
    std::set<std::string> found;
    codec::native::change_references(native->map, [&](const std::string& reference) {
        found.insert(reference);
        return std::optional<std::string>();
    });
    return std::vector<std::string>(found.begin(), found.end());
}

} // namespace

AssetIndex list_assets(const std::vector<AssetRoot>& roots) {
    AssetIndex index;
    for (const auto& root : roots) {
        std::error_code error;
        using Iterator = std::filesystem::recursive_directory_iterator;
        Iterator it(root.folder, std::filesystem::directory_options::skip_permission_denied, error);
        for (; !error && it != Iterator(); it.increment(error)) {
            const std::u8string name8 = it->path().filename().u8string();
            if (!name8.empty() && name8.front() == u8'.') { // .oe-editor, .git, AppleDouble files
                if (it->is_directory(error)) {
                    it.disable_recursion_pending();
                }
                continue;
            }
            const std::u8string relative8 = it->path().lexically_relative(root.folder).generic_u8string();
            const std::string relative(relative8.begin(), relative8.end());
            // What baking made of a material is part of it.
            if (it->is_directory(error) && vfs::fold_case(relative).ends_with(".oemat.baked")) {
                it.disable_recursion_pending();
                continue;
            }
            // A native map is one asset: its folder's files (floor tiles and all) are not listed.
            std::error_code missing;
            if (it->is_directory(error) && vfs::fold_case(relative).starts_with("maps/") &&
                std::filesystem::is_regular_file(it->path() / "map.toml", missing)) {
                index.add(native_map_asset(it->path(), relative + "/map.toml", root.mod));
                it.disable_recursion_pending();
                continue;
            }
            const auto kind = codec::legacy::asset_kind(relative);
            std::error_code ignored;
            if (!kind || !it->is_regular_file(ignored)) {
                continue;
            }
            Asset a;
            a.path = relative;
            a.kind = *kind;
            a.mod = root.mod;
            a.size = it->file_size(ignored);
            a.modified = static_cast<std::int64_t>(it->last_write_time(ignored).time_since_epoch().count());
            index.add(std::move(a));
        }
    }
    index.link();
    return index;
}

void read_asset_references(AssetIndex& index, const std::vector<AssetRoot>& roots, const AssetIndex* cache,
                           unsigned threads, std::atomic<std::size_t>& done, const std::atomic<bool>& stop) {
    vfs::Vfs files;
    for (std::size_t i = 0; i < roots.size(); ++i) {
        if (auto mount = vfs::DirectoryMount::open(roots[i].folder)) {
            files.add_mount(i == 0 ? "base" : "mod", std::move(*mount));
        }
    }
    // Workers fill their own slots; the index itself is changed only afterwards.
    struct Found {
        std::vector<std::string> references;
        std::string problem; // empty: read
    };
    const auto& assets = index.assets();
    std::vector<Found> found(assets.size());
    std::atomic<std::size_t> next{0};
    const auto work = [&] {
        for (std::size_t i = next++; i < assets.size() && !stop; i = next++) {
            const Asset& a = assets[i];
            const bool names_others = a.kind == model::AssetKind::Prototype ||
                                      a.kind == model::AssetKind::Model || a.kind == model::AssetKind::Map ||
                                      a.kind == model::AssetKind::Material;
            if (names_others) {
                const std::size_t old = cache ? cache->find(a.path) : 0;
                if (cache && old < cache->size() && cache->assets()[old].size == a.size &&
                    cache->assets()[old].modified == a.modified && cache->assets()[old].mod == a.mod) {
                    found[i] = {cache->assets()[old].references, cache->assets()[old].problem};
                } else {
                    // The device picks the root: a mod file's name alone would do the same, but a
                    // base file must not be read from the mod by mistake.
                    Result<std::vector<std::string>> refs = make_error("not found");
                    if (a.kind == model::AssetKind::Map && is_native_map(a.path)) {
                        for (const AssetRoot& root : roots) {
                            std::error_code error;
                            const auto file = root.folder / std::u8string(a.path.begin(), a.path.end());
                            if (root.mod == a.mod && std::filesystem::exists(file, error)) {
                                refs = native_map_references(file.parent_path());
                            }
                        }
                    } else {
                        const auto data = files.read((a.mod ? "mod:" : "base:") + a.path);
                        refs = data ? codec::legacy::asset_references(a.kind, *data)
                                    : Result<std::vector<std::string>>(data.error());
                    }
                    if (refs) {
                        found[i].references = std::move(*refs);
                    } else {
                        found[i].problem =
                            refs.error().message.empty() ? "cannot be read" : refs.error().message;
                    }
                }
            }
            ++done;
        }
    };
    std::vector<std::thread> pool;
    for (unsigned t = 1; t < std::max(1u, threads); ++t) {
        pool.emplace_back(work);
    }
    work();
    for (auto& t : pool) {
        t.join();
    }
    AssetIndex filled;
    for (std::size_t i = 0; i < assets.size(); ++i) {
        Asset a = assets[i];
        a.references = std::move(found[i].references);
        a.broken = !found[i].problem.empty();
        a.problem = std::move(found[i].problem);
        filled.add(std::move(a));
    }
    filled.link();
    index = std::move(filled);
}

AssetScan::AssetScan(std::vector<AssetRoot> roots, std::filesystem::path cache) {
    thread_ = std::thread([this, roots = std::move(roots), cache = std::move(cache)] { run(roots, cache); });
}

AssetScan::~AssetScan() {
    stop_ = true;
    thread_.join();
}

std::shared_ptr<const AssetIndex> AssetScan::take() {
    std::lock_guard lock(mutex_);
    return std::exchange(ready_, nullptr);
}

void AssetScan::publish(std::shared_ptr<const AssetIndex> index) {
    std::lock_guard lock(mutex_);
    ready_ = std::move(index);
}

void AssetScan::run(const std::vector<AssetRoot>& roots, const std::filesystem::path& cache) {
    const auto start = std::chrono::steady_clock::now();
    const auto seconds = [start] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    try {
        AssetIndex index = list_assets(roots);
        total_ = index.size();
        list_seconds_ = seconds();
        publish(std::make_shared<const AssetIndex>(index));
        std::unique_ptr<AssetIndex> old;
        if (!cache.empty()) {
            if (auto loaded = AssetIndex::load(cache, false)) {
                old = std::make_unique<AssetIndex>(std::move(*loaded));
            }
        }
        const unsigned cores = std::thread::hardware_concurrency();
        read_asset_references(index, roots, old.get(), std::clamp(cores > 2 ? cores - 2 : 1u, 1u, 8u), read_,
                              stop_);
        if (!stop_) {
            if (!cache.empty()) {
                std::error_code ignored;
                std::filesystem::create_directories(cache.parent_path(), ignored);
                static_cast<void>(index.save(cache)); // only a cache: the next start reads again
            }
            old.reset(); // takes a while: not between the two lines below
            // Together, so that whoever takes this index finds the scan done.
            const auto final_index = std::make_shared<const AssetIndex>(std::move(index));
            const std::lock_guard lock(mutex_);
            ready_ = final_index;
            total_seconds_ = seconds();
            done_ = true;
        }
    } catch (const std::exception&) {
        // Out of memory or a file system that fails under the walk: what was published stays.
    }
    total_seconds_ = seconds();
    done_ = true;
}

} // namespace oe::editor
