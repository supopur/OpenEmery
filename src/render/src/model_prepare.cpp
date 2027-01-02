#include "oe/render/model_prepare.hpp"

#include "oe/render/mesh_lod.hpp"
#include "oe/render/mesh_order.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/render/texture_streaming.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <memory>

namespace oe::render {
namespace {

static_assert(std::endian::native == std::endian::little, "stored meshes are little-endian");
static_assert(sizeof(Submesh) == 12);

constexpr std::string_view kMagic = "OELOD001";
constexpr std::uint32_t kMostEntries = 8;

std::string join(const std::string& dir, const std::string& rel) {
    return dir.empty() ? rel : dir + "/" + rel;
}

std::string parent(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        return path.substr(0, slash);
    }
    const auto colon = path.find(':');
    return colon == std::string::npos ? std::string() : path.substr(0, colon + 1);
}

std::string file_name(const std::string& path) {
    const auto slash = path.find_last_of("/\\:");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string without_extension(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    const auto dot = path.find_last_of('.');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? path
                                                                                   : path.substr(0, dot);
}

// Four lanes over 32-byte stripes: fast on whole buffers. For telling apart, not against an attacker
// (the reader checks everything it takes).
class Hasher {
  public:
    void add(const void* data, std::size_t size) {
        word(size);
        const auto* at = static_cast<const std::uint8_t*>(data);
        while (size >= 32) {
            std::uint64_t w[4];
            std::memcpy(w, at, 32);
            for (int i = 0; i < 4; ++i) {
                lanes_[i] = round(lanes_[i], w[i]);
            }
            at += 32;
            size -= 32;
        }
        if (size != 0) {
            std::uint64_t w[4] = {};
            std::memcpy(w, at, size);
            for (int i = 0; i < 4; ++i) {
                lanes_[i] = round(lanes_[i], w[i]);
            }
        }
    }
    void word(std::uint64_t value) {
        std::uint64_t& lane = lanes_[words_++ % 4];
        lane = round(lane, value);
    }

    MeshHash finish() const {
        const std::uint64_t a = mix(std::rotl(lanes_[0], 1) + std::rotl(lanes_[1], 7) +
                                    std::rotl(lanes_[2], 12) + std::rotl(lanes_[3], 18));
        const std::uint64_t b = mix((lanes_[0] ^ std::rotl(lanes_[2], 29)) * kP1 +
                                    (lanes_[1] ^ std::rotl(lanes_[3], 41)) + a);
        MeshHash out;
        std::memcpy(out.data(), &a, 8);
        std::memcpy(out.data() + 8, &b, 8);
        return out;
    }

  private:
    static constexpr std::uint64_t kP1 = 0x9e3779b185ebca87ull, kP2 = 0xc2b2ae3d27d4eb4full;
    static std::uint64_t round(std::uint64_t lane, std::uint64_t value) {
        return std::rotl(lane + value * kP2, 31) * kP1;
    }
    static std::uint64_t mix(std::uint64_t x) {
        x = (x ^ (x >> 33)) * kP2;
        x = (x ^ (x >> 29)) * kP1;
        return x ^ (x >> 32);
    }
    std::uint64_t lanes_[4] = {kP1 + kP2, kP2, 0, 0 - kP1};
    std::size_t words_ = 0;
};

void put_u32(Bytes& out, std::uint32_t v) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(v >> shift));
    }
}

template <class T> void put_all(Bytes& out, const std::vector<T>& values) {
    const std::size_t at = out.size(), bytes = values.size() * sizeof(T);
    out.resize(at + bytes);
    if (bytes != 0) {
        std::memcpy(out.data() + at, values.data(), bytes);
    }
}

// The caller has checked that `count` values are there.
template <class T> bool get_all(ByteReader& r, std::vector<T>& values, std::size_t count) {
    const auto bytes = r.bytes(count * sizeof(T));
    if (!bytes) {
        return false;
    }
    values.resize(count);
    if (count != 0) {
        std::memcpy(values.data(), bytes->data(), bytes->size());
    }
    return true;
}

bool below(const std::vector<std::uint32_t>& indices, std::uint64_t count) {
    return std::all_of(indices.begin(), indices.end(), [count](std::uint32_t i) { return i < count; });
}

