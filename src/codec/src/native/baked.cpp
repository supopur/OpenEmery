#include "oe/codec/native/baked.hpp"
#include "oe/model/mesh_children.hpp"

#include "oe/core/parallel.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <zlib.h>

namespace oe::codec::native {
namespace {

constexpr std::string_view kMap = "OEMAP001", kPrototype = "OEPRO001", kMesh = "OEMSH001";
constexpr std::size_t kMaxFile = 256u << 20, kMaxTotal = 1u << 30, kMaxCount = 100000;
constexpr std::size_t kMaxMeshVertices = 8u << 20, kMaxMeshTriangles = 8u << 20;
constexpr std::size_t kMaxMeshMaterials = 65536, kMaxMeshBones = 1024, kMaxMeshImages = 4096;
constexpr std::size_t kMaxMeshClips = 1024, kMaxMeshKeys = 16384, kMaxMeshString = 65536;
constexpr std::size_t kMaxMorphs = 1024, kMaxMorphVertices = 16u << 20;

void put(Bytes& out, std::size_t n) {
    for (unsigned i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(n >> (8 * i)));
    }
}

struct Entry {
    std::uint32_t size;
    ByteView compressed;
};
using Index = std::map<std::string, Entry, std::less<>>;

Result<Index> index_of(ByteView bytes, std::string_view magic) {
    ByteReader in(bytes);
    const auto tag = in.bytes(magic.size());
    const auto count = in.u32();
    if (!tag || !std::equal(tag->begin(), tag->end(), magic.begin()) || !count || !*count ||
        *count > kMaxCount || bytes.size() > kMaxTotal) {
        return make_error("invalid bake header or unsupported version");
    }
    Index index;
    std::size_t total = 0, end = 0;
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto length = in.u32();
        if (!length || *length > 1024) {
            return make_error("bad bake entry name length");
        }
        const auto name = in.bytes(*length);
        const auto size = in.u32(), offset = in.u32(), stored = in.u32();
        if (!name || !size || !*size || *size > kMaxFile || (total += *size) > kMaxTotal ||
            !offset || !stored || !*stored || *offset > bytes.size() || *stored > bytes.size() - *offset ||
            (i && *offset != end)) {
            return make_error("bad bake entry bounds");
        }
        const std::string path(name->begin(), name->end());
        const bool valid_path = magic == kMap         ? is_map_file(path)
                                : magic == kPrototype ? (path == "prototype")
                                                      : (path == "animations" || path == "images" || path == "mesh");
        if (!valid_path || (!index.empty() && index.rbegin()->first >= path)) {
            return make_error("bad bake entry path or order");
        }
        index.emplace(path, Entry{*size, bytes.subspan(*offset, *stored)});
        end = *offset + *stored;
    }
    if (end != bytes.size() || index.begin()->second.compressed.data() != bytes.data() + in.position()) {
        return make_error("bad bake directory");
    }
    return index;
}

Result<Bytes> expand(const Entry& entry) {
    Bytes out(entry.size);
    uLongf length = entry.size;
    uLong stored = static_cast<uLong>(entry.compressed.size());
    if (uncompress2(out.data(), &length, entry.compressed.data(), &stored) != Z_OK ||
        length != entry.size || stored != entry.compressed.size()) {
        return make_error("corrupt compressed data");
    }
    return out;
}

