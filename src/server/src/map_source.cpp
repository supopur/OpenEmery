#include "oe/server/map_source.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/units.hpp"

#include "oe/codec/native/baked.hpp"
#include "oe/core/parallel.hpp"
#include "oe/roads/expand.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cstddef>

namespace oe::server {

bool is_flat_map(std::string_view path) {
    return path == "flat";
}

model::Map flat_map() {
    model::Map map;
    map.terrain.width = map.terrain.height = 65;
    map.terrain.spacing = 200;
    map.terrain.origin = {-6400, -6400};
    map.terrain.heights.assign(65 * 65, 0.0f);
    map.start_time = 12 * 3600;
    return map;
}

namespace {

Result<codec::native::NativeMap> read_folder(const vfs::Mount& mount, const std::string& prefix) {
    if (mount.find(prefix + ".oesave")) {
        return make_error("unfinished save, recover the map in the editor first");
    }
    codec::native::FileSet files;
    std::vector<std::pair<std::string, Bytes*>> work;
    mount.for_each([&](const std::string& path) {
        if (path.size() <= prefix.size() ||
            vfs::fold_case(std::string_view(path).substr(0, prefix.size())) != prefix) {
            return;
        }
        const auto name = path.substr(prefix.size());
        if (codec::native::is_map_file(name)) {
            work.emplace_back(path, &files.emplace(name, Bytes{}).first->second);
        }
    });
    // Thousands of small files: most of the time goes to opening them.
    std::vector<std::string> errors(work.size());
    parallel_for(work.size(), [&](std::size_t i) {
        auto bytes = mount.read_raw(vfs::fold_case(work[i].first));
        if (bytes) {
            *work[i].second = std::move(*bytes);
        } else {
            errors[i] = work[i].first + ": " + bytes.error().message;
        }
    }, 8);
    for (const std::string& error : errors) {
        if (!error.empty()) {
            return make_error(error);
        }
    }
    return codec::native::read_map(files);
}

struct MapSource {
    const vfs::Mount* mount;
    std::array<std::string, 3> keys;
    bool base;
};

std::string map_stem(std::string_view normalized) {
    auto stem = vfs::fold_case(normalized);
    for (const std::string_view suffix : {".oemap", "/map.toml", ".e4m"}) {
        if (stem.ends_with(suffix)) {
            stem.resize(stem.size() - suffix.size());
            break;
        }
    }
    return stem;
}

Result<MapSource> find_map(const vfs::Vfs& vfs, std::string_view path) {
    const auto parsed = vfs::parse(path);
    if (!parsed.device.empty() && parsed.device != "base" && parsed.device != "mod") {
        return make_error(std::string(path) + ": unsupported device");
    }
    const auto stem = map_stem(parsed.path);
    std::array keys{stem + ".oemap", stem + "/map.toml", stem + ".e4m"};
    const auto* mount = vfs.find_mount(keys, parsed.device == "base");
    if (!mount) {
        return make_error(std::string(path) + ": not found");
    }
    return MapSource{mount, std::move(keys), parsed.device == "base"};
}

} // namespace

bool map_exists(const vfs::Vfs& vfs, std::string_view path) {
    return find_map(vfs, path).ok();
}

bool is_deluxe_freeplay(std::string_view path) {
    const auto stem = map_stem(vfs::parse(path).path);
    const auto name = std::string_view(stem).substr(stem.rfind('/') + 1);
    return name == "dfreeplay" || name == "freeplay_d";
}

std::vector<std::string> freeplay_maps(const vfs::Vfs& vfs, std::span<const std::string> maps) {
    std::vector<std::string> choices;
    const vfs::Mount* layer = nullptr;
    std::size_t first = 0;
    for (const auto& map : maps) {
        const auto stem = map_stem(map);
        if (!stem.starts_with("maps/freeplay") && stem != "maps/dfreeplay") continue;
        const auto source = find_map(vfs, map);
        if (!source) continue;
        // Different formats of one map can both be visible in the VFS. Advertise
        // only the spelling that read_placements will actually open.
        const auto& keys = source->keys;
        const bool native = source->mount->find(keys[0]) || source->mount->find(keys[1]);
        if (vfs::fold_case(map) != keys[native ? 0 : 2]) continue;
        if (layer != source->mount) {
            layer = source->mount;
            first = choices.size();
        }
        // Keep the regular map first within a layer, never ahead of a mod's own Deluxe map.
        if (stem == "maps/freeplay")
            choices.insert(choices.begin() + static_cast<std::ptrdiff_t>(first), map);
        else
            choices.push_back(map);
    }
    return choices;
}

static Result<model::Map> read_placements(const vfs::Vfs& vfs, const std::string& path,
                            std::optional<model::TerrainTexture>* floor) {
    if (floor) {
        floor->reset();
    }
    if (is_flat_map(path)) {
        return flat_map();
    }
    auto source = find_map(vfs, path);
    if (!source) return source.error();
    const auto& [mount, keys, base] = *source;
    const bool baked = mount->find(keys[0]) != nullptr;
    if (!baked && !mount->find(keys[1])) {
        auto data = vfs.read((base ? "base:" : "mod:") + keys[2]);
        if (!data) {
            return data.error();
        }
        return codec::legacy::read_e4m(*data);
    }
    auto native = [&]() -> Result<codec::native::NativeMap> {
        if (!baked) {
            return read_folder(*mount, keys[1].substr(0, keys[1].rfind('/') + 1));
        }
        auto data = mount->read_raw(keys[0]);
        if (!data) {
            return data.error();
        }
        return codec::native::read_baked_map(*data);
    }();
    if (!native) {
        return make_error(keys[baked ? 0 : 1] + ": " + native.error().message);
    }
    if (floor) {
        *floor = std::move(native->floor);
    }
    // The editor keeps scale separate for the inspector. Runtime placements are affine.
    for (std::size_t i = 0; i < native->objects.size(); ++i) {
        const auto scale = native->objects[i].scale;
        for (auto& row : native->map.objects[i].rotation.m) {
            row[0] *= scale.x;
            row[1] *= scale.y;
            row[2] *= scale.z;
        }
    }
    return std::move(native->map);
}

Result<model::Map> read_map(const vfs::Vfs& vfs, const std::string& path,
                            std::optional<model::TerrainTexture>* floor) {
    auto map = read_placements(vfs, path, floor);
    if (!map) return map.error();
    roads::expand(*map);
    codec::legacy::place_house_controls([&](const std::string& file) -> std::optional<Bytes> {
        auto data = vfs.read(file);
        return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
    }, *map);
    return map;
}

std::array<float, 4> playable_bounds(const model::Map& map) {
    const auto& t = map.terrain;
    std::array<float, 4> bounds{
        t.origin.x, t.origin.y,
        t.origin.x + static_cast<float>(std::max<std::uint32_t>(t.width, 2) - 1) * t.spacing,
        t.origin.y + static_cast<float>(std::max<std::uint32_t>(t.height, 2) - 1) * t.spacing};
    if (!map.boundaries.empty() && map.boundaries.front().points.size() >= 3) {
        bounds = {1e30f, 1e30f, -1e30f, -1e30f};
        for (const auto& p : map.boundaries.front().points) {
            bounds[0] = std::min(bounds[0], p.x);
            bounds[1] = std::min(bounds[1], p.y);
            bounds[2] = std::max(bounds[2], p.x);
            bounds[3] = std::max(bounds[3], p.y);
        }
    }
    if (!(bounds[2] > bounds[0]) || !(bounds[3] > bounds[1])) {
        bounds = {-16384, -16384, 16384, 16384};
    }
    return bounds;
}

std::array<float, 4> padded_picture_bounds(const model::Map& map) {
    constexpr float kMore = 800;
    const auto area = playable_bounds(map);
    const auto& t = map.terrain;
    const float x1 = t.origin.x + static_cast<float>(std::max<std::uint32_t>(t.width, 2) - 1) * t.spacing;
    const float y1 = t.origin.y + static_cast<float>(std::max<std::uint32_t>(t.height, 2) - 1) * t.spacing;
    const std::array<float, 4> shown{std::max(area[0] - kMore, t.origin.x), std::max(area[1] - kMore, t.origin.y),
                                     std::min(area[2] + kMore, x1), std::min(area[3] + kMore, y1)};
    return shown[2] > shown[0] && shown[3] > shown[1] ? shown : area;
}

} // namespace oe::server