bool read_entry(ByteView payload, RenderMesh& mesh) {
    ByteReader r(payload);
    const auto vertices = r.u32(), indices = r.u32(), submeshes = r.u32(), extra_vertices = r.u32(),
               extra_indices = r.u32();
    const auto contiguous = r.u8();
    if (!vertices || !indices || !submeshes || !extra_vertices || !extra_indices || !contiguous ||
        *contiguous > 1 || *vertices > mesh.vertices.size() || *indices > mesh.indices.size() ||
        *indices % 3 != 0 || *submeshes != mesh.submeshes.size()) {
        return false;
    }
    std::array<std::uint32_t, kMeshLods> parts{};
    std::uint64_t ranges = std::uint64_t{*submeshes} + kMeshLods; // the mesh's and `whole`
    for (auto& count : parts) {
        const auto n = r.u32();
        if (!n || (*n != 0 && *n != *submeshes)) {
            return false;
        }
        count = *n;
        ranges += *n;
    }
    const std::uint64_t need = (std::uint64_t{*vertices} + *extra_vertices) * sizeof(Vertex) +
                               (std::uint64_t{*indices} + *extra_indices) * 4 + ranges * sizeof(Submesh);
    if (need != r.remaining() || std::uint64_t{*vertices} + *extra_vertices >= 0xffffffffu ||
        std::uint64_t{*indices} + *extra_indices >= 0xffffffffu) {
        return false;
    }
    std::vector<Vertex> new_vertices;
    std::vector<std::uint32_t> new_indices;
    std::vector<Submesh> new_submeshes;
    auto lods = std::make_shared<MeshLods>();
    lods->contiguous = *contiguous != 0;
    if (!get_all(r, new_vertices, *vertices) || !get_all(r, new_indices, *indices) ||
        !get_all(r, new_submeshes, *submeshes) || !get_all(r, lods->extra.vertices, *extra_vertices) ||
        !get_all(r, lods->extra.indices, *extra_indices)) {
        return false;
    }
    if (!below(new_indices, *vertices) ||
        !below(lods->extra.indices, std::uint64_t{*vertices} + *extra_vertices)) {
        return false;
    }
    const std::uint64_t total = std::uint64_t{*indices} + *extra_indices;
    const auto in_range = [](const Submesh& sm, std::uint64_t count) {
        return sm.index_count % 3 == 0 && std::uint64_t{sm.first_index} + sm.index_count <= count;
    };
    std::uint64_t end = 0;
    for (std::size_t s = 0; s < new_submeshes.size(); ++s) {
        const Submesh& sm = new_submeshes[s];
        if (!in_range(sm, *indices) || sm.first_index % 3 != 0 || sm.first_index < end ||
            sm.material != mesh.submeshes[s].material) {
            return false;
        }
        end = std::uint64_t{sm.first_index} + sm.index_count;
    }
    for (unsigned level = 0; level < kMeshLods; ++level) {
        if (!get_all(r, lods->levels[level], parts[level])) {
            return false;
        }
        for (std::size_t s = 0; s < lods->levels[level].size(); ++s) {
            const Submesh& sm = lods->levels[level][s];
            if (!in_range(sm, total) || sm.material != mesh.submeshes[s].material) {
                return false;
            }
        }
    }
    for (Submesh& sm : lods->whole) {
        const auto bytes = r.bytes(sizeof(Submesh));
        if (!bytes) {
            return false;
        }
        std::memcpy(&sm, bytes->data(), sizeof(Submesh));
        if (!in_range(sm, total)) {
            return false;
        }
    }
    mesh.vertices = std::move(new_vertices);
    mesh.indices = std::move(new_indices);
    mesh.submeshes = std::move(new_submeshes);
    mesh.lods = std::move(lods);
    return true;
}

} // namespace

std::vector<std::string> model_texture_candidates(const std::string& model_path, const std::string& reference) {
    std::vector<std::string> out;
    if (reference.empty() || reference == "0") {
        return out;
    }
    // Candidate paths: as a virtual path ("mod:..."), relative to the model's
    // folder, the bare file name in the model's folder (for absolute paths of the
    // author's machine), and the bare file name in the shared "basedata" folder
    // (base-game models use textures from there). Each with the given extension,
    // then the other image extensions: the original falls back to .dds when e.g. a
    // .tif is missing.
    const std::string dir = parent(model_path);
    std::string ref = reference;
    std::replace(ref.begin(), ref.end(), '\\', '/');
    if (ref.find(':') != std::string::npos && ref.find(':') > 1) {
        out.push_back(ref);
    } else if (ref.size() < 2 || ref[1] != ':') {
        out.push_back(join(dir, ref));
    }
    out.push_back(join(dir, file_name(ref)));
    out.push_back("basedata/" + file_name(ref));
    const auto alternatives = [&](const std::string& stem) {
        for (const char* ext : {".dds", ".png", ".tga", ".jpg", ".bmp"}) {
            out.push_back(stem + ext);
        }
    };
    const std::size_t bases = out.size();
    for (std::size_t i = 0; i < bases; ++i) alternatives(without_extension(out[i]));
    // Some vehicle sets share a loose texture one folder up. Never let it displace a local
    // extension substitute, search other vehicles' folders, or reinterpret an explicit path.
    const auto shared = parent(dir);
    if (ref == file_name(ref) && !shared.empty() && shared != dir && shared.back() != ':') {
        const auto path = join(shared, ref);
        out.push_back(path);
        alternatives(without_extension(path));
    }
    return out;
}