Result<Bytes> pack(const FileSet& files, std::string_view magic, ByteView previous, std::size_t* reused) {
    if (files.empty() || files.size() > kMaxCount) {
        return make_error("invalid number of bake inputs");
    }
    const auto cache = index_of(previous, magic);
    std::size_t header = magic.size() + 4, total = 0;
    for (const auto& [path, data] : files) {
        if (path.size() > 1024 || data.empty() || data.size() > kMaxFile ||
            (total += data.size()) > kMaxTotal || (magic == kMap && !is_map_file(path))) {
            return make_error("invalid bake input: " + path);
        }
        header += path.size() + 16;
    }
    Bytes out(magic.begin(), magic.end()), payload;
    put(out, files.size());
    for (const auto& [path, data] : files) {
        const auto start = payload.size();
        if (cache) {
            const auto it = cache->find(path);
            if (it != cache->end() && it->second.size == data.size()) {
                const auto old = expand(it->second);
                if (old && *old == data) {
                    const auto block = it->second.compressed;
                    payload.insert(payload.end(), block.begin(), block.end());
                    if (reused) {
                        ++*reused;
                    }
                }
            }
        }
        if (payload.size() == start) {
            const auto length = static_cast<uLong>(data.size());
            uLongf capacity = compressBound(length);
            payload.resize(start + capacity);
            if (compress2(payload.data() + start, &capacity, data.data(), length, Z_BEST_SPEED) != Z_OK) {
                return make_error("cannot compress " + path);
            }
            payload.resize(start + capacity);
        }
        if (header + payload.size() > kMaxTotal) {
            return make_error("bake exceeds size limit");
        }
        put(out, path.size());
        out.insert(out.end(), path.begin(), path.end());
        put(out, data.size());
        put(out, header + start);
        put(out, payload.size() - start);
    }
    out.insert(out.end(), payload.begin(), payload.end());
    return out;
}

} // namespace

Result<Bytes> bake_map(const FileSet& files, ByteView previous, std::size_t* reused,
                       NativeMap* decoded) {
    auto map = read_map(files);
    if (!map) {
        return map.error();
    }
    if (decoded) {
        *decoded = std::move(*map);
    }
    // The tables in their binary form: a baked map is only ever read by the engine.
    std::vector<std::pair<const std::string*, Bytes>> tables;
    for (const auto& [path, data] : files) {
        if (path.ends_with(".toml")) {
            tables.emplace_back(&path, Bytes{});
        }
    }
    std::vector<std::string> wrong(tables.size());
    parallel_for(tables.size(), [&](std::size_t i) {
        auto table = read_table(files.at(*tables[i].first));
        if (table) {
            tables[i].second = write_table_binary(*table);
        } else {
            wrong[i] = *tables[i].first + ": " + table.error().message;
        }
    });
    FileSet packed;
    std::size_t next = 0;
    for (const auto& [path, data] : files) {
        if (next < tables.size() && tables[next].first == &path) {
            if (!wrong[next].empty()) {
                return make_error(wrong[next]);
            }
            packed.emplace(path, std::move(tables[next++].second));
        } else {
            packed.emplace(path, data);
        }
    }
    return pack(packed, kMap, previous, reused);
}

Result<NativeMap> read_baked_map(ByteView bytes) {
    auto index = index_of(bytes, kMap);
    if (!index) {
        return index.error();
    }
    FileSet files;
    std::vector<std::pair<const Entry*, Bytes*>> work;
    for (const auto& [path, entry] : *index) {
        work.emplace_back(&entry, &files.emplace(path, Bytes{}).first->second);
    }
    std::atomic<bool> corrupt{false};
    parallel_for(work.size(), [&](std::size_t i) {
        if (auto file = expand(*work[i].first)) {
            *work[i].second = std::move(*file);
        } else {
            corrupt = true;
        }
    }, 8);
    if (corrupt) {
        return make_error("corrupt compressed data");
    }
    return read_map(files);
}

Result<Bytes> bake_prototype(const model::PrototypeDefinition& resolved, ByteView previous,
                             std::size_t* reused) {
    auto flat = resolved;
    flat.extends.clear();
    const auto table = parse_toml(write_prototype(flat));
    if (!table) {
        return table.error();
    }
    return pack({{"prototype", write_table_binary(*table)}}, kPrototype, previous, reused);
}

Result<Table> read_baked_prototype(ByteView bytes) {
    auto index = index_of(bytes, kPrototype);
    if (!index) {
        return index.error();
    }
    auto data = expand(index->begin()->second);
    if (!data) {
        return data.error();
    }
    auto table = parse_prototype(std::string_view(reinterpret_cast<const char*>(data->data()), data->size()));
    if (table && !prototype_extends(*table).empty()) {
        return make_error("unresolved baked prototype");
    }
    return table;
}

