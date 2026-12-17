#include "oe/codec/gltf/gltf.hpp"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <cctype>
#include <tuple>
#include <map>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <set>

namespace oe::codec::gltf {
namespace {

// A bad file must not cost unbounded memory or time.
constexpr std::size_t kMaxFileBytes = 256u << 20;
constexpr std::size_t kMaxVertices = 8u << 20;
constexpr std::size_t kMaxTriangles = 8u << 20;
constexpr std::size_t kMaxNodes = 200000;
constexpr std::size_t kMaxImages = 4096;
constexpr std::size_t kMaxWarnings = 100;
constexpr int kMaxDepth = 64;

struct DataDeleter {
    void operator()(cgltf_data* d) const { cgltf_free(d); }
};
using DataPtr = std::unique_ptr<cgltf_data, DataDeleter>;

// What cgltf's file callbacks need: the caller's reader.
struct ReadContext {
    const ExternalReader* read = nullptr;
    std::size_t bytes = 0; // read so far, for a limit
};

cgltf_result read_external_file(const cgltf_memory_options* memory, const cgltf_file_options* file,
                                const char* path, cgltf_size* size, void** data) {
    auto* context = static_cast<ReadContext*>(file->user_data);
    if (!context || !context->read || !*context->read || !path) {
        return cgltf_result_file_not_found;
    }
    const auto bytes = (*context->read)(path);
    if (!bytes) {
        return cgltf_result_file_not_found;
    }
    context->bytes += bytes->size();
    if (context->bytes > kMaxFileBytes) {
        return cgltf_result_data_too_short;
    }
    void* copy = memory->alloc_func ? memory->alloc_func(memory->user_data, bytes->size())
                                    : std::malloc(bytes->size());
    if (!copy) {
        return cgltf_result_out_of_memory;
    }
    std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void release_external_file(const cgltf_memory_options* memory, const cgltf_file_options*, void* data) {
    if (memory->free_func) {
        memory->free_func(memory->user_data, data);
    } else {
        std::free(data);
    }
}

const char* describe(cgltf_result r) {
    switch (r) {
    case cgltf_result_data_too_short:
        return "the file is too short or cut off";
    case cgltf_result_unknown_format:
        return "not a glTF file";
    case cgltf_result_invalid_json:
        return "the JSON is not valid";
    case cgltf_result_invalid_gltf:
        return "not valid glTF";
    case cgltf_result_invalid_options:
        return "invalid options";
    case cgltf_result_file_not_found:
        return "a file it needs (a buffer) is missing";
    case cgltf_result_io_error:
        return "cannot read a file it needs";
    case cgltf_result_out_of_memory:
        return "out of memory";
    case cgltf_result_legacy_gltf:
        return "glTF 1.0 is not supported";
    default:
        return "cannot be read";
    }
}

struct Matrix {
    std::array<float, 16> m{}; // column-major as in glTF
};

Vec3 transform_point(const Matrix& w, float x, float y, float z) {
    return {w.m[0] * x + w.m[4] * y + w.m[8] * z + w.m[12], w.m[1] * x + w.m[5] * y + w.m[9] * z + w.m[13],
            w.m[2] * x + w.m[6] * y + w.m[10] * z + w.m[14]};
}

// The normal matrix: the cofactors of the upper 3x3 (inverse transpose up to a scale).
std::array<float, 9> normal_matrix(const Matrix& w, float& determinant) {
    const float a = w.m[0], b = w.m[4], c = w.m[8];
    const float d = w.m[1], e = w.m[5], f = w.m[9];
    const float g = w.m[2], h = w.m[6], i = w.m[10];
    determinant = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    // Row-major cofactor matrix.
    return {e * i - f * h, f * g - d * i, d * h - e * g, c * h - b * i, a * i - c * g, b * g - a * h,
            b * f - c * e, c * d - a * f, a * e - b * d};
}

Vec3 normalized(Vec3 v) {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (!(len > 1e-12f) || !std::isfinite(len)) {
        return {};
    }
    return {v.x / len, v.y / len, v.z / len};
}

struct Axes {
    float scale = 50;
    bool y_up = true;
    // glTF (right-handed, Y up) to the engine (right-handed, Z up): x stays, y becomes -z, z becomes y.
    Vec3 position(Vec3 v) const {
        return y_up ? Vec3{v.x * scale, -v.z * scale, v.y * scale} : Vec3{v.x * scale, v.y * scale, v.z * scale};
    }
    Vec3 direction(Vec3 v) const { return y_up ? Vec3{v.x, -v.z, v.y} : v; }
};

std::string decoded_uri(const char* uri) {
    std::string out(uri ? uri : "");
    if (!out.empty()) {
        std::vector<char> buffer(out.begin(), out.end());
        buffer.push_back('\0');
        cgltf_decode_uri(buffer.data());
        out.assign(buffer.data());
    }
    return out;
}

std::string extension_of(const cgltf_image& image) {
    const std::string mime = image.mime_type ? image.mime_type : "";
    if (mime == "image/png") {
        return ".png";
    }
    if (mime == "image/jpeg") {
        return ".jpg";
    }
    return "";
}

struct Importer {
    Importer(const cgltf_data& d, Axes a, Import& o) : data(d), axes(a), out(o) {}
    const cgltf_data& data;
    Axes axes;
    Import& out;
    std::size_t warned = 0;
    std::set<std::string> said;

    void warn(const std::string& text) {
        if (said.insert(text).second && warned++ < kMaxWarnings) {
            out.warnings.push_back(text);
        }
    }

    std::size_t index_of(const cgltf_image* image) const { return static_cast<std::size_t>(image - data.images); }

    void images() {
        const std::size_t count = std::min<std::size_t>(data.images_count, kMaxImages);
        if (data.images_count > kMaxImages) {
            warn("more than " + std::to_string(kMaxImages) + " images: the rest are ignored");
        }
        for (std::size_t i = 0; i < count; ++i) {
            const cgltf_image& src = data.images[i];
            Image image;
            image.name = src.name && *src.name ? src.name : "image" + std::to_string(i);
            if (src.uri && std::strncmp(src.uri, "data:", 5) != 0) {
                image.uri = decoded_uri(src.uri);
                if (image.uri.find("..") != std::string::npos || (!image.uri.empty() && image.uri[0] == '/') ||
                    image.uri.find(':') != std::string::npos) {
                    warn("image " + std::to_string(i) + ": a path outside the model's folder is ignored");
                    image.uri.clear();
                }
            } else if (src.buffer_view && src.buffer_view->buffer && src.buffer_view->buffer->data) {
                const cgltf_buffer_view& view = *src.buffer_view;
                if (view.offset <= view.buffer->size && view.size <= view.buffer->size - view.offset) {
                    const auto* bytes = static_cast<const std::uint8_t*>(view.buffer->data) + view.offset;
                    image.data.assign(bytes, bytes + view.size);
                    const std::string ext = extension_of(src);
                    if (!ext.empty() && !image.name.ends_with(ext)) {
                        image.name += ext;
                    }
                }
            } else if (src.uri) {
                warn("image " + std::to_string(i) + ": an image inside the JSON (data URI) is not imported");
            }
            out.images.push_back(std::move(image));
        }
    }

    void materials() {
        for (std::size_t i = 0; i < data.materials_count; ++i) {
            const cgltf_material& src = data.materials[i];
            model::MeshMaterial material;
            material.name = src.name ? src.name : "material" + std::to_string(i);
            std::int32_t image_index = -1;
            if (src.has_pbr_metallic_roughness && src.pbr_metallic_roughness.base_color_texture.texture &&
                src.pbr_metallic_roughness.base_color_texture.texture->image) {
                const std::size_t k = index_of(src.pbr_metallic_roughness.base_color_texture.texture->image);
                if (k < out.images.size()) {
                    image_index = static_cast<std::int32_t>(k);
                    material.texture = out.images[k].uri.empty() ? out.images[k].name : out.images[k].uri;
                }
            }
            const char* mode = src.alpha_mode == cgltf_alpha_mode_mask    ? "MASK"
                               : src.alpha_mode == cgltf_alpha_mode_blend ? "BLEND"
                                                                          : "OPAQUE";
            material.extra.set("alpha_mode", std::string(mode));
            material.extra.set("double_sided", src.double_sided ? 1 : 0);
            if (src.alpha_mode == cgltf_alpha_mode_mask) {
                material.extra.set("alpha_cutoff", std::isfinite(src.alpha_cutoff) ? src.alpha_cutoff : 0.5f);
            }
            out.mesh.materials.push_back(std::move(material));
            out.material_image.push_back(image_index);
        }
    }

    std::uint32_t default_material() {
        for (std::size_t i = 0; i < out.mesh.materials.size(); ++i) {
            if (out.mesh.materials[i].name == "default" && out.mesh.materials[i].texture.empty() &&
                i >= data.materials_count) {
                return static_cast<std::uint32_t>(i);
            }
        }
        model::MeshMaterial material;
        material.name = "default";
        out.mesh.materials.push_back(std::move(material));
        out.material_image.push_back(-1);
        return static_cast<std::uint32_t>(out.mesh.materials.size() - 1);
    }

    static const cgltf_accessor* attribute(const cgltf_primitive& p, cgltf_attribute_type type, int index) {
        for (std::size_t i = 0; i < p.attributes_count; ++i) {
            if (p.attributes[i].type == type && p.attributes[i].index == index) {
                return p.attributes[i].data;
            }
        }
        return nullptr;
    }

    bool colors_all = true, colors_any = false;
    std::vector<std::uint32_t> colors;
    // Primitives of one mesh that share their attributes (what write_glb writes: one set of vertices,
    // an index list per material) share the vertices here too.
    using SharedKey = std::tuple<const cgltf_accessor*, const cgltf_accessor*, const cgltf_accessor*,
                                 const cgltf_accessor*, std::array<float, 16>>;
    std::map<SharedKey, std::uint32_t> shared;

    void primitive(const cgltf_primitive& p, const Matrix& world) {
        if (p.type != cgltf_primitive_type_triangles && p.type != cgltf_primitive_type_triangle_strip &&
            p.type != cgltf_primitive_type_triangle_fan) {
            warn("a primitive that is not made of triangles is ignored");
            return;
        }
        if (p.has_draco_mesh_compression) {
            warn("Draco compressed meshes are not supported: a primitive is ignored");
            return;
        }
        if (p.targets_count > 0) {
            warn("morph targets are not imported");
        }
        const cgltf_accessor* position = attribute(p, cgltf_attribute_type_position, 0);
        if (!position || position->type != cgltf_type_vec3 || position->count == 0) {
            warn("a primitive without positions is ignored");
            return;
        }
        const cgltf_accessor* normal = attribute(p, cgltf_attribute_type_normal, 0);
        const cgltf_accessor* uv = attribute(p, cgltf_attribute_type_texcoord, 0);
        const cgltf_accessor* color = attribute(p, cgltf_attribute_type_color, 0);
        if (normal && (normal->type != cgltf_type_vec3 || normal->count != position->count)) {
            normal = nullptr;
        }
        if (uv && (uv->type != cgltf_type_vec2 || uv->count != position->count)) {
            uv = nullptr;
        }
        if (color && ((color->type != cgltf_type_vec3 && color->type != cgltf_type_vec4) ||
                      color->count != position->count)) {
            color = nullptr;
        }

        std::array<float, 16> world_key{};
        std::copy(world.m.begin(), world.m.begin() + 16, world_key.begin());
        const SharedKey key{position, normal, uv, color, world_key};
        const auto known = shared.find(key);
        if (known == shared.end() && out.mesh.vertices.size() + position->count > kMaxVertices) {
            warn("the model has more than " + std::to_string(kMaxVertices) + " vertices: the rest is left out");
            return;
        }

        // The triangles first, so that a bad index leaves nothing behind.
        std::vector<std::uint32_t> list;
        const std::size_t index_count = p.indices ? p.indices->count : position->count;
        if (p.indices && p.indices->type != cgltf_type_scalar) {
            warn("a primitive with bad indices is ignored");
            return;
        }
        list.reserve(index_count);
        for (std::size_t k = 0; k < index_count; ++k) {
            const std::size_t v = p.indices ? cgltf_accessor_read_index(p.indices, k) : k;
            if (v >= position->count) {
                warn("a primitive with an index out of range is ignored");
                return;
            }
            list.push_back(static_cast<std::uint32_t>(v));
        }
        std::vector<std::array<std::uint32_t, 3>> triangles;
        if (p.type == cgltf_primitive_type_triangles) {
            for (std::size_t k = 0; k + 2 < list.size(); k += 3) {
                triangles.push_back({list[k], list[k + 1], list[k + 2]});
            }
        } else if (p.type == cgltf_primitive_type_triangle_strip) {
            for (std::size_t k = 0; k + 2 < list.size(); ++k) {
                triangles.push_back(k % 2 == 0 ? std::array<std::uint32_t, 3>{list[k], list[k + 1], list[k + 2]}
                                               : std::array<std::uint32_t, 3>{list[k + 1], list[k], list[k + 2]});
            }
        } else {
            for (std::size_t k = 1; k + 1 < list.size(); ++k) {
                triangles.push_back({list[0], list[k], list[k + 1]});
            }
        }
        if (out.mesh.triangles.size() + triangles.size() > kMaxTriangles) {
            warn("the model has more than " + std::to_string(kMaxTriangles) + " triangles: the rest is left out");
            return;
        }

        float determinant = 1;
        const auto cofactors = normal_matrix(world, determinant);
        const bool mirrored = determinant < 0;
        const bool fresh = known == shared.end();
        const std::uint32_t base = fresh ? static_cast<std::uint32_t>(out.mesh.vertices.size()) : known->second;
        if (fresh) {
            shared.emplace(key, base);
        }
        for (std::size_t v = 0; fresh && v < position->count; ++v) {
            float f[4] = {0, 0, 0, 0};
            model::MeshVertex vertex;
            if (cgltf_accessor_read_float(position, v, f, 3)) {
                if (!std::isfinite(f[0]) || !std::isfinite(f[1]) || !std::isfinite(f[2])) {
                    f[0] = f[1] = f[2] = 0;
                }
                const Vec3 w = transform_point(world, f[0], f[1], f[2]);
                vertex.position = axes.position(w);
            }
            if (normal && cgltf_accessor_read_float(normal, v, f, 3) && std::isfinite(f[0]) &&
                std::isfinite(f[1]) && std::isfinite(f[2])) {
                Vec3 n = {cofactors[0] * f[0] + cofactors[1] * f[1] + cofactors[2] * f[2],
                          cofactors[3] * f[0] + cofactors[4] * f[1] + cofactors[5] * f[2],
                          cofactors[6] * f[0] + cofactors[7] * f[1] + cofactors[8] * f[2]};
                if (mirrored) {
                    n = {-n.x, -n.y, -n.z}; // the cofactors of a mirror point inwards
                }
                vertex.normal = normalized(axes.direction(n));
            }
            if (uv && cgltf_accessor_read_float(uv, v, f, 2) && std::isfinite(f[0]) && std::isfinite(f[1])) {
                vertex.uv = {f[0], f[1]};
            }
            out.mesh.vertices.push_back(vertex);
            if (color && cgltf_accessor_read_float(color, v, f, color->type == cgltf_type_vec4 ? 4 : 3)) {
                if (color->type == cgltf_type_vec3) {
                    f[3] = 1;
                }
                const auto byte = [](float c) {
                    return static_cast<std::uint32_t>(std::clamp(std::isfinite(c) ? c : 0.0f, 0.0f, 1.0f) * 255 + 0.5f);
                };
                colors.push_back(byte(f[3]) << 24 | byte(f[0]) << 16 | byte(f[1]) << 8 | byte(f[2]));
            } else {
                colors.push_back(0xFFFFFFFFu);
            }
        }
        if (fresh && color) {
            colors_any = true;
        } else if (fresh) {
            colors_all = false;
        }
        const std::uint32_t material =
            p.material ? static_cast<std::uint32_t>(p.material - data.materials) : default_material();
        for (const auto& t : triangles) {
            model::MeshTriangle triangle;
            triangle.vertices = mirrored ? std::array<std::uint32_t, 3>{base + t[0], base + t[2], base + t[1]}
                                         : std::array<std::uint32_t, 3>{base + t[0], base + t[1], base + t[2]};
            triangle.material = material;
            out.mesh.triangles.push_back(triangle);
        }
    }

    std::set<const cgltf_node*> joints;
    std::set<const cgltf_node*> visited;

    void node(const cgltf_node& n, int depth) {
        if (depth > kMaxDepth || !visited.insert(&n).second) {
            if (depth > kMaxDepth) {
                warn("nodes nested deeper than " + std::to_string(kMaxDepth) + " are ignored");
            }
            return;
        }
        Matrix world;
        cgltf_node_transform_world(&n, world.m.data());
        for (const float v : world.m) {
            if (!std::isfinite(v)) {
                warn("a node with a transform that is not a number is ignored");
                return;
            }
        }
        if (n.mesh) {
            for (std::size_t i = 0; i < n.mesh->primitives_count; ++i) {
                primitive(n.mesh->primitives[i], world);
            }
        } else if (n.name && *n.name && !n.camera && !n.light && !n.skin && !joints.count(&n)) {
            out.attachments.push_back({n.name, axes.position({world.m[12], world.m[13], world.m[14]})});
        }
        for (std::size_t i = 0; i < n.children_count; ++i) {
            node(*n.children[i], depth + 1);
        }
    }

    void run() {
        images();
        materials();
        if (data.skins_count > 0) {
            warn("skins are not imported yet: the model is shown in its rest pose");
            for (std::size_t s = 0; s < data.skins_count; ++s) {
                for (std::size_t j = 0; j < data.skins[s].joints_count; ++j) {
                    joints.insert(data.skins[s].joints[j]);
                }
            }
        }
        if (data.animations_count > 0) {
            warn("animations are not imported yet");
        }
        if (data.nodes_count > kMaxNodes) {
            warn("more than " + std::to_string(kMaxNodes) + " nodes: the file is not imported");
            return;
        }
        if (data.scene && data.scene->nodes_count > 0) {
            for (std::size_t i = 0; i < data.scene->nodes_count; ++i) {
                node(*data.scene->nodes[i], 0);
            }
        } else {
            for (std::size_t i = 0; i < data.nodes_count; ++i) {
                if (!data.nodes[i].parent) {
                    node(data.nodes[i], 0);
                }
            }
        }
        if (colors_any && colors_all && colors.size() == out.mesh.vertices.size()) {
            out.mesh.vertex_colors = std::move(colors);
        }
        model::Mesh& mesh = out.mesh;
        if (!mesh.vertices.empty()) {
            Vec3 lo = mesh.vertices[0].position, hi = lo;
            for (const model::MeshVertex& v : mesh.vertices) {
                lo = {std::min(lo.x, v.position.x), std::min(lo.y, v.position.y), std::min(lo.z, v.position.z)};
                hi = {std::max(hi.x, v.position.x), std::max(hi.y, v.position.y), std::max(hi.z, v.position.z)};
            }
            mesh.bounds = {lo, hi};
            mesh.sphere_center = {(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
            float r2 = 0;
            for (const model::MeshVertex& v : mesh.vertices) {
                const float dx = v.position.x - mesh.sphere_center.x, dy = v.position.y - mesh.sphere_center.y,
                            dz = v.position.z - mesh.sphere_center.z;
                r2 = std::max(r2, dx * dx + dy * dy + dz * dz);
            }
            mesh.sphere_radius = std::sqrt(r2);
        }
        mesh.metadata.set("source", std::string("glTF"));
    }
};

} // namespace

Result<Import> read_gltf(ByteView bytes, const ImportSettings& settings, const ExternalReader& read_external) {
    if (bytes.size() > kMaxFileBytes) {
        return make_error("the file is bigger than " + std::to_string(kMaxFileBytes >> 20) + " MiB");
    }
    if (!(settings.scale > 0) || !std::isfinite(settings.scale)) {
        return make_error("the import scale must be above 0");
    }
    ReadContext context;
    context.read = &read_external;
    cgltf_options options{};
    options.file.read = &read_external_file;
    options.file.release = &release_external_file;
    options.file.user_data = &context;
    cgltf_data* raw = nullptr;
    if (const cgltf_result r = cgltf_parse(&options, bytes.data(), bytes.size(), &raw); r != cgltf_result_success) {
        return make_error(describe(r));
    }
    DataPtr data(raw);
    if (const cgltf_result r = cgltf_load_buffers(&options, data.get(), ""); r != cgltf_result_success) {
        return make_error(describe(r));
    }
    if (const cgltf_result r = cgltf_validate(data.get()); r != cgltf_result_success) {
        return make_error(std::string("not valid glTF (") + describe(r) + ")");
    }
    Import out;
    Importer importer{*data, {settings.scale, settings.y_up}, out};
    importer.run();
    if (out.mesh.triangles.empty()) {
        return make_error("the file has no triangles");
    }
    return out;
}

// --- Writing ------------------------------------------------------------------------------------

namespace {

void put_u32(Bytes& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        b.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}

void put_f32(Bytes& b, float v) {
    std::uint32_t u;
    std::memcpy(&u, &v, 4);
    put_u32(b, u);
}

void pad4(Bytes& b, std::uint8_t fill) {
    while (b.size() % 4 != 0) {
        b.push_back(fill);
    }
}

std::string json_string(const std::string& s) {
    std::string out = "\"";
    for (const unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out + "\"";
}

std::string uri_encoded(const std::string& s) {
    std::string out;
    for (const unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof buf, "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::string number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(v));
    return buf;
}

} // namespace

Result<Bytes> write_glb(const model::Mesh& mesh, const ImportSettings& settings) {
    if (!mesh.skin.empty() || !mesh.bones.empty()) {
        return make_error("a skinned model cannot be exported yet");
    }
    if (mesh.triangles.empty() || mesh.vertices.empty()) {
        return make_error("the model has no triangles");
    }
    if (!(settings.scale > 0) || !std::isfinite(settings.scale)) {
        return make_error("the scale must be above 0");
    }
    for (const model::MeshTriangle& t : mesh.triangles) {
        for (const std::uint32_t v : t.vertices) {
            if (v >= mesh.vertices.size()) {
                return make_error("a triangle names a vertex that is not there");
            }
        }
    }
    const float s = settings.scale;
    const auto to_gltf = [&](Vec3 v) {
        return settings.y_up ? Vec3{v.x / s, v.z / s, -v.y / s} : Vec3{v.x / s, v.y / s, v.z / s};
    };
    const auto direction = [&](Vec3 v) { return settings.y_up ? Vec3{v.x, v.z, -v.y} : v; };

    Bytes bin;
    struct View {
        std::size_t offset, length;
        int target;
    };
    std::vector<View> views;
    const auto begin_view = [&] { pad4(bin, 0); return bin.size(); };

    // Positions, normals, UVs, colours.
    Vec3 lo = to_gltf(mesh.vertices[0].position), hi = lo;
    std::size_t at = begin_view();
    for (const model::MeshVertex& v : mesh.vertices) {
        const Vec3 p = to_gltf(v.position);
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        put_f32(bin, p.x);
        put_f32(bin, p.y);
        put_f32(bin, p.z);
    }
    views.push_back({at, bin.size() - at, 34962});
    at = begin_view();
    for (const model::MeshVertex& v : mesh.vertices) {
        const Vec3 n = direction(v.normal);
        put_f32(bin, n.x);
        put_f32(bin, n.y);
        put_f32(bin, n.z);
    }
    views.push_back({at, bin.size() - at, 34962});
    at = begin_view();
    for (const model::MeshVertex& v : mesh.vertices) {
        put_f32(bin, v.uv.x);
        put_f32(bin, v.uv.y);
    }
    views.push_back({at, bin.size() - at, 34962});
    const bool colors = mesh.vertex_colors.size() == mesh.vertices.size();
    if (colors) {
        at = begin_view();
        for (const std::uint32_t c : mesh.vertex_colors) {
            bin.push_back(static_cast<std::uint8_t>(c >> 16));
            bin.push_back(static_cast<std::uint8_t>(c >> 8));
            bin.push_back(static_cast<std::uint8_t>(c));
            bin.push_back(static_cast<std::uint8_t>(c >> 24));
        }
        views.push_back({at, bin.size() - at, 34962});
    }
    // One index list per material.
    const std::size_t material_count = std::max<std::size_t>(mesh.materials.size(), 1);
    std::vector<std::vector<std::uint32_t>> lists(material_count);
    for (const model::MeshTriangle& t : mesh.triangles) {
        auto& list = lists[std::min<std::size_t>(t.material, material_count - 1)];
        list.insert(list.end(), t.vertices.begin(), t.vertices.end());
    }
    struct Primitive {
        std::size_t view, count, material;
    };
    std::vector<Primitive> primitives;
    for (std::size_t m = 0; m < lists.size(); ++m) {
        if (lists[m].empty()) {
            continue;
        }
        at = begin_view();
        for (const std::uint32_t i : lists[m]) {
            put_u32(bin, i);
        }
        views.push_back({at, bin.size() - at, 34963});
        primitives.push_back({views.size() - 1, lists[m].size(), m});
    }
    pad4(bin, 0);

    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"OpenEmery\"},\"scene\":0,"
                       "\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"name\":\"model\",\"mesh\":0}],";
    json += "\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],\"bufferViews\":[";
    for (std::size_t i = 0; i < views.size(); ++i) {
        json += std::string(i ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(views[i].offset) +
                ",\"byteLength\":" + std::to_string(views[i].length) + ",\"target\":" + std::to_string(views[i].target) + "}";
    }
    json += "],\"accessors\":[";
    const std::string count = std::to_string(mesh.vertices.size());
    json += "{\"bufferView\":0,\"componentType\":5126,\"count\":" + count + ",\"type\":\"VEC3\",\"min\":[" +
            number(lo.x) + "," + number(lo.y) + "," + number(lo.z) + "],\"max\":[" + number(hi.x) + "," +
            number(hi.y) + "," + number(hi.z) + "]}";
    json += ",{\"bufferView\":1,\"componentType\":5126,\"count\":" + count + ",\"type\":\"VEC3\"}";
    json += ",{\"bufferView\":2,\"componentType\":5126,\"count\":" + count + ",\"type\":\"VEC2\"}";
    std::size_t first_index_accessor = 3;
    if (colors) {
        json += ",{\"bufferView\":3,\"componentType\":5121,\"normalized\":true,\"count\":" + count + ",\"type\":\"VEC4\"}";
        first_index_accessor = 4;
    }
    for (std::size_t i = 0; i < primitives.size(); ++i) {
        json += ",{\"bufferView\":" + std::to_string(primitives[i].view) + ",\"componentType\":5125,\"count\":" +
                std::to_string(primitives[i].count) + ",\"type\":\"SCALAR\"}";
    }
    json += "],\"meshes\":[{\"name\":\"model\",\"primitives\":[";
    for (std::size_t i = 0; i < primitives.size(); ++i) {
        json += std::string(i ? "," : "") + "{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2" +
                (colors ? ",\"COLOR_0\":3" : "") + "},\"indices\":" + std::to_string(first_index_accessor + i);
        if (!mesh.materials.empty()) {
            json += ",\"material\":" + std::to_string(primitives[i].material);
        }
        json += "}";
    }
    json += "]}]";
    if (!mesh.materials.empty()) {
        std::string images, textures, materials;
        std::size_t image_count = 0;
        for (std::size_t i = 0; i < mesh.materials.size(); ++i) {
            const model::MeshMaterial& m = mesh.materials[i];
            std::string material = "{\"name\":" + json_string(m.name) + ",\"pbrMetallicRoughness\":{";
            if (!m.texture.empty()) {
                images += std::string(image_count ? "," : "") + "{\"uri\":" + json_string(uri_encoded(m.texture)) + "}";
                textures += std::string(image_count ? "," : "") + "{\"source\":" + std::to_string(image_count) + "}";
                material += "\"baseColorTexture\":{\"index\":" + std::to_string(image_count) + "},";
                ++image_count;
            }
            material += "\"metallicFactor\":0}";
            const std::string alpha = m.extra.get_string("alpha_mode").value_or("");
            if (alpha == "MASK" || alpha == "BLEND") {
                material += ",\"alphaMode\":\"" + alpha + "\"";
            } else if (m.extra.get_int("srf7").value_or(0) == 2) {
                material += ",\"alphaMode\":\"MASK\"";
            }
            if (m.extra.get_int("double_sided").value_or(0) != 0) {
                material += ",\"doubleSided\":true";
            }
            materials += std::string(i ? "," : "") + material + "}";
        }
        if (image_count > 0) {
            json += ",\"images\":[" + images + "],\"textures\":[" + textures + "]";
        }
        json += ",\"materials\":[" + materials + "]";
    }
    json += "}";
    while (json.size() % 4 != 0) {
        json += ' ';
    }

    Bytes out;
    put_u32(out, 0x46546C67); // "glTF"
    put_u32(out, 2);
    put_u32(out, static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    put_u32(out, static_cast<std::uint32_t>(json.size()));
    put_u32(out, 0x4E4F534A); // "JSON"
    out.insert(out.end(), json.begin(), json.end());
    put_u32(out, static_cast<std::uint32_t>(bin.size()));
    put_u32(out, 0x004E4942); // "BIN"
    out.insert(out.end(), bin.begin(), bin.end());
    return out;
}

} // namespace oe::codec::gltf
