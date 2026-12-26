#include "oe/render/mesh_order.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <type_traits>
#include <utility>

namespace oe::render {
namespace {

constexpr auto kNone = std::numeric_limits<std::uint32_t>::max();
// The cache Tipsify aims for: below the 32 of the statistics, so that smaller caches gain too.
constexpr std::uint32_t kCacheTarget = 24;

bool indices_below(std::span<const std::uint32_t> indices, std::size_t count) {
    return std::all_of(indices.begin(), indices.end(), [count](std::uint32_t i) { return i < count; });
}

// For every vertex the first vertex with the same key (an array of 32-bit words).
template <class KeyOf> std::vector<std::uint32_t> first_equal(std::size_t count, KeyOf key_of) {
    // Open addressing, at most half full.
    std::vector<std::uint32_t> table(std::bit_ceil(count * 2), kNone);
    const std::size_t mask = table.size() - 1;
    std::vector<std::uint32_t> first(count);
    for (std::size_t i = 0; i < count; ++i) {
        const auto key = key_of(i);
        std::uint64_t hash = 0;
        for (const std::uint32_t word : key) {
            hash = (hash ^ word) * 0x9e3779b97f4a7c15ull;
        }
        std::size_t at = static_cast<std::size_t>(hash ^ (hash >> 32)) & mask;
        while (table[at] != kNone && key_of(table[at]) != key) {
            at = (at + 1) & mask;
        }
        if (table[at] == kNone) {
            table[at] = static_cast<std::uint32_t>(i);
        }
        first[i] = table[at];
    }
    return first;
}

std::vector<std::uint32_t> first_at_position(const std::vector<Vertex>& vertices) {
    return first_equal(vertices.size(), [&vertices](std::size_t i) {
        return std::bit_cast<std::array<std::uint32_t, 3>>(vertices[i].position);
    });
}

} // namespace

void weld_vertices(RenderMesh& mesh) {
    const std::size_t count = mesh.vertices.size();
    const std::size_t corners = mesh.indices.size();
    if (!mesh.skinned_vertices.empty() || count >= kNone || corners >= kNone || corners % 3 != 0 ||
        !indices_below(mesh.indices, count)) {
        return;
    }
    for (const Submesh& sm : mesh.submeshes) {
        if (sm.first_index % 3 != 0 || sm.index_count % 3 != 0 ||
            std::uint64_t{sm.first_index} + sm.index_count > corners) {
            return;
        }
    }

    const auto position = first_at_position(mesh.vertices);
    // Drop degenerate triangles; kept[t] is the number of triangles kept before triangle t.
    std::vector<std::uint32_t> kept(corners / 3 + 1);
    std::size_t out = 0;
    for (std::size_t i = 0; i < corners; i += 3) {
        kept[i / 3] = static_cast<std::uint32_t>(out / 3);
        const std::uint32_t a = mesh.indices[i], b = mesh.indices[i + 1], c = mesh.indices[i + 2];
        if (position[a] == position[b] || position[b] == position[c] || position[c] == position[a]) {
            continue;
        }
        mesh.indices[out] = a;
        mesh.indices[out + 1] = b;
        mesh.indices[out + 2] = c;
        out += 3;
    }
    kept[corners / 3] = static_cast<std::uint32_t>(out / 3);
    mesh.indices.resize(out);
    for (Submesh& sm : mesh.submeshes) {
        const std::uint32_t begin = kept[sm.first_index / 3];
        const std::uint32_t end = kept[(sm.first_index + sm.index_count) / 3];
        sm.first_index = begin * 3;
        sm.index_count = (end - begin) * 3;
    }

    const auto first = first_equal(count, [&mesh](std::size_t i) {
        return std::bit_cast<std::array<std::uint32_t, sizeof(Vertex) / 4>>(mesh.vertices[i]);
    });
    // Compact in place. A first occurrence only moves down, and later ones refer to its new number.
    std::vector<std::uint32_t> renumbered(count);
    std::size_t next = 0;
    for (std::size_t i = 0; i < count; ++i) {
        if (first[i] == i) {
            renumbered[i] = static_cast<std::uint32_t>(next);
            mesh.vertices[next++] = mesh.vertices[i];
        } else {
            renumbered[i] = renumbered[first[i]];
        }
    }
    mesh.vertices.resize(next);
    for (std::uint32_t& index : mesh.indices) {
        index = renumbered[index];
    }
}

void order_for_cache(std::span<std::uint32_t> indices, std::uint32_t vertex_count) {
    const std::size_t corners = indices.size();
    if (corners < 6 || corners >= kNone || corners % 3 != 0 || !indices_below(indices, vertex_count)) {
        return;
    }
    // The triangles around each vertex: around[start[v]] up to around[start[v + 1]].
    std::vector<std::uint32_t> live(vertex_count); // triangles of a vertex not yet emitted
    for (const std::uint32_t v : indices) {
        ++live[v];
    }
    std::vector<std::uint32_t> start(std::size_t{vertex_count} + 1);
    for (std::uint32_t v = 0; v < vertex_count; ++v) {
        start[v + 1] = start[v] + live[v];
    }
    std::vector<std::uint32_t> around(corners);
    std::vector<std::uint32_t> fill(start.begin(), start.end() - 1);
    for (std::size_t i = 0; i < corners; ++i) {
        around[fill[indices[i]]++] = static_cast<std::uint32_t>(i / 3);
    }

    std::vector<std::uint32_t> entered(vertex_count); // the time a vertex last entered the cache
    std::vector<std::uint8_t> emitted(corners / 3);
    std::vector<std::uint32_t> out, dead_ends, candidates;
    out.reserve(corners);
    dead_ends.reserve(corners);
    std::uint32_t time = kCacheTarget + 1;
    std::size_t cursor = 0;

    std::uint32_t fan = indices[0];
    while (fan != kNone) {
        candidates.clear();
        for (std::uint32_t k = start[fan]; k < start[fan + 1]; ++k) {
            const std::uint32_t t = around[k];
            if (emitted[t]) {
                continue;
            }
            emitted[t] = 1;
            for (std::size_t c = 0; c < 3; ++c) {
                const std::uint32_t v = indices[std::size_t{t} * 3 + c];
                out.push_back(v);
                dead_ends.push_back(v);
                candidates.push_back(v);
                --live[v];
                if (time - entered[v] > kCacheTarget) {
                    entered[v] = time++;
                }
            }
        }
        // Next: the oldest neighbour that will still be cached after its own fan.
        fan = kNone;
        std::int64_t best = -1;
        for (const std::uint32_t v : candidates) {
            if (live[v] == 0) {
                continue;
            }
            const std::uint32_t age = time - entered[v];
            const std::int64_t priority =
                std::uint64_t{age} + std::uint64_t{live[v]} * 2 <= kCacheTarget ? std::int64_t{age} : 0;
            if (priority > best) {
                best = priority;
                fan = v;
            }
        }
        // A dead end: back to a recent vertex, else on through the input.
        while (fan == kNone && !dead_ends.empty()) {
            if (live[dead_ends.back()] > 0) {
                fan = dead_ends.back();
            }
            dead_ends.pop_back();
        }
        for (; fan == kNone && cursor < corners; ++cursor) {
            if (live[indices[cursor]] > 0) {
                fan = indices[cursor];
            }
        }
    }
    std::copy(out.begin(), out.end(), indices.begin());
}

void order_vertices(RenderMesh& mesh) {
    const std::size_t count = mesh.vertices.size();
    const bool skinned = !mesh.skinned_vertices.empty();
    if (count >= kNone || (skinned && mesh.skinned_vertices.size() != count) ||
        !indices_below(mesh.indices, count)) {
        return;
    }
    std::vector<std::uint32_t> renumbered(count, kNone);
    std::uint32_t used = 0;
    for (std::uint32_t& index : mesh.indices) {
        if (renumbered[index] == kNone) {
            renumbered[index] = used++;
        }
        index = renumbered[index];
    }
    const auto permute = [&renumbered, used](auto& values) {
        std::remove_reference_t<decltype(values)> ordered(used);
        for (std::size_t i = 0; i < renumbered.size(); ++i) {
            if (renumbered[i] != kNone) {
                ordered[renumbered[i]] = values[i];
            }
        }
        values = std::move(ordered);
    };
    permute(mesh.vertices);
    if (skinned) {
        permute(mesh.skinned_vertices);
    }
}

std::vector<std::uint32_t> position_indices(const RenderMesh& mesh) {
    std::vector<std::uint32_t> out = mesh.indices;
    const std::size_t count = mesh.vertices.size();
    if (!mesh.skinned_vertices.empty() || count >= kNone || !indices_below(mesh.indices, count)) {
        return out;
    }
    const auto position = first_at_position(mesh.vertices);
    for (std::uint32_t& index : out) {
        index = position[index];
    }
    return out;
}

bool whole_triangles(const RenderMesh& mesh) {
    std::uint64_t end = 0;
    for (const Submesh& sm : mesh.submeshes) {
        if (sm.first_index < end || sm.first_index % 3 != 0 || sm.index_count % 3 != 0) {
            return false;
        }
        end = std::uint64_t{sm.first_index} + sm.index_count;
    }
    return end <= mesh.indices.size() && mesh.indices.size() % 3 == 0 && mesh.vertices.size() < kNone &&
           indices_below(mesh.indices, mesh.vertices.size());
}

void order_mesh(RenderMesh& mesh) {
    weld_vertices(mesh);
    for (const Submesh& sm : mesh.submeshes) {
        if (sm.material < mesh.materials.size() && mesh.materials[sm.material].alpha != AlphaMode::Blend) {
            order_for_cache(std::span(mesh.indices).subspan(sm.first_index, sm.index_count),
                            static_cast<std::uint32_t>(mesh.vertices.size()));
        }
    }
    order_vertices(mesh);
}

float cache_misses(std::span<const std::uint32_t> indices, std::size_t cache) {
    const std::size_t triangles = indices.size() / 3;
    if (triangles == 0) {
        return 0;
    }
    std::vector<std::uint32_t> fifo;
    fifo.reserve(std::min(cache, triangles * 3));
    std::size_t oldest = 0, misses = 0;
    for (const std::uint32_t v : indices.first(triangles * 3)) {
        if (std::find(fifo.begin(), fifo.end(), v) != fifo.end()) {
            continue;
        }
        ++misses;
        if (fifo.size() < cache) {
            fifo.push_back(v);
        } else if (cache > 0) {
            fifo[oldest] = v;
            oldest = (oldest + 1) % cache;
        }
    }
    return static_cast<float>(misses) / static_cast<float>(triangles);
}

} // namespace oe::render