namespace {
bool starts_with_magic(ByteView bytes, std::string_view magic) noexcept {
    return bytes.size() >= magic.size() && std::memcmp(bytes.data(), magic.data(), magic.size()) == 0;
}
} // namespace

bool is_baked_map(ByteView bytes) noexcept { return starts_with_magic(bytes, kMap); }
bool is_baked_prototype(ByteView bytes) noexcept { return starts_with_magic(bytes, kPrototype); }
bool is_baked_mesh(ByteView bytes) noexcept { return starts_with_magic(bytes, kMesh); }

std::string baked_prototype_path(std::string_view path) {
    if (path.ends_with(".oeproto")) {
        return std::string(path);
    }
    auto file = native_prototype_path(path);
    file.resize(file.size() - 5);
    return file;
}

namespace {

void put_u8(Bytes& out, std::uint8_t v) { out.push_back(v); }
void put_u32(Bytes& out, std::uint32_t v) { put(out, v); }
void put_i32(Bytes& out, std::int32_t v) { put(out, static_cast<std::uint32_t>(v)); }
void put_f32(Bytes& out, float v) {
    std::uint32_t u = 0;
    std::memcpy(&u, &v, 4);
    put_u32(out, u);
}
void put_vec2(Bytes& out, Vec2 v) {
    put_f32(out, v.x);
    put_f32(out, v.y);
}
void put_vec3(Bytes& out, Vec3 v) {
    put_f32(out, v.x);
    put_f32(out, v.y);
    put_f32(out, v.z);
}
void put_aabb(Bytes& out, const Aabb& b) {
    put_vec3(out, b.min);
    put_vec3(out, b.max);
}
void put_mat4(Bytes& out, const Mat4& m) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            put_f32(out, m.m[r][c]);
        }
    }
}
void put_str(Bytes& out, const std::string& s) {
    put_u32(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), s.begin(), s.end());
}
void put_props(Bytes& out, const model::PropertyNode& node) {
    put_u32(out, static_cast<std::uint32_t>(node.properties.size()));
    for (const auto& [k, v] : node.properties) {
        put_str(out, k);
        if (const auto* iv = std::get_if<std::int32_t>(&v)) {
            put_u8(out, 1);
            put_i32(out, *iv);
        } else if (const auto* fv = std::get_if<float>(&v)) {
            put_u8(out, 2);
            put_f32(out, *fv);
        } else if (const auto* sv = std::get_if<std::string>(&v)) {
            put_u8(out, 3);
            put_str(out, *sv);
        } else {
            put_u8(out, 0);
        }
    }
}

bool read_f32(ByteReader& in, float& v) {
    const auto f = in.f32();
    if (!f || !std::isfinite(*f)) {
        return false;
    }
    v = *f;
    return true;
}
bool read_vec2(ByteReader& in, Vec2& v) { return read_f32(in, v.x) && read_f32(in, v.y); }
bool read_vec3(ByteReader& in, Vec3& v) { return read_f32(in, v.x) && read_f32(in, v.y) && read_f32(in, v.z); }
bool read_aabb(ByteReader& in, Aabb& b) { return read_vec3(in, b.min) && read_vec3(in, b.max); }
bool read_mat4(ByteReader& in, Mat4& m) {
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            if (!read_f32(in, m.m[r][c])) {
                return false;
            }
        }
    }
    return true;
}
bool read_str(ByteReader& in, std::string& s) {
    const auto n = in.u32();
    if (!n || *n > kMaxMeshString) {
        return false;
    }
    const auto b = in.bytes(*n);
    if (!b) {
        return false;
    }
    s.assign(reinterpret_cast<const char*>(b->data()), b->size());
    return true;
}
bool read_props(ByteReader& in, model::PropertyNode& node) {
    const auto n = in.u32();
    if (!n || *n > 1024) {
        return false;
    }
    for (std::uint32_t i = 0; i < *n; ++i) {
        std::string k;
        if (!read_str(in, k)) {
            return false;
        }
        const auto kind = in.u8();
        if (!kind) {
            return false;
        }
        if (*kind == 1) {
            const auto iv = in.i32();
            if (!iv) {
                return false;
            }
            node.set(k, *iv);
        } else if (*kind == 2) {
            float fv = 0;
            if (!read_f32(in, fv)) {
                return false;
            }
            node.set(k, fv);
        } else if (*kind == 3) {
            std::string sv;
            if (!read_str(in, sv)) {
                return false;
            }
            node.set(k, std::move(sv));
        } else {
            return false;
        }
    }
    return true;
}

