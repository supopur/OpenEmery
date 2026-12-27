// `oe-tool map-tile`: a large test map made of copies of a real one, for measuring how loading,
// drawing and the simulation scale (docs/performance.md "Large maps"). It is a load test and not a
// playable city: the copies' streets do not join, and what a record keeps only as raw bytes
// (burning objects, volumes, waiting points) is not repeated.

#include "map_tile.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/render/math.hpp"
#include "oe/server/map_source.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>

namespace oe::tool {
namespace {

using render::operator+;

bool named(const std::string& name) {
    return !name.empty() && vfs::fold_case(name) != "unnamed";
}

void move(Aabb& box, Vec3 by) {
    box.min = box.min + by;
    box.max = box.max + by;
}

void move(model::MapPolygon& area, Vec3 by) {
    for (Vec3& p : area.points) {
        p = p + by;
    }
    if (area.bounds) {
        move(*area.bounds, by);
    }
}

// Whether a copy of the entity is whole: its place is in fields, not only in raw bytes.
bool repeats(model::MapEntityKind kind) {
    using K = model::MapEntityKind;
    return kind != K::FireObject && kind != K::Volume && kind != K::WaitingPoint;
}

model::MapEntity copy_of(const model::MapEntity& source, Vec3 by, const std::string& suffix) {
    using K = model::MapEntityKind;
    model::MapEntity e = source;
    if (named(e.name) && e.kind != K::Street) {
        e.name += suffix;
    }
    if (!e.reference.empty() && (e.kind == K::SpawnPoint || e.kind == K::Trigger || e.kind == K::StoppingPoint)) {
        e.reference += suffix;
    }
    if (e.bounds) {
        move(*e.bounds, by);
    }
    if (e.area) {
        move(*e.area, by);
    }
    for (Vec3& p : e.points) {
        p = p + by;
    }
    if (e.mesh) {
        for (auto& v : e.mesh->vertices) {
            v.position = v.position + by;
        }
    }
    return e;
}

} // namespace

model::Map tile_map(const model::Map& source, std::uint32_t nx, std::uint32_t ny) {
    model::Map out = source;
    const auto& from = source.terrain;
    auto& t = out.terrain;
    const std::uint32_t cells_x = from.width - 1, cells_y = from.height - 1;
    const float size_x = static_cast<float>(cells_x) * from.spacing;
    const float size_y = static_cast<float>(cells_y) * from.spacing;
    // The first copy stays where it is; the others go to its east and north.
    t.width = cells_x * nx + 1;
    t.height = cells_y * ny + 1;
    t.heights.resize(std::size_t{t.width} * t.height);
    for (std::uint32_t y = 0; y < t.height; ++y) {
        const std::uint32_t sy = y == t.height - 1 ? cells_y : y % cells_y;
        for (std::uint32_t x = 0; x < t.width; ++x) {
            const std::uint32_t sx = x == t.width - 1 ? cells_x : x % cells_x;
            t.heights[std::size_t{y} * t.width + x] = from.heights[std::size_t{sy} * from.width + sx];
        }
    }
    if (const auto cells = model::cell_grid_size(source); cells.count()) {
        out.cell_grid.resize(source.cell_grid.size() * nx * ny);
        for (std::size_t y = 0; y < std::size_t{cells.y} * ny; ++y) {
            for (std::size_t x = 0; x < std::size_t{cells.x} * nx; ++x) {
                out.cell_grid[y * cells.x * nx + x] = source.cell_grid[y % cells.y * cells.x + x % cells.x];
            }
        }
    }
    for (auto& boundary : out.boundaries) { // one rectangle round all copies
        Vec3 low{1e30f, 1e30f, 0}, high{-1e30f, -1e30f, 0};
        for (const Vec3& p : boundary.points) {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), p.z};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), p.z};
        }
        if (boundary.points.size() < 3) {
            continue;
        }
        high.x += size_x * static_cast<float>(nx - 1);
        high.y += size_y * static_cast<float>(ny - 1);
        boundary.points = {low, {high.x, low.y, low.z}, high, {low.x, high.y, low.z}};
        if (boundary.bounds) {
            boundary.bounds->max.x += size_x * static_cast<float>(nx - 1);
            boundary.bounds->max.y += size_y * static_cast<float>(ny - 1);
        }
    }
    std::uint32_t next = 1;
    for (const auto& o : source.objects) next = std::max(next, o.id + 1);
    for (const auto& e : source.entities) next = std::max(next, e.id + 1);
    out.objects.reserve(source.objects.size() * nx * ny);
    out.entities.reserve(source.entities.size() * nx * ny);
    for (std::uint32_t copy = 1; copy < nx * ny; ++copy) {
        const Vec3 by{static_cast<float>(copy % nx) * size_x,
                      static_cast<float>(copy / nx) * size_y, 0}; // NOLINT(bugprone-integer-division)
        const std::string suffix = "_t" + std::to_string(copy);
        for (model::MapObject o : source.objects) {
            o.id = next++;
            o.position = o.position + by;
            move(o.bounds, by);
            if (named(o.name)) o.name += suffix;
            if (!o.path.empty()) o.path += suffix;
            if (!o.linked_object.empty()) o.linked_object += suffix;
            out.objects.push_back(std::move(o));
        }
        for (const auto& e : source.entities) {
            if (repeats(e.kind)) {
                out.entities.push_back(copy_of(e, by, suffix));
                out.entities.back().id = next++;
            }
        }
    }
    return out;
}