std::vector<std::uint32_t> apply_material_rules(const model::Mesh& source, RenderMesh& mesh, bool reflective,
                                                const MaterialTextures& textures) {
    // Vertex colours take part in the alpha test.
    const bool faded = std::any_of(mesh.vertices.begin(), mesh.vertices.end(),
                                   [](const Vertex& v) { return (v.color >> 24) != 255; });
    for (std::size_t i = 0; i < source.materials.size() && i < mesh.materials.size(); ++i) {
        const auto& src = source.materials[i];
        const bool mask = textures.reflection_mask(i);
        const bool alpha_shine = reflective && !mask;
        mesh.materials[i].reflective = mask || (alpha_shine && textures.usable(i) && textures.shine_mask(i));
        // Plain glTF materials still carry the author's alpha mode. Use the same depth and
        // blending as a PBR surface, even when the only map is the base colour.
        const auto alpha = src.extra.get_string("alpha_mode");
        if (alpha == "BLEND" && !alpha_shine && source.skin.empty()) {
            mesh.materials[i].alpha = AlphaMode::Blend;
            mesh.materials[i].shading = Shading::Glass;
            continue;
        }
        // SRF field 7 = 2 marks alpha-tested surfaces (docs/formats/v3o.md); a glTF material says MASK.
        const auto mode = src.extra.get_int("srf7");
        const bool tested = mode == 2 || alpha == "MASK";
        // Mods also attach invisible helpers with an opaque surface and a blank texture.
        const bool blank = !alpha_shine && mode == 0 && textures.usable(i) && textures.invisible(i);
        // Most of the data's alpha-tested surfaces have solid textures. Testing them would cost the
        // depth pre-pass and early depth rejection, so only the ones with holes are tested.
        const bool holes = (tested || (mask && mode == 0)) &&
                           (faded || !textures.usable(i) || textures.cut_out(i));
        mesh.materials[i].alpha = !alpha_shine && (holes || blank) ? AlphaMode::Test : AlphaMode::Opaque;
        mesh.materials[i].matte = !alpha_shine && tested && !holes;
    }
    if (!source.skin.empty()) {
        return {};
    }
    std::vector<std::uint32_t> slots;
    for (std::size_t s = 0; s < mesh.submeshes.size(); ++s) {
        auto& sm = mesh.submeshes[s];
        const auto i = sm.material;
        if (i >= source.materials.size()) continue;
        const bool mask = textures.reflection_mask(i);
        const auto& extra = source.materials[i].extra;
        if ((reflective && !mask) ||
            !(extra.get_int("infer_opacity").value_or(0) || (mask && extra.get_int("srf7")))) {
            continue;
        }
        const model::Texture* texture = textures.pixels(i);
        if (!texture) continue;
        const auto glass = translucent_triangles(mesh, sm, *texture, mask);
        // A decal can be just two triangles, neither centre on a translucent pixel. Do not
        // discard a painted facade with an entirely unused, zero-filled alpha channel.
        if (glass.empty()) {
            if (extra.get_int("srf7") == 0 && textures.cut_out(i) && has_cutout_artwork(*texture))
                mesh.materials[i].alpha = AlphaMode::Test;
            continue;
        }
        Material cover = mesh.materials[i];
        cover.alpha = AlphaMode::Blend;
        cover.shading = Shading::Glass;
        if (glass.size() * 3 == sm.index_count) {
            mesh.materials[i] = cover;
            continue;
        }
        // A cover confirms that this atlas uses opacity. A mode-0 housing can
        // have holes too (FUBMP's DBS 4000), including triangles with zero
        // alpha throughout. Drawing those solid leaves dark wedges in the lens.
        if (source.materials[i].extra.get_int("srf7") == 0 && textures.cut_out(i))
            mesh.materials[i].alpha = AlphaMode::Test;
        // Keep both sets in file order. Solid parts still write depth and cast shadows.
        std::vector<std::uint32_t> indices;
        indices.reserve(glass.size() * 3);
        auto dst = mesh.indices.begin() + glass.front();
        auto src = dst;
        const auto end = mesh.indices.begin() + sm.first_index + sm.index_count;
        for (const auto first : glass) {
            const auto tri = mesh.indices.begin() + first;
            if (src != tri) dst = std::copy(src, tri, dst);
            indices.insert(indices.end(), tri, tri + 3);
            src = tri + 3;
        }
        dst = std::copy(src, end, dst);
        std::copy(indices.begin(), indices.end(), dst);
        const auto n = static_cast<std::uint32_t>(indices.size());
        sm.index_count -= n;
        const Submesh pane{sm.first_index + sm.index_count, n, static_cast<std::uint32_t>(mesh.materials.size())};
        mesh.materials.push_back(cover);
        slots.push_back(i);
        ++s;
        mesh.submeshes.insert(mesh.submeshes.begin() + static_cast<std::ptrdiff_t>(s), pane);
    }
    return slots;
}