Bytes serialize_mesh(const model::Mesh& mesh) {
    Bytes out;
    // Schema 2 adds morph animations. Schema 3 also stores mesh node ranges and pivots.
    put_u32(out, !mesh.nodes.empty() ? 3 : mesh.morph_animations.empty() ? 1 : 2);
    put_u32(out, static_cast<std::uint32_t>(mesh.materials.size()));
    for (const auto& m : mesh.materials) {
        put_str(out, m.name);
        put_str(out, m.texture);
        put_props(out, m.extra);
    }
    put_u32(out, static_cast<std::uint32_t>(mesh.vertices.size()));
    for (const auto& v : mesh.vertices) {
        put_vec3(out, v.position);
        put_vec3(out, v.normal);
        put_vec2(out, v.uv);
    }
    put_u32(out, static_cast<std::uint32_t>(mesh.triangles.size()));
    for (const auto& t : mesh.triangles) {
        put_u32(out, t.vertices[0]);
        put_u32(out, t.vertices[1]);
        put_u32(out, t.vertices[2]);
        put_u32(out, t.material);
    }
    put_u32(out, static_cast<std::uint32_t>(mesh.bones.size()));
    for (const auto& b : mesh.bones) {
        put_str(out, b.name);
        put_i32(out, b.parent);
        put_aabb(out, b.local_bounds);
        put_mat4(out, b.transform);
    }
    put_u32(out, static_cast<std::uint32_t>(mesh.skin.size()));
    for (const auto& list : mesh.skin) {
        put_u32(out, static_cast<std::uint32_t>(list.size()));
        for (const auto& inf : list) {
            put_u32(out, inf.bone);
            put_f32(out, inf.weight);
            put_vec3(out, inf.local_position);
            put_vec3(out, inf.local_normal);
        }
    }
    put_u32(out, static_cast<std::uint32_t>(mesh.vertex_colors.size()));
    for (const auto c : mesh.vertex_colors) {
        put_u32(out, c);
    }
    put_aabb(out, mesh.bounds);
    put_vec3(out, mesh.sphere_center);
    put_f32(out, mesh.sphere_radius);
    put_props(out, mesh.metadata);
    if (!mesh.nodes.empty() || !mesh.morph_animations.empty()) {
        put_u32(out, static_cast<std::uint32_t>(mesh.morph_animations.size()));
        for (const auto& anim : mesh.morph_animations) {
            put_str(out, anim.name);
            put_u32(out, static_cast<std::uint32_t>(anim.keys.size()));
            for (const auto& key : anim.keys) {
                put_u32(out, key.duration_ms);
                put_u32(out, static_cast<std::uint32_t>(key.vertices.size()));
                for (const auto& v : key.vertices) {
                    put_u32(out, v.vertex);
                    put_vec3(out, v.position_offset);
                    put_vec3(out, v.normal);
                }
            }
        }
    }
    if (!mesh.nodes.empty()) {
        put_u32(out, static_cast<std::uint32_t>(mesh.nodes.size()));
        for (const auto& node : mesh.nodes) {
            put_str(out, node.name);
            put_vec3(out, node.origin);
            put_u32(out, node.count);
        }
    }
    return out;
}