namespace {

std::filesystem::path utf8_path(const std::string& s) { return std::u8string(s.begin(), s.end()); }

// "Dir/name.ext" with the copy's mark on the name, or on the folder.
std::string marked(const std::string& path, const std::string& mark, bool folder) {
    const auto slash = path.find_last_of('/');
    if (folder) {
        return slash == std::string::npos ? path : path.substr(0, slash) + mark + path.substr(slash);
    }
    const auto dot = path.find_last_of('.');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash)
               ? path + mark
               : path.substr(0, dot) + mark + path.substr(dot);
}

// Gives the objects of every copy but the first their own prototypes, written into the mod folder `root`.
// Child prototypes stay shared. Returns an error text, empty if all went well.
std::string own_models(const vfs::Vfs& vfs, model::Map& map, std::size_t per_copy, std::uint32_t copies,
                       const std::string& root) {
    const auto write = [&](const std::string& path, const Bytes& data) {
        const auto file = utf8_path(root) / utf8_path(path);
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        std::ofstream out(file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        return static_cast<bool>(out);
    };
    std::map<std::string, std::vector<std::string>> files_in; // folded folder -> its files
    for (const std::string& f : vfs.list()) {
        files_in[vfs::fold_case(f.substr(0, f.find_last_of('/')))].push_back(f);
    }
    const auto plain = [](const std::string& path) {
        std::string p = vfs::normalize(path);
        const auto device = p.find(':');
        return device == std::string::npos ? p : p.substr(device + 1);
    };
    std::map<std::string, std::string> folders; // folded -> as written
    std::map<std::string, bool> done;           // prototype path -> has a copy of its own
    for (std::size_t i = 0; i < per_copy; ++i) {
        const std::string& path = map.objects[i].prototype;
        const auto [known, fresh] = done.try_emplace(path, false);
        if (!fresh) {
            continue;
        }
        const auto data = vfs.read(path);
        auto document = data ? codec::legacy::read_e4p(*data) : Result<model::PropertyDocument>(make_error("missing"));
        if (!document) {
            continue; // stays as it is, in every copy
        }
        const auto original = *document;
        bool written = true;
        for (std::uint32_t copy = 1; copy < copies && written; ++copy) {
            const std::string mark = "__t" + std::to_string(copy);
            *document = original;
            document->path = marked(document->path, mark, false);
            for (model::PropertyNode& top : document->root.children) {
                for (const char* key : {"ModelName", "HalfBurnedModelName", "FullBurnedModelName"}) {
                    const std::string model = top.get_string(key).value_or("");
                    if (model.empty() || !vfs.exists(model)) {
                        continue;
                    }
                    const std::string file = plain(model);
                    const std::string folder = file.substr(0, file.find_last_of('/'));
                    folders.emplace(vfs::fold_case(folder), folder);
                    top.set(key, "mod:" + marked(file, mark, true));
                }
            }
            const auto bytes = codec::legacy::write_e4p_binary(*document);
            written = bytes && write(marked(plain(path), mark, false), *bytes);
        }
        known->second = written;
    }
    for (std::size_t i = per_copy; i < map.objects.size() && i < per_copy * copies; ++i) {
        std::string& path = map.objects[i].prototype;
        if (const auto it = done.find(path); it != done.end() && it->second) {
            path = marked(path, "__t" + std::to_string(i / per_copy), false);
        }
    }
    for (const auto& [key, folder] : folders) {
        for (const std::string& file : files_in[key]) {
            const auto data = vfs.read(file);
            if (!data) {
                continue;
            }
            const std::string name = file.substr(file.find_last_of('/'));
            const auto first = utf8_path(root) / utf8_path(folder + "__t1" + name);
            if (!write(folder + "__t1" + name, *data)) {
                return "cannot write " + folder + "__t1" + name;
            }
            for (std::uint32_t copy = 2; copy < copies; ++copy) {
                const std::string to = folder + "__t" + std::to_string(copy) + name;
                const auto at = utf8_path(root) / utf8_path(to);
                std::error_code ec;
                std::filesystem::create_directories(at.parent_path(), ec);
                std::filesystem::create_hard_link(first, at, ec);
                if (ec && !write(to, *data)) {
                    return "cannot write " + to;
                }
            }
        }
    }
    std::printf("%zu prototypes and %zu model folders for each of %u copies\n",
                static_cast<std::size_t>(std::count_if(done.begin(), done.end(), [](auto& d) { return d.second; })),
                folders.size(), copies - 1);
    return {};
}

} // namespace