bool prepared_mesh_storable(const RenderMesh& mesh) {
    return !mesh.indices.empty() && mesh.skinned_vertices.empty() && whole_triangles(mesh);
}

MeshHash hash_prepare_inputs(const RenderMesh& mesh) {
    Hasher h;
    h.word(kPrepareVersion);
    h.word(mesh.allow_lod ? 1 : 0);
    for (const MeshLodSpec& spec : kMeshLodSpecs) {
        h.word(spec.cells);
        h.word(std::bit_cast<std::uint32_t>(spec.leaves));
    }
    h.add(mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));
    h.add(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
    h.add(mesh.submeshes.data(), mesh.submeshes.size() * sizeof(Submesh));
    std::vector<std::uint8_t> kinds;
    kinds.reserve(mesh.materials.size() * 2);
    for (const Material& m : mesh.materials) {
        kinds.push_back(static_cast<std::uint8_t>(m.alpha));
        kinds.push_back(static_cast<std::uint8_t>(m.shading));
    }
    h.add(kinds.data(), kinds.size());
    return h.finish();
}

void append_prepared_mesh(Bytes& file, const MeshHash& hash, const RenderMesh& prepared) {
    if (!prepared.lods) {
        return;
    }
    const MeshLods& lods = *prepared.lods;
    Bytes payload;
    put_u32(payload, static_cast<std::uint32_t>(prepared.vertices.size()));
    put_u32(payload, static_cast<std::uint32_t>(prepared.indices.size()));
    put_u32(payload, static_cast<std::uint32_t>(prepared.submeshes.size()));
    put_u32(payload, static_cast<std::uint32_t>(lods.extra.vertices.size()));
    put_u32(payload, static_cast<std::uint32_t>(lods.extra.indices.size()));
    payload.push_back(lods.contiguous ? 1 : 0);
    for (const auto& level : lods.levels) {
        put_u32(payload, static_cast<std::uint32_t>(level.size()));
    }
    put_all(payload, prepared.vertices);
    put_all(payload, prepared.indices);
    put_all(payload, prepared.submeshes);
    put_all(payload, lods.extra.vertices);
    put_all(payload, lods.extra.indices);
    for (const auto& level : lods.levels) {
        put_all(payload, level);
    }
    put_all(payload, std::vector<Submesh>(lods.whole.begin(), lods.whole.end()));

    if (file.empty()) {
        file.insert(file.end(), kMagic.begin(), kMagic.end());
        put_u32(file, 0);
    }
    // The entry count, after the magic.
    const std::uint8_t count = file[kMagic.size()];
    if (count >= kMostEntries) {
        return;
    }
    file[kMagic.size()] = static_cast<std::uint8_t>(count + 1);
    file.insert(file.end(), hash.begin(), hash.end());
    put_u32(file, static_cast<std::uint32_t>(payload.size()));
    file.insert(file.end(), payload.begin(), payload.end());
}

bool read_prepared_mesh(ByteView file, const MeshHash& hash, RenderMesh& mesh) {
    ByteReader r(file);
    const auto magic = r.bytes(kMagic.size());
    if (!magic || std::memcmp(magic->data(), kMagic.data(), kMagic.size()) != 0) {
        return false;
    }
    const auto count = r.u32();
    if (!count || *count > kMostEntries) {
        return false;
    }
    for (std::uint32_t i = 0; i < *count; ++i) {
        const auto key = r.bytes(hash.size());
        const auto size = r.u32();
        if (!key || !size) {
            return false;
        }
        const auto payload = r.bytes(*size);
        if (!payload) {
            return false;
        }
        if (std::memcmp(key->data(), hash.data(), hash.size()) == 0) {
            return read_entry(*payload, mesh);
        }
    }
    return false;
}

} // namespace oe::render