Result<model::Mesh> deserialize_mesh(ByteView bytes) {
    ByteReader in(bytes);
    const auto ver = in.u32();
    if (!ver || *ver < 1 || *ver > 3) {
        return make_error("unsupported baked mesh schema");
    }
    model::Mesh mesh;
    const auto nmat = in.u32();
    if (!nmat || *nmat > kMaxMeshMaterials) {
        return make_error("bad baked mesh material count");
    }
    mesh.materials.resize(*nmat);
    for (auto& m : mesh.materials) {
        if (!read_str(in, m.name) || !read_str(in, m.texture) || !read_props(in, m.extra)) {
            return make_error("corrupt baked mesh material");
        }
    }
    const auto nv = in.u32();
    if (!nv || *nv > kMaxMeshVertices) {
        return make_error("bad baked mesh vertex count");
    }
    mesh.vertices.resize(*nv);
    for (auto& v : mesh.vertices) {
        if (!read_vec3(in, v.position) || !read_vec3(in, v.normal) || !read_vec2(in, v.uv)) {
            return make_error("corrupt baked mesh vertex");
        }
    }
    const auto nt = in.u32();
    if (!nt || *nt > kMaxMeshTriangles) {
        return make_error("bad baked mesh triangle count");
    }
    mesh.triangles.resize(*nt);
    for (auto& t : mesh.triangles) {
        const auto a = in.u32(), b = in.u32(), c = in.u32(), mat = in.u32();
        if (!a || !b || !c || !mat || *a >= *nv || *b >= *nv || *c >= *nv ||
            (*ver >= 3 && *mat >= *nmat)) {
            return make_error("corrupt baked mesh triangle");
        }
        t.vertices = {*a, *b, *c};
        t.material = *mat;
    }
    const auto nb = in.u32();
    if (!nb || *nb > kMaxMeshBones) {
        return make_error("bad baked mesh bone count");
    }
    mesh.bones.resize(*nb);
    for (auto& b : mesh.bones) {
        if (!read_str(in, b.name)) {
            return make_error("corrupt baked mesh bone");
        }
        const auto p = in.i32();
        if (!p || !read_aabb(in, b.local_bounds) || !read_mat4(in, b.transform)) {
            return make_error("corrupt baked mesh bone");
        }
        b.parent = *p;
    }
    const auto nskin = in.u32();
    if (!nskin || (*nskin != 0 && *nskin != *nv)) {
        return make_error("bad baked mesh skin count");
    }
    mesh.skin.resize(*nskin);
    for (auto& list : mesh.skin) {
        const auto k = in.u32();
        if (!k || *k > 16) {
            return make_error("bad baked mesh influence count");
        }
        list.resize(*k);
        for (auto& inf : list) {
            const auto bi = in.u32();
            if (!bi || *bi >= *nb || !read_f32(in, inf.weight) || !read_vec3(in, inf.local_position) ||
                !read_vec3(in, inf.local_normal)) {
                return make_error("corrupt baked mesh skin influence");
            }
            inf.bone = *bi;
        }
    }
    const auto nc = in.u32();
    if (!nc || (*nc != 0 && *nc != *nv)) {
        return make_error("bad baked mesh color count");
    }
    mesh.vertex_colors.resize(*nc);
    for (auto& c : mesh.vertex_colors) {
        const auto v = in.u32();
        if (!v) {
            return make_error("corrupt baked mesh color");
        }
        c = *v;
    }
    if (!read_aabb(in, mesh.bounds) || !read_vec3(in, mesh.sphere_center) || !read_f32(in, mesh.sphere_radius) ||
        !read_props(in, mesh.metadata)) {
        return make_error("corrupt baked mesh trailer");
    }
    if (*ver >= 2) {
        const auto na = in.u32();
        if (!na || *na > kMaxMorphs) {
            return make_error("bad baked morph animation count");
        }
        mesh.morph_animations.resize(*na);
        std::size_t total = 0;
        for (auto& anim : mesh.morph_animations) {
            if (!read_str(in, anim.name)) {
                return make_error("corrupt baked morph animation name");
            }
            const auto nk = in.u32();
            if (!nk || *nk > kMaxMeshKeys) {
                return make_error("bad baked morph key count");
            }
            anim.keys.resize(*nk);
            for (auto& key : anim.keys) {
                const auto duration = in.u32();
                const auto count = in.u32();
                if (!duration || !count || *count > *nv || (total += *count) > kMaxMorphVertices) {
                    return make_error("bad baked morph key");
                }
                key.duration_ms = *duration;
                key.vertices.resize(*count);
                for (auto& v : key.vertices) {
                    const auto index = in.u32();
                    if (!index || *index >= *nv || !read_vec3(in, v.position_offset) || !read_vec3(in, v.normal)) {
                        return make_error("corrupt baked morph vertex");
                    }
                    v.vertex = *index;
                }
            }
        }
    }
    if (*ver >= 3) {
        const auto count = in.u32();
        if (!count || *count > model::kMaxMeshChildren || *count > *nt ||
            *count * mesh.bones.size() > 65536) {
            return make_error("bad baked mesh node count");
        }
        std::uint32_t first = 0;
        for (std::uint32_t i = 0; i < *count; ++i) {
            model::MeshNode node;
            if (!read_str(in, node.name) || !read_vec3(in, node.origin))
                return make_error("corrupt baked mesh node");
            const auto n = in.u32();
            if (!n || !*n || *n > *nt - first)
                return make_error("bad baked mesh node range");
            node.first = first;
            node.count = *n;
            first += *n;
            mesh.nodes.push_back(std::move(node));
        }
        if (first != *nt)
            return make_error("incomplete baked mesh nodes");
    }
    if (!in.at_end()) {
        return make_error("corrupt baked mesh trailer");
    }
    return mesh;
}