model::TerrainTexture tile_floor(const model::TerrainTexture& source, std::uint32_t nx, std::uint32_t ny) {
    model::TerrainTexture out;
    out.tiles_x = source.tiles_x;
    out.tiles_y = source.tiles_y;
    out.tiles = source.tiles;
    out.chunks = {source.chunks.x * nx, source.chunks.y * ny};
    out.chunk_tiles.resize(out.chunks.count());
    for (std::size_t y = 0; y < out.chunks.y; ++y) {
        for (std::size_t x = 0; x < out.chunks.x; ++x) {
            out.chunk_tiles[y * out.chunks.x + x] =
                source.chunk_tiles[y % source.chunks.y * source.chunks.x + x % source.chunks.x];
        }
    }
    return out;
}

int map_tile(const vfs::Vfs& vfs, const std::string& map, const std::string& out, std::uint32_t nx,
             std::uint32_t ny, bool own_tiles, const std::string& models) {
    const auto fail = [](const std::string& why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    };
    const auto data = vfs.read(map);
    if (!data) {
        return fail(map + ": not found");
    }
    auto source = codec::legacy::read_e4m(*data);
    if (!source) {
        return fail(map + ": " + source.error().message);
    }
    if (source->terrain.width < 2 || source->terrain.height < 2) {
        return fail(map + ": no terrain");
    }
    std::optional<model::TerrainTexture> floor;
    if (const auto eft = vfs.read(source->floor_texture)) {
        auto read = codec::legacy::read_eft(*eft);
        if (!read) {
            return fail(source->floor_texture + ": " + read.error().message);
        }
        floor = tile_floor(*read, nx, ny);
        if (own_tiles) { // every chunk its own picture, as a real map of this size has
            std::vector<model::Texture> tiles;
            tiles.reserve(floor->chunk_tiles.size());
            for (auto& index : floor->chunk_tiles) {
                const auto at = static_cast<std::size_t>(std::max(index, 0));
                tiles.push_back(floor->tiles[at < floor->tiles.size() ? at : 0]);
                index = static_cast<std::int32_t>(tiles.size() - 1);
            }
            floor->tiles = std::move(tiles);
            floor->tiles_x = floor->chunks.x;
            floor->tiles_y = floor->chunks.y;
        }
    }
    editor::MapDocument document;
    model::Map tiled = tile_map(*source, nx, ny);
    if (!models.empty() && nx * ny > 1) {
        if (const auto why = own_models(vfs, tiled, source->objects.size(), nx * ny, models); !why.empty()) {
            return fail(why);
        }
    }
    document.set_map(std::move(tiled));
    document.set_floor(std::move(floor));
    const auto files = codec::native::write_map(document.native());
    if (!files) {
        return fail(files.error().message);
    }
    const auto folder = std::filesystem::path(std::u8string(out.begin(), out.end()));
    std::error_code ec;
    if (std::filesystem::exists(folder, ec) && !std::filesystem::is_empty(folder, ec)) {
        return fail(out + ": not an empty folder");
    }
    if (auto saved = editor::save_map_folder(folder, *files); !saved) {
        return fail(saved.error().message);
    }
    const auto& m = document.map();
    std::printf("%s: %u x %u terrain samples, %zu objects, %zu entities, %zu files\n", out.c_str(),
                m.terrain.width, m.terrain.height, m.objects.size(), m.entities.size(), files->size());
    return 0;
}

} // namespace oe::tool
