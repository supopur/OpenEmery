#pragma once
// Makes a RenderMesh cheaper for the GPU's vertex stage without changing the picture:
// shared vertices, triangles in vertex-cache order, vertices in fetch order, and a
// position-only index list for depth passes.
//
// Meant order at load: weld_vertices, order_for_cache per submesh, order_vertices,
// then position_indices. Every function is deterministic and leaves its input
// untouched when an index is out of range.

#include "oe/render/mesh.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace oe::render {

// Merges bit-identical vertices (all fields; -0.0 and 0.0 differ) and remaps the indices.
// Drops triangles with two corners at a bit-identical position and fixes up the submesh
// ranges. Vertices only those triangles used stay until order_vertices.
//
// Only for meshes whose vertices are not tied to their index: not skinned (a mesh with
// `skinned_vertices` is left untouched) and not morph animated (vertices rewritten by
// index each frame; the caller has to know that).
//
// Also leaves the mesh untouched if the index count or a submesh range is not made of
// whole triangles, or a range ends past the indices.
void weld_vertices(RenderMesh& mesh);

// Reorders the triangles of one submesh range for a post-transform vertex cache (Tipsify,
// Sander et al. 2007), in linear time plus `vertex_count`. Keeps the set of triangles and
// the order of each triangle's corners. Does nothing if the size is not a multiple of 3 or
// an index is not below `vertex_count`.
//
// Changes the order triangles are drawn in, which shows where that order matters: do not
// call it for AlphaMode::Blend submeshes.
void order_for_cache(std::span<std::uint32_t> indices, std::uint32_t vertex_count);

// Renumbers the vertices in order of first use by `indices` and drops unused ones.
// `skinned_vertices`, if it has one entry per vertex, is permuted alongside (any other
// non-zero size: the mesh is left untouched). Not for morph animated meshes.
void order_vertices(RenderMesh& mesh);

// Parallel to mesh.indices (same triangles, order and submesh ranges), with every vertex
// replaced by the first vertex at a bit-identical position. For depth-only passes whose
// shaders read nothing but the position: not for alpha-tested submeshes, which need the
// texture coordinates. A skinned mesh gets a plain copy of its indices, as does a mesh
// with an index out of range. Not for morph animated meshes.
std::vector<std::uint32_t> position_indices(const RenderMesh& mesh);

// Whether the indices and every submesh are whole triangles of existing vertices, in ranges that do not
// overlap and follow each other: what the functions here ask for.
bool whole_triangles(const RenderMesh& mesh);

// weld_vertices, order_for_cache on every submesh that is not blended, and order_vertices.
void order_mesh(RenderMesh& mesh);

// Vertex-cache misses per triangle of a triangle list with a FIFO cache of `cache`
// entries; 0 for less than one triangle. For tests and statistics.
float cache_misses(std::span<const std::uint32_t> indices, std::size_t cache = 32);

} // namespace oe::render