Bytes serialize_animations(const model::SkeletalAnimationSet& anims) {
    Bytes out;
    put_u32(out, 1);
    put_u32(out, static_cast<std::uint32_t>(anims.clips.size()));
    for (const auto& clip : anims.clips) {
        put_str(out, clip.name);
        put_u32(out, static_cast<std::uint32_t>(clip.key_times_ms.size()));
        for (const auto t : clip.key_times_ms) {
            put_u32(out, t);
        }
        for (const auto& b : clip.key_bounds) {
            put_aabb(out, b);
        }
        put_u32(out, static_cast<std::uint32_t>(clip.tracks.size()));
        for (const auto& tr : clip.tracks) {
            put_str(out, tr.bone);
            for (const auto& m : tr.local_transforms) {
                put_mat4(out, m);
            }
        }
    }
    return out;
}

Result<model::SkeletalAnimationSet> deserialize_animations(ByteView bytes) {
    ByteReader in(bytes);
    const auto ver = in.u32();
    const auto nc = in.u32();
    if (!ver || *ver != 1 || !nc || *nc > kMaxMeshClips) {
        return make_error("bad baked animation header");
    }
    model::SkeletalAnimationSet out;
    out.clips.resize(*nc);
    for (auto& clip : out.clips) {
        if (!read_str(in, clip.name)) {
            return make_error("corrupt baked animation clip name");
        }
        const auto nk = in.u32();
        if (!nk || *nk > kMaxMeshKeys) {
            return make_error("bad baked animation key count");
        }
        clip.key_times_ms.resize(*nk);
        for (auto& t : clip.key_times_ms) {
            const auto v = in.u32();
            if (!v) {
                return make_error("corrupt baked animation key time");
            }
            t = *v;
        }
        clip.key_bounds.resize(*nk);
        for (auto& b : clip.key_bounds) {
            if (!read_aabb(in, b)) {
                return make_error("corrupt baked animation bounds");
            }
        }
        const auto nt = in.u32();
        if (!nt || *nt > kMaxMeshBones) {
            return make_error("bad baked animation track count");
        }
        clip.tracks.resize(*nt);
        for (auto& tr : clip.tracks) {
            if (!read_str(in, tr.bone)) {
                return make_error("corrupt baked animation track bone");
            }
            tr.local_transforms.resize(*nk);
            for (auto& m : tr.local_transforms) {
                if (!read_mat4(in, m)) {
                    return make_error("corrupt baked animation transform");
                }
            }
        }
    }
    if (!in.at_end()) {
        return make_error("corrupt baked animation trailer");
    }
    return out;
}

Bytes serialize_images(const std::vector<BakedMeshImage>& images, const std::vector<std::int32_t>& material_image) {
    Bytes out;
    put_u32(out, 1);
    put_u32(out, static_cast<std::uint32_t>(images.size()));
    for (const auto& img : images) {
        put_str(out, img.name);
        put_str(out, img.uri);
        put_u32(out, static_cast<std::uint32_t>(img.data.size()));
        out.insert(out.end(), img.data.begin(), img.data.end());
    }
    put_u32(out, static_cast<std::uint32_t>(material_image.size()));
    for (const auto idx : material_image) {
        put_i32(out, idx);
    }
    return out;
}

Result<void> deserialize_images(ByteView bytes, std::vector<BakedMeshImage>& images,
                                std::vector<std::int32_t>& material_image) {
    ByteReader in(bytes);
    const auto ver = in.u32();
    const auto ni = in.u32();
    if (!ver || *ver != 1 || !ni || *ni > kMaxMeshImages) {
        return make_error("bad baked mesh image header");
    }
    images.resize(*ni);
    for (auto& img : images) {
        if (!read_str(in, img.name) || !read_str(in, img.uri)) {
            return make_error("corrupt baked mesh image metadata");
        }
        const auto sz = in.u32();
        if (!sz || *sz > kMaxFile) {
            return make_error("bad baked mesh image size");
        }
        const auto b = in.bytes(*sz);
        if (!b) {
            return make_error("truncated baked mesh image");
        }
        img.data.assign(b->begin(), b->end());
    }
    const auto nm = in.u32();
    if (!nm || *nm > kMaxMeshMaterials) {
        return make_error("bad baked mesh material image map");
    }
    material_image.resize(*nm);
    for (auto& idx : material_image) {
        const auto v = in.i32();
        if (!v) {
            return make_error("corrupt baked mesh material image index");
        }
        idx = *v;
    }
    if (!in.at_end()) {
        return make_error("corrupt baked mesh images trailer");
    }
    return {};
}

} // namespace

Result<Bytes> bake_mesh(const BakedMesh& mesh, ByteView previous, std::size_t* reused) {
    if (mesh.mesh.triangles.empty() || mesh.mesh.vertices.empty()) {
        return make_error("cannot bake empty mesh");
    }
    FileSet files;
    files.emplace("mesh", serialize_mesh(mesh.mesh));
    if (!mesh.animations.clips.empty()) {
        files.emplace("animations", serialize_animations(mesh.animations));
    }
    if (!mesh.images.empty() || !mesh.material_image.empty()) {
        files.emplace("images", serialize_images(mesh.images, mesh.material_image));
    }
    return pack(files, kMesh, previous, reused);
}

Result<BakedMesh> read_baked_mesh(ByteView bytes) {
    auto index = index_of(bytes, kMesh);
    if (!index) {
        return index.error();
    }
    const auto mit = index->find("mesh");
    if (mit == index->end()) {
        return make_error("baked mesh missing mesh entry");
    }
    auto mesh_bytes = expand(mit->second);
    if (!mesh_bytes) {
        return mesh_bytes.error();
    }
    auto mesh = deserialize_mesh(*mesh_bytes);
    if (!mesh) {
        return mesh.error();
    }
    BakedMesh out;
    out.mesh = std::move(*mesh);
    if (const auto ait = index->find("animations"); ait != index->end()) {
        auto anim_bytes = expand(ait->second);
        if (!anim_bytes) {
            return anim_bytes.error();
        }
        auto anims = deserialize_animations(*anim_bytes);
        if (!anims) {
            return anims.error();
        }
        out.animations = std::move(*anims);
    }
    if (const auto iit = index->find("images"); iit != index->end()) {
        auto img_bytes = expand(iit->second);
        if (!img_bytes) {
            return img_bytes.error();
        }
        if (auto ok = deserialize_images(*img_bytes, out.images, out.material_image); !ok) {
            return ok.error();
        }
    }
    return out;
}

std::string baked_mesh_path(std::string_view path) {
    if (path.ends_with(".oemesh")) {
        return std::string(path);
    }
    const std::size_t slash = path.find_last_of("/\\");
    const std::size_t dot = path.find_last_of('.');
    if (dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash)) {
        return std::string(path.substr(0, dot)) + ".oemesh";
    }
    return std::string(path) + ".oemesh";
}

} // namespace oe::codec::native
