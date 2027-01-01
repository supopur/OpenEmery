#include "oe/codec/gltf/gltf.hpp"
#include "oe/model/mesh_children.hpp"
#include "oe/core/uri.hpp"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <tuple>
#include <utility>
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
constexpr std::size_t kMaxBones = 256;
constexpr std::size_t kMaxAnimations = 256;
constexpr std::size_t kMaxAnimKeys = 4096;
// The per-clip limits multiply: these bound a whole file.
constexpr std::size_t kMaxAnimSamples = 4u << 20;    // input key times read
constexpr std::size_t kMaxAnimTransforms = 4u << 20; // bone matrices made (256 MiB)
// An accessor without a buffer view costs the file nothing, whatever count it claims.
constexpr std::size_t kMaxUnbackedCount = 1u << 16;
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

    Mat4 to_engine_basis() const {
        Mat4 a{};
        a.m = {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 1}}};
        if (y_up) {
            a.m[0][0] = scale;
            a.m[1][2] = -scale;
            a.m[2][1] = scale;
        } else {
            a.m[0][0] = scale;
            a.m[1][1] = scale;
            a.m[2][2] = scale;
        }
        return a;
    }

    Mat4 from_engine_basis() const {
        const float inv = 1.0f / scale;
        Mat4 a{};
        a.m = {{{0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 1}}};
        if (y_up) {
            a.m[0][0] = inv;
            a.m[1][2] = inv;
            a.m[2][1] = -inv;
        } else {
            a.m[0][0] = inv;
            a.m[1][1] = inv;
            a.m[2][2] = inv;
        }
        return a;
    }
};

Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) {
                s += a.m[i][k] * b.m[k][j];
            }
            r.m[i][j] = s;
        }
    }
    return r;
}

Mat4 from_column_major(const std::array<float, 16>& c) {
    Mat4 r{};
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            r.m[row][col] = c[static_cast<std::size_t>(col * 4 + row)];
        }
    }
    return r;
}

std::array<float, 16> to_column_major(const Mat4& m) {
    std::array<float, 16> c{};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            c[static_cast<std::size_t>(col * 4 + row)] = m.m[row][col];
        }
    }
    return c;
}

Mat4 mat4_inverse(const Mat4& src) {
    double a[4][8]{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            a[i][j] = static_cast<double>(src.m[i][j]);
            a[i][j + 4] = (i == j) ? 1.0 : 0.0;
        }
    }
    for (int col = 0; col < 4; ++col) {
        int pivot = col;
        double best = std::abs(a[col][col]);
        for (int row = col + 1; row < 4; ++row) {
            if (const double v = std::abs(a[row][col]); v > best) {
                best = v;
                pivot = row;
            }
        }
        if (!(best > 1e-12) || !std::isfinite(best)) {
            return Mat4::identity();
        }
        if (pivot != col) {
            for (int j = 0; j < 8; ++j) {
                std::swap(a[col][j], a[pivot][j]);
            }
        }
        const double inv = 1.0 / a[col][col];
        for (int j = 0; j < 8; ++j) {
            a[col][j] *= inv;
        }
        for (int row = 0; row < 4; ++row) {
            if (row == col) {
                continue;
            }
            const double f = a[row][col];
            for (int j = 0; j < 8; ++j) {
                a[row][j] -= f * a[col][j];
            }
        }
    }
    Mat4 out{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            const float v = static_cast<float>(a[i][j + 4]);
            if (!std::isfinite(v)) {
                return Mat4::identity();
            }
            out.m[i][j] = v;
        }
    }
    return out;
}

Vec3 mat4_point(const Mat4& m, Vec3 p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3],
            m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}

Vec3 mat4_dir(const Mat4& m, Vec3 d) {
    return {m.m[0][0] * d.x + m.m[0][1] * d.y + m.m[0][2] * d.z,
            m.m[1][0] * d.x + m.m[1][1] * d.y + m.m[1][2] * d.z,
            m.m[2][0] * d.x + m.m[2][1] * d.y + m.m[2][2] * d.z};
}

Vec4 quat_normalize(Vec4 q) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (!(len > 1e-12f) || !std::isfinite(len)) {
        return {0, 0, 0, 1};
    }
    return {q.x / len, q.y / len, q.z / len, q.w / len};
}

Vec4 quat_slerp(Vec4 a, Vec4 b, float t) {
    a = quat_normalize(a);
    b = quat_normalize(b);
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0) {
        dot = -dot;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    if (dot > 0.9995f) {
        return quat_normalize({a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                               a.w + (b.w - a.w) * t});
    }
    const float theta = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float s = std::sin(theta);
    const float wa = std::sin((1.0f - t) * theta) / s;
    const float wb = std::sin(t * theta) / s;
    return quat_normalize({a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb});
}

Mat4 mat4_from_trs(Vec3 t, Vec4 q, Vec3 s) {
    q = quat_normalize(q);
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 m{};
    m.m[0][0] = (1 - 2 * (yy + zz)) * s.x;
    m.m[0][1] = 2 * (xy - wz) * s.y;
    m.m[0][2] = 2 * (xz + wy) * s.z;
    m.m[0][3] = t.x;
    m.m[1][0] = 2 * (xy + wz) * s.x;
    m.m[1][1] = (1 - 2 * (xx + zz)) * s.y;
    m.m[1][2] = 2 * (yz - wx) * s.z;
    m.m[1][3] = t.y;
    m.m[2][0] = 2 * (xz - wy) * s.x;
    m.m[2][1] = 2 * (yz + wx) * s.y;
    m.m[2][2] = (1 - 2 * (xx + yy)) * s.z;
    m.m[2][3] = t.z;
    m.m[3][0] = m.m[3][1] = m.m[3][2] = 0;
    m.m[3][3] = 1;
    return m;
}

void mat4_to_trs(const Mat4& m, Vec3& t, Vec4& q, Vec3& s) {
    t = {m.m[0][3], m.m[1][3], m.m[2][3]};
    auto col_len = [&](int c) {
        return std::sqrt(m.m[0][c] * m.m[0][c] + m.m[1][c] * m.m[1][c] + m.m[2][c] * m.m[2][c]);
    };
    s = {col_len(0), col_len(1), col_len(2)};
    const float det = m.m[0][0] * (m.m[1][1] * m.m[2][2] - m.m[1][2] * m.m[2][1]) -
                      m.m[0][1] * (m.m[1][0] * m.m[2][2] - m.m[1][2] * m.m[2][0]) +
                      m.m[0][2] * (m.m[1][0] * m.m[2][1] - m.m[1][1] * m.m[2][0]);
    if (det < 0) {
        s.x = -s.x;
    }
    float r[3][3]{};
    for (int c = 0; c < 3; ++c) {
        const float sc = c == 0 ? s.x : (c == 1 ? s.y : s.z);
        const float inv = std::abs(sc) > 1e-12f ? 1.0f / sc : 0.0f;
        for (int row = 0; row < 3; ++row) {
            r[row][c] = m.m[row][c] * inv;
        }
    }
    const float trace = r[0][0] + r[1][1] + r[2][2];
    if (trace > 0) {
        const float k = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r[2][1] - r[1][2]) / k, (r[0][2] - r[2][0]) / k, (r[1][0] - r[0][1]) / k, 0.25f * k};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const float k = std::sqrt(std::max(1e-12f, 1.0f + r[0][0] - r[1][1] - r[2][2])) * 2.0f;
        q = {0.25f * k, (r[0][1] + r[1][0]) / k, (r[0][2] + r[2][0]) / k, (r[2][1] - r[1][2]) / k};
    } else if (r[1][1] > r[2][2]) {
        const float k = std::sqrt(std::max(1e-12f, 1.0f + r[1][1] - r[0][0] - r[2][2])) * 2.0f;
        q = {(r[0][1] + r[1][0]) / k, 0.25f * k, (r[1][2] + r[2][1]) / k, (r[0][2] - r[2][0]) / k};
    } else {
        const float k = std::sqrt(std::max(1e-12f, 1.0f + r[2][2] - r[0][0] - r[1][1])) * 2.0f;
        q = {(r[0][2] + r[2][0]) / k, (r[1][2] + r[2][1]) / k, 0.25f * k, (r[1][0] - r[0][1]) / k};
    }
    q = quat_normalize(q);
}

void node_rest_trs(const cgltf_node& n, Vec3& t, Vec4& q, Vec3& s) {
    if (n.has_matrix) {
        std::array<float, 16> raw{};
        std::copy(n.matrix, n.matrix + 16, raw.begin());
        mat4_to_trs(from_column_major(raw), t, q, s);
        return;
    }
    t = n.has_translation ? Vec3{n.translation[0], n.translation[1], n.translation[2]} : Vec3{0, 0, 0};
    q = n.has_rotation ? Vec4{n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]} : Vec4{0, 0, 0, 1};
    s = n.has_scale ? Vec3{n.scale[0], n.scale[1], n.scale[2]} : Vec3{1, 1, 1};
}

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

float clamped(float v, float low, float high, float fallback) {
    return std::isfinite(v) ? std::clamp(v, low, high) : fallback;
}

// glTF's factors are linear light; a SurfaceMaterial's colours are sRGB.
float srgb_of(float v) {
    if (!(v < 1)) {
        return 1;
    }
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

// KHR_texture_transform of one map; the identity without it.
struct UvTransform {
    Vec2 scale{1, 1}, offset{};
    float rotation = 0; // degrees
    bool operator==(const UvTransform&) const = default;
};

UvTransform uv_transform_of(const cgltf_texture_view& view) {
    UvTransform out;
    if (!view.has_transform) {
        return out;
    }
    const cgltf_texture_transform& t = view.transform;
    out.scale = {clamped(t.scale[0], -1000, 1000, 1), clamped(t.scale[1], -1000, 1000, 1)};
    out.offset = {clamped(t.offset[0], -1000, 1000, 0), clamped(t.offset[1], -1000, 1000, 0)};
    const float degrees = t.rotation * 57.29577951f;
    out.rotation = std::isfinite(degrees) ? std::remainder(degrees, 360.0f) : 0.0f;
    return out;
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
        std::size_t embedded = 0; // many images may name the same bytes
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
                if (view.size > kMaxFileBytes - embedded) {
                    warn("image " + std::to_string(i) + ": too much image data, ignored");
                } else if (view.offset <= view.buffer->size && view.size <= view.buffer->size - view.offset) {
                    embedded += view.size;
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
            out.surfaces.push_back(surface(src, material.name));
            out.mesh.materials.push_back(std::move(material));
            out.material_image.push_back(image_index);
        }
    }

    // The picture of a map as a MapRef, or an empty one (with a warning) if it cannot be had. `used`
    // takes the transform of the first map, and every other one is compared with it.
    model::MapRef map_of(const cgltf_texture_view& view, char channel, const std::string& who,
                         std::optional<UvTransform>& used) {
        const cgltf_texture* texture = view.texture;
        if (!texture) {
            return {};
        }
        const cgltf_image* image = texture->image;
        if (!image) {
            warn(who + "a texture without a PNG or JPEG picture (KTX2 or WebP only) is left out");
            return {};
        }
        std::string kind = image->mime_type ? image->mime_type : "";
        if (image->uri && std::strncmp(image->uri, "data:", 5) != 0) {
            kind += image->uri;
        }
        for (char& c : kind) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        if (kind.find("webp") != std::string::npos || kind.find("ktx2") != std::string::npos) {
            warn(who + "a KTX2 or WebP picture is left out");
            return {};
        }
        const std::size_t k = index_of(image);
        if (k >= out.images.size() || (out.images[k].uri.empty() && out.images[k].data.empty())) {
            warn(who + "a map whose picture could not be read is left out");
            return {};
        }
        const bool other_set = view.has_transform && view.transform.has_texcoord ? view.transform.texcoord != 0
                                                                                 : view.texcoord != 0;
        if (other_set) {
            warn(who + "a map uses another UV set than the first; the first is used");
        }
        const UvTransform transform = uv_transform_of(view);
        if (!used) {
            used = transform;
        } else if (!(*used == transform)) {
            warn(who + "the maps have different texture transforms; that of the base colour is used");
        }
        return {out.images[k].uri.empty() ? "#" + std::to_string(k) : out.images[k].uri, channel};
    }

    model::SurfaceMaterial surface(const cgltf_material& src, const std::string& name) {
        model::SurfaceMaterial s;
        const std::string who = "material " + name + ": ";
        std::optional<UvTransform> uv; // the base colour comes first
        const cgltf_pbr_metallic_roughness& pbr = src.pbr_metallic_roughness;
        const auto base_color = [&](const float* factor) {
            s.color = {srgb_of(clamped(factor[0], 0, 1, 1)), srgb_of(clamped(factor[1], 0, 1, 1)),
                       srgb_of(clamped(factor[2], 0, 1, 1)), clamped(factor[3], 0, 1, 1)};
        };
        // glTF's defaults, also for a material without pbrMetallicRoughness.
        s.roughness_value = 1;
        s.metallic_value = 1;
        if (src.has_pbr_specular_glossiness) {
            warn(who + "specular-glossiness is approximated (diffuse and glossiness only)");
            const cgltf_pbr_specular_glossiness& sg = src.pbr_specular_glossiness;
            s.base_color = map_of(sg.diffuse_texture, 0, who, uv);
            base_color(sg.diffuse_factor);
            const float gloss = clamped(sg.glossiness_factor, 0, 1, 1);
            s.metallic_value = 0;
            s.roughness = map_of(sg.specular_glossiness_texture, 'a', who, uv);
            if (s.roughness.empty()) {
                s.roughness_value = 1 - gloss;
            } else {
                // 1 - gloss * map, as the inverted map remapped to a range.
                s.roughness_value = 0.5f;
                s.gloss = true;
                s.roughness_min = 1 - gloss;
                s.roughness_max = 1;
            }
        } else if (src.has_pbr_metallic_roughness) {
            s.base_color = map_of(pbr.base_color_texture, 0, who, uv);
            base_color(pbr.base_color_factor);
            const float roughness = clamped(pbr.roughness_factor, 0, 1, 1);
            s.metallic_value = clamped(pbr.metallic_factor, 0, 1, 1);
            s.roughness = map_of(pbr.metallic_roughness_texture, 'g', who, uv);
            if (s.roughness.empty()) {
                s.roughness_value = roughness;
            } else {
                s.roughness_value = 0.5f;
                s.roughness_min = 0;
                s.roughness_max = roughness;
                s.metallic = {s.roughness.path, 'b'};
            }
        }

        s.normal = map_of(src.normal_texture, 0, who, uv);
        if (!s.normal.empty()) {
            s.normal_strength = clamped(src.normal_texture.scale, 0, 4, 1);
        }
        s.occlusion = map_of(src.occlusion_texture, 'r', who, uv);
        if (!s.occlusion.empty()) {
            s.occlusion_strength = clamped(src.occlusion_texture.scale, 0, 1, 1);
        }

        const Vec3 glow{clamped(src.emissive_factor[0], 0, 1, 0), clamped(src.emissive_factor[1], 0, 1, 0),
                        clamped(src.emissive_factor[2], 0, 1, 0)};
        const float brightest = std::max({glow.x, glow.y, glow.z});
        if (brightest > 0) {
            const float strength =
                src.has_emissive_strength ? clamped(src.emissive_strength.emissive_strength, 0, 100, 1) : 1.0f;
            s.emission = map_of(src.emissive_texture, 0, who, uv);
            s.emission_color = {srgb_of(glow.x / brightest), srgb_of(glow.y / brightest),
                                srgb_of(glow.z / brightest)};
            s.emission_strength = std::min(brightest * strength, 100.0f);
        }

        if (src.has_ior) {
            s.ior = clamped(src.ior.ior, 1, 3, 1.5f);
        }
        if (src.has_clearcoat) {
            const cgltf_clearcoat& coat = src.clearcoat;
            s.coat = clamped(coat.clearcoat_factor, 0, 1, 0);
            if (s.coat > 0) {
                s.coat_roughness = clamped(coat.clearcoat_roughness_factor, 0, 1, 0);
            }
            if (coat.clearcoat_texture.texture || coat.clearcoat_roughness_texture.texture ||
                coat.clearcoat_normal_texture.texture) {
                warn(who + "clearcoat textures are not imported");
            }
        }

        if (src.alpha_mode == cgltf_alpha_mode_mask) {
            s.alpha_mode = model::MaterialAlpha::Cutout;
            s.alpha_cutoff = clamped(src.alpha_cutoff, 0.01f, 1, 0.5f);
        } else if (src.alpha_mode == cgltf_alpha_mode_blend) {
            s.alpha_mode = model::MaterialAlpha::Blend;
        }
        if (src.has_transmission) {
            const float through = clamped(src.transmission.transmission_factor, 0, 1, 0);
            if (through > 0) {
                s.type = model::MaterialType::Glass;
                s.color.w = 1 - through;
                s.alpha_mode = model::MaterialAlpha::Blend;
            }
            if (src.transmission.transmission_texture.texture) {
                warn(who + "the transmission texture is not imported");
            }
        }

        if (uv) {
            s.uv_scale = uv->scale;
            s.uv_offset = uv->offset;
            s.rotation = uv->rotation;
        }

        const std::pair<bool, const char*> not_imported[] = {
            {src.unlit != 0, "KHR_materials_unlit"},
            {src.has_specular != 0, "KHR_materials_specular"},
            {src.has_sheen != 0, "KHR_materials_sheen"},
            {src.has_volume != 0, "KHR_materials_volume"},
            {src.has_iridescence != 0, "KHR_materials_iridescence"},
            {src.has_anisotropy != 0, "KHR_materials_anisotropy"},
            {src.has_dispersion != 0, "KHR_materials_dispersion"}};
        for (const auto& [present, extension] : not_imported) {
            if (present) {
                warn(who + extension + " is not imported");
            }
        }
        for (std::size_t i = 0; i < src.extensions_count; ++i) {
            if (src.extensions[i].name) {
                warn(who + src.extensions[i].name + " is not imported");
            }
        }
        return s;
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
        model::SurfaceMaterial plain; // glTF's default material
        plain.roughness_value = 1;
        plain.metallic_value = 1;
        out.surfaces.push_back(std::move(plain));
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
                                 const cgltf_accessor*, const cgltf_accessor*, const cgltf_accessor*,
                                 const cgltf_skin*, std::array<float, 16>>;
    std::map<SharedKey, std::uint32_t> shared;

    std::map<const cgltf_node*, std::uint32_t> bone_index;
    std::vector<const cgltf_node*> bone_nodes;
    std::vector<Mat4> rest_world_eng;
    Mat4 basis_to_eng = Mat4::identity();
    Mat4 basis_from_eng = Mat4::identity();
    bool has_skinning = false;

    Mat4 to_engine_mat(const Mat4& gltf_m) const {
        return mat4_mul(basis_to_eng, mat4_mul(gltf_m, basis_from_eng));
    }

    void collect_skins() {
        basis_to_eng = axes.to_engine_basis();
        basis_from_eng = axes.from_engine_basis();
        if (data.skins_count == 0) {
            return;
        }
        std::set<std::string> used_names;
        for (std::size_t s = 0; s < data.skins_count; ++s) {
            const cgltf_skin& sk = data.skins[s];
            for (std::size_t j = 0; j < sk.joints_count; ++j) {
                const cgltf_node* jn = sk.joints[j];
                if (!jn) {
                    continue;
                }
                joints.insert(jn);
                if (bone_index.contains(jn)) {
                    continue;
                }
                if (bone_nodes.size() >= kMaxBones) {
                    warn("more than " + std::to_string(kMaxBones) + " bones: the rest are ignored");
                    continue;
                }
                const auto idx = static_cast<std::uint32_t>(bone_nodes.size());
                bone_index[jn] = idx;
                bone_nodes.push_back(jn);
                std::string name = jn->name && *jn->name ? jn->name : "bone" + std::to_string(idx);
                if (!used_names.insert(name).second) {
                    name += "_" + std::to_string(idx);
                    used_names.insert(name);
                }
                model::MeshBone bone;
                bone.name = std::move(name);
                out.mesh.bones.push_back(std::move(bone));
            }
        }
        if (bone_nodes.empty()) {
            return;
        }
        std::vector<Mat4> rest_world_gltf(bone_nodes.size(), Mat4::identity());
        rest_world_eng.resize(bone_nodes.size(), Mat4::identity());
        for (std::size_t b = 0; b < bone_nodes.size(); ++b) {
            const cgltf_node* p = bone_nodes[b]->parent;
            while (p) {
                if (const auto it = bone_index.find(p); it != bone_index.end()) {
                    out.mesh.bones[b].parent = static_cast<std::int32_t>(it->second);
                    break;
                }
                p = p->parent;
            }
            Matrix w{};
            cgltf_node_transform_world(bone_nodes[b], w.m.data());
            bool ok = true;
            for (const float v : w.m) {
                if (!std::isfinite(v)) {
                    ok = false;
                    break;
                }
            }
            rest_world_gltf[b] = ok ? from_column_major(w.m) : Mat4::identity();
            rest_world_eng[b] = to_engine_mat(rest_world_gltf[b]);
        }
        for (std::size_t b = 0; b < bone_nodes.size(); ++b) {
            const std::int32_t p = out.mesh.bones[b].parent;
            const Mat4 local_gltf =
                p >= 0 ? mat4_mul(mat4_inverse(rest_world_gltf[static_cast<std::size_t>(p)]), rest_world_gltf[b])
                       : rest_world_gltf[b];
            out.mesh.bones[b].transform = to_engine_mat(local_gltf);
        }
    }

    static bool sample_channel_vec(const cgltf_animation_sampler& sampler, float t, std::size_t comps, float* out_v) {
        const cgltf_accessor* in = sampler.input;
        const cgltf_accessor* out_acc = sampler.output;
        if (!in || !out_acc || in->count == 0 || out_acc->count == 0) {
            return false;
        }
        const bool cubic = sampler.interpolation == cgltf_interpolation_type_cubic_spline;
        const std::size_t stride = cubic ? 3 : 1;
        if (out_acc->count < in->count * stride) {
            return false;
        }
        auto read_time = [&](std::size_t k) {
            float v = 0;
            cgltf_accessor_read_float(in, k, &v, 1);
            return std::isfinite(v) ? v : 0.0f;
        };
        auto read_val = [&](std::size_t k, std::size_t offset, float* dst) {
            cgltf_accessor_read_float(out_acc, k * stride + offset, dst, comps);
            for (std::size_t c = 0; c < comps; ++c) {
                if (!std::isfinite(dst[c])) {
                    dst[c] = 0;
                }
            }
        };
        const std::size_t n = in->count;
        const float t_first = read_time(0);
        if (n == 1 || t <= t_first) {
            read_val(0, cubic ? 1 : 0, out_v);
            return true;
        }
        const float t_last = read_time(n - 1);
        if (t >= t_last) {
            read_val(n - 1, cubic ? 1 : 0, out_v);
            return true;
        }
        std::size_t lo = 0, hi = n - 1;
        while (lo + 1 < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (read_time(mid) <= t) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        const float ta = read_time(lo);
        const float tb = read_time(hi);
        const float dt = tb - ta;
        const float u = dt > 1e-9f ? std::clamp((t - ta) / dt, 0.0f, 1.0f) : 0.0f;
        if (sampler.interpolation == cgltf_interpolation_type_step || u <= 0.0f) {
            read_val(lo, cubic ? 1 : 0, out_v);
            return true;
        }
        float a[4]{}, b[4]{};
        read_val(lo, cubic ? 1 : 0, a);
        read_val(hi, cubic ? 1 : 0, b);
        if (cubic) {
            float tan_a[4]{}, tan_b[4]{};
            read_val(lo, 2, tan_a);
            read_val(hi, 0, tan_b);
            const float u2 = u * u, u3 = u2 * u;
            const float h00 = 2 * u3 - 3 * u2 + 1;
            const float h10 = u3 - 2 * u2 + u;
            const float h01 = -2 * u3 + 3 * u2;
            const float h11 = u3 - u2;
            for (std::size_t c = 0; c < comps; ++c) {
                out_v[c] = h00 * a[c] + h10 * dt * tan_a[c] + h01 * b[c] + h11 * dt * tan_b[c];
            }
            if (comps == 4) {
                const Vec4 q = quat_normalize({out_v[0], out_v[1], out_v[2], out_v[3]});
                out_v[0] = q.x;
                out_v[1] = q.y;
                out_v[2] = q.z;
                out_v[3] = q.w;
            }
            return true;
        }
        if (comps == 4) {
            const Vec4 q = quat_slerp({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, u);
            out_v[0] = q.x;
            out_v[1] = q.y;
            out_v[2] = q.z;
            out_v[3] = q.w;
        } else {
            for (std::size_t c = 0; c < comps; ++c) {
                out_v[c] = a[c] + (b[c] - a[c]) * u;
            }
        }
        return true;
    }

    void import_animations() {
        if (data.animations_count == 0) {
            return;
        }
        if (bone_nodes.empty()) {
            warn("animations without a skin are not imported");
            return;
        }
        // Collect all nodes on the ancestor paths of bones so animated ancestors work too.
        std::set<const cgltf_node*> relevant;
        for (const cgltf_node* bn : bone_nodes) {
            for (const cgltf_node* p = bn; p; p = p->parent) {
                if (!relevant.insert(p).second) {
                    break;
                }
            }
        }
        // Topological order of relevant nodes (parents before children).
        std::vector<const cgltf_node*> ordered;
        ordered.reserve(relevant.size());
        std::set<const cgltf_node*> placed;
        auto place = [&](auto&& self, const cgltf_node* n, int depth) -> void {
            if (!n || depth > kMaxDepth || placed.contains(n)) {
                return;
            }
            if (n->parent && relevant.contains(n->parent)) {
                self(self, n->parent, depth + 1);
            }
            placed.insert(n);
            ordered.push_back(n);
        };
        for (const cgltf_node* n : relevant) {
            place(place, n, 0);
        }
        std::map<const cgltf_node*, std::size_t> rel_idx;
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            rel_idx[ordered[i]] = i;
        }
        struct RestTrs {
            Vec3 t;
            Vec4 q;
            Vec3 s;
        };
        std::vector<RestTrs> rest_trs(ordered.size());
        for (std::size_t i = 0; i < ordered.size(); ++i) {
            node_rest_trs(*ordered[i], rest_trs[i].t, rest_trs[i].q, rest_trs[i].s);
        }

        const std::size_t anim_count = std::min<std::size_t>(data.animations_count, kMaxAnimations);
        if (data.animations_count > kMaxAnimations) {
            warn("more than " + std::to_string(kMaxAnimations) + " animations: the rest are ignored");
        }
        std::size_t samples_left = kMaxAnimSamples;
        std::size_t transforms_left = kMaxAnimTransforms;
        for (std::size_t ai = 0; ai < anim_count; ++ai) {
            const cgltf_animation& anim = data.animations[ai];
            std::vector<const cgltf_animation_channel*> chans;
            std::vector<float> times;
            std::set<std::pair<const cgltf_node*, int>> targets;
            std::set<const cgltf_accessor*> inputs;
            bool too_long = false;
            for (std::size_t ci = 0; ci < anim.channels_count; ++ci) {
                const cgltf_animation_channel& ch = anim.channels[ci];
                if (!ch.target_node || !ch.sampler || !ch.sampler->input || !relevant.contains(ch.target_node)) {
                    continue;
                }
                if (ch.target_path != cgltf_animation_path_type_translation &&
                    ch.target_path != cgltf_animation_path_type_rotation &&
                    ch.target_path != cgltf_animation_path_type_scale) {
                    continue;
                }
                if (!targets.insert({ch.target_node, static_cast<int>(ch.target_path)}).second) {
                    continue; // a second channel for one target is not valid
                }
                chans.push_back(&ch);
                const cgltf_accessor* in = ch.sampler->input;
                if (!inputs.insert(in).second) {
                    continue;
                }
                if (in->count > samples_left) {
                    too_long = true;
                    break;
                }
                samples_left -= in->count;
                for (std::size_t k = 0; k < in->count; ++k) {
                    float t = 0;
                    if (cgltf_accessor_read_float(in, k, &t, 1) && std::isfinite(t) && t >= 0.0f) {
                        times.push_back(t);
                    }
                }
            }
            if (too_long) {
                warn("too much animation data: an animation is ignored");
                continue;
            }
            if (chans.empty() || times.empty()) {
                continue;
            }
            std::sort(times.begin(), times.end());
            std::vector<float> unique_times;
            unique_times.reserve(std::min<std::size_t>(times.size(), kMaxAnimKeys));
            if (times.front() > 0.0005f) {
                unique_times.push_back(0.0f);
            }
            for (const float t : times) {
                if (unique_times.empty() || t - unique_times.back() >= 0.0005f) {
                    unique_times.push_back(t);
                }
            }
            if (unique_times.size() > kMaxAnimKeys) {
                warn("animation has more than " + std::to_string(kMaxAnimKeys) + " keys: resampled");
                const float duration = unique_times.back();
                unique_times.resize(kMaxAnimKeys);
                for (std::size_t k = 0; k < kMaxAnimKeys; ++k) {
                    unique_times[k] = duration * static_cast<float>(k) / static_cast<float>(kMaxAnimKeys - 1);
                }
            }

            const std::size_t transforms = unique_times.size() * bone_nodes.size();
            if (transforms > transforms_left) {
                warn("too much animation data: the remaining animations are ignored");
                break;
            }
            transforms_left -= transforms;

            model::AnimationClip clip;
            clip.name = anim.name && *anim.name ? anim.name : "clip" + std::to_string(ai);
            clip.key_times_ms.reserve(unique_times.size());
            clip.key_bounds.assign(unique_times.size(), out.mesh.bounds);
            clip.tracks.resize(bone_nodes.size());
            for (std::size_t b = 0; b < bone_nodes.size(); ++b) {
                clip.tracks[b].bone = out.mesh.bones[b].name;
                clip.tracks[b].local_transforms.reserve(unique_times.size());
            }

            std::vector<RestTrs> cur_trs(ordered.size());
            std::vector<Mat4> world_gltf(ordered.size());
            for (const float t : unique_times) {
                const double ms = std::clamp(static_cast<double>(t) * 1000.0, 0.0,
                                             static_cast<double>(std::numeric_limits<std::uint32_t>::max()));
                const auto ms_u32 = static_cast<std::uint32_t>(ms + 0.5);
                clip.key_times_ms.push_back(clip.key_times_ms.empty() ? 0u
                                                                      : std::max(clip.key_times_ms.back(), ms_u32));
                cur_trs = rest_trs;
                for (const cgltf_animation_channel* ch : chans) {
                    const std::size_t idx = rel_idx[ch->target_node];
                    float v[4]{};
                    if (ch->target_path == cgltf_animation_path_type_translation &&
                        sample_channel_vec(*ch->sampler, t, 3, v)) {
                        cur_trs[idx].t = {v[0], v[1], v[2]};
                    } else if (ch->target_path == cgltf_animation_path_type_rotation &&
                               sample_channel_vec(*ch->sampler, t, 4, v)) {
                        cur_trs[idx].q = {v[0], v[1], v[2], v[3]};
                    } else if (ch->target_path == cgltf_animation_path_type_scale &&
                               sample_channel_vec(*ch->sampler, t, 3, v)) {
                        cur_trs[idx].s = {v[0], v[1], v[2]};
                    }
                }
                for (std::size_t i = 0; i < ordered.size(); ++i) {
                    const Mat4 local = mat4_from_trs(cur_trs[i].t, cur_trs[i].q, cur_trs[i].s);
                    const cgltf_node* parent = ordered[i]->parent;
                    if (parent && rel_idx.contains(parent)) {
                        world_gltf[i] = mat4_mul(world_gltf[rel_idx[parent]], local);
                    } else {
                        world_gltf[i] = local;
                    }
                }
                for (std::size_t b = 0; b < bone_nodes.size(); ++b) {
                    const Mat4& wb = world_gltf[rel_idx[bone_nodes[b]]];
                    const std::int32_t p = out.mesh.bones[b].parent;
                    const Mat4 local_gltf =
                        p >= 0 ? mat4_mul(mat4_inverse(world_gltf[rel_idx[bone_nodes[static_cast<std::size_t>(p)]]]), wb)
                               : wb;
                    clip.tracks[b].local_transforms.push_back(to_engine_mat(local_gltf));
                }
            }
            out.animations.clips.push_back(std::move(clip));
        }
    }

    void primitive(const cgltf_primitive& p, const Matrix& world, const cgltf_skin* skin) {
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
        const cgltf_accessor* joints_attr = skin ? attribute(p, cgltf_attribute_type_joints, 0) : nullptr;
        const cgltf_accessor* weights_attr = skin ? attribute(p, cgltf_attribute_type_weights, 0) : nullptr;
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
        if (joints_attr && (joints_attr->type != cgltf_type_vec4 || joints_attr->count != position->count)) {
            joints_attr = nullptr;
        }
        if (weights_attr && (weights_attr->type != cgltf_type_vec4 || weights_attr->count != position->count)) {
            weights_attr = nullptr;
        }
        const bool skinned_prim = skin && joints_attr && weights_attr && !bone_nodes.empty();

        std::array<float, 16> world_key{};
        if (!skinned_prim) {
            std::copy(world.m.begin(), world.m.begin() + 16, world_key.begin());
        }
        const SharedKey key{position, normal, uv, color, joints_attr, weights_attr,
                            skinned_prim ? skin : nullptr, world_key};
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
        const std::size_t triangle_count = p.type == cgltf_primitive_type_triangles
                                               ? index_count / 3
                                               : (index_count < 2 ? 0 : index_count - 2);
        if (out.mesh.triangles.size() + triangle_count > kMaxTriangles) {
            warn("the model has more than " + std::to_string(kMaxTriangles) + " triangles: the rest is left out");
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
        float determinant = 1;
        const auto cofactors = normal_matrix(world, determinant);
        const bool mirrored = !skinned_prim && determinant < 0;
        const bool fresh = known == shared.end();
        const std::uint32_t base = fresh ? static_cast<std::uint32_t>(out.mesh.vertices.size()) : known->second;
        if (fresh) {
            shared.emplace(key, base);
        }

        // Prepare inverse bind matrices for this skin if skinned.
        std::vector<Matrix> ibms;
        std::vector<std::array<float, 9>> ibm_cof;
        std::vector<bool> ibm_mirrored;
        if (fresh && skinned_prim) {
            has_skinning = true;
            ibms.resize(skin->joints_count);
            ibm_cof.resize(skin->joints_count);
            ibm_mirrored.resize(skin->joints_count, false);
            for (std::size_t j = 0; j < skin->joints_count; ++j) {
                Matrix m{};
                m.m = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                if (skin->inverse_bind_matrices && j < skin->inverse_bind_matrices->count) {
                    float raw[16]{};
                    if (cgltf_accessor_read_float(skin->inverse_bind_matrices, j, raw, 16)) {
                        bool ok = true;
                        for (const float v : raw) {
                            if (!std::isfinite(v)) {
                                ok = false;
                                break;
                            }
                        }
                        if (ok) {
                            std::copy(raw, raw + 16, m.m.begin());
                        }
                    }
                }
                ibms[j] = m;
                float det = 1;
                ibm_cof[j] = normal_matrix(m, det);
                ibm_mirrored[j] = det < 0;
            }
        }

        for (std::size_t v = 0; fresh && v < position->count; ++v) {
            float f[4] = {0, 0, 0, 0};
            Vec3 p_mesh{};
            if (cgltf_accessor_read_float(position, v, f, 3) && std::isfinite(f[0]) && std::isfinite(f[1]) &&
                std::isfinite(f[2])) {
                p_mesh = {f[0], f[1], f[2]};
            }
            Vec3 n_mesh{};
            bool has_n = false;
            if (normal && cgltf_accessor_read_float(normal, v, f, 3) && std::isfinite(f[0]) &&
                std::isfinite(f[1]) && std::isfinite(f[2])) {
                n_mesh = {f[0], f[1], f[2]};
                has_n = true;
            }
            model::MeshVertex vertex;
            if (skinned_prim) {
                cgltf_uint ju[4] = {0, 0, 0, 0};
                float wf[4] = {0, 0, 0, 0};
                cgltf_accessor_read_uint(joints_attr, v, ju, 4);
                cgltf_accessor_read_float(weights_attr, v, wf, 4);
                std::vector<model::SkinInfluence> infs;
                float total_w = 0;
                for (int k = 0; k < 4; ++k) {
                    if (!std::isfinite(wf[k]) || wf[k] <= 0 || ju[k] >= skin->joints_count) {
                        continue;
                    }
                    const auto bit = bone_index.find(skin->joints[ju[k]]);
                    if (bit == bone_index.end()) {
                        continue;
                    }
                    const Vec3 lp = axes.position(transform_point(ibms[ju[k]], p_mesh.x, p_mesh.y, p_mesh.z));
                    Vec3 ln{};
                    if (has_n) {
                        const auto& cof = ibm_cof[ju[k]];
                        Vec3 n = {cof[0] * n_mesh.x + cof[1] * n_mesh.y + cof[2] * n_mesh.z,
                                  cof[3] * n_mesh.x + cof[4] * n_mesh.y + cof[5] * n_mesh.z,
                                  cof[6] * n_mesh.x + cof[7] * n_mesh.y + cof[8] * n_mesh.z};
                        if (ibm_mirrored[ju[k]]) {
                            n = {-n.x, -n.y, -n.z};
                        }
                        ln = normalized(axes.direction(n));
                    }
                    infs.push_back({bit->second, wf[k], lp, ln});
                    total_w += wf[k];
                }
                if (total_w > 0) {
                    std::stable_sort(infs.begin(), infs.end(),
                                     [](const auto& a, const auto& b) { return a.weight > b.weight; });
                    Vec3 posed_p{}, posed_n{};
                    for (auto& inf : infs) {
                        inf.weight /= total_w;
                        const Vec3 wp = mat4_point(rest_world_eng[inf.bone], inf.local_position);
                        const Vec3 wn = mat4_dir(rest_world_eng[inf.bone], inf.local_normal);
                        posed_p = {posed_p.x + inf.weight * wp.x, posed_p.y + inf.weight * wp.y,
                                   posed_p.z + inf.weight * wp.z};
                        posed_n = {posed_n.x + inf.weight * wn.x, posed_n.y + inf.weight * wn.y,
                                   posed_n.z + inf.weight * wn.z};
                    }
                    vertex.position = posed_p;
                    vertex.normal = normalized(posed_n);
                } else {
                    vertex.position = axes.position(p_mesh);
                    vertex.normal = normalized(axes.direction(n_mesh));
                }
                if (out.mesh.skin.size() < out.mesh.vertices.size()) {
                    out.mesh.skin.resize(out.mesh.vertices.size());
                }
                out.mesh.skin.push_back(std::move(infs));
            } else {
                const Vec3 w = transform_point(world, p_mesh.x, p_mesh.y, p_mesh.z);
                vertex.position = axes.position(w);
                if (has_n) {
                    Vec3 n = {cofactors[0] * n_mesh.x + cofactors[1] * n_mesh.y + cofactors[2] * n_mesh.z,
                              cofactors[3] * n_mesh.x + cofactors[4] * n_mesh.y + cofactors[5] * n_mesh.z,
                              cofactors[6] * n_mesh.x + cofactors[7] * n_mesh.y + cofactors[8] * n_mesh.z};
                    if (mirrored) {
                        n = {-n.x, -n.y, -n.z}; // the cofactors of a mirror point inwards
                    }
                    vertex.normal = normalized(axes.direction(n));
                }
                if (has_skinning) {
                    out.mesh.skin.emplace_back();
                }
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
            const auto first = out.mesh.triangles.size();
            for (std::size_t i = 0; i < n.mesh->primitives_count; ++i) {
                primitive(n.mesh->primitives[i], world, n.skin);
            }
            const auto count = out.mesh.triangles.size() - first;
            if (count) {
                const char* name = n.name && *n.name ? n.name : n.mesh->name;
                const Vec3 origin = axes.position({world.m[12], world.m[13], world.m[14]});
                out.mesh.nodes.push_back(
                    {name && *name ? name : "mesh" + std::to_string(out.mesh.nodes.size()), origin,
                     static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(count)});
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
        collect_skins();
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
        if (has_skinning) {
            out.mesh.skin.resize(out.mesh.vertices.size());
        } else {
            // No mesh uses the skins: import_animations goes by bone_nodes, so both lists go.
            out.mesh.bones.clear();
            out.mesh.skin.clear();
            bone_nodes.clear();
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
        if (mesh.nodes.size() > model::kMaxMeshChildren || mesh.nodes.size() * mesh.bones.size() > 65536) {
            warn("too many mesh nodes or skeleton copies for independent children; keeping one model");
            mesh.nodes.clear();
        }
        import_animations();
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
    // Validate GLB chunk alignment before cgltf_parse so corrupted chunk lengths never cause
    // unaligned 32-bit loads inside cgltf_parse_glb.
    if (bytes.size() >= 12 && bytes[0] == 'g' && bytes[1] == 'l' && bytes[2] == 'T' && bytes[3] == 'F') {
        auto u32 = [&](std::size_t off) {
            return static_cast<std::uint32_t>(bytes[off]) | (static_cast<std::uint32_t>(bytes[off + 1]) << 8) |
                   (static_cast<std::uint32_t>(bytes[off + 2]) << 16) | (static_cast<std::uint32_t>(bytes[off + 3]) << 24);
        };
        if (bytes.size() < 20) {
            return make_error("the file is too short or cut off");
        }
        const std::uint32_t total = u32(8);
        if (total < 20 || total > bytes.size() || total % 4 != 0) {
            return make_error("not valid glTF (misaligned or truncated GLB)");
        }
        std::size_t off = 12;
        while (off < bytes.size()) {
            if (off + 8 > bytes.size()) {
                return make_error("the file is too short or cut off");
            }
            const std::uint32_t len = u32(off);
            if (len % 4 != 0 || len > bytes.size() - (off + 8)) {
                return make_error("not valid glTF (misaligned or truncated GLB chunk)");
            }
            off += 8 + len;
        }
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
    // cgltf allocates what a buffer claims before it decodes a data URI.
    std::size_t buffer_bytes = 0;
    for (std::size_t i = 0; i < data->buffers_count; ++i) {
        if (data->buffers[i].size > kMaxFileBytes - buffer_bytes) {
            return make_error("not valid glTF (the buffers are too big)");
        }
        buffer_bytes += data->buffers[i].size;
    }
    // Counts are checked before anything loops over or allocates them.
    for (std::size_t i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor& a = data->accessors[i];
        const std::size_t limit = a.buffer_view ? 3 * kMaxTriangles : a.is_sparse ? kMaxVertices : kMaxUnbackedCount;
        if (a.count > limit || (a.is_sparse && a.sparse.count > a.count)) {
            return make_error("not valid glTF (an accessor is too big)");
        }
    }
    if (const cgltf_result r = cgltf_load_buffers(&options, data.get(), ""); r != cgltf_result_success) {
        return make_error(describe(r));
    }
    // Enforce glTF 2.0 §3.6.2.4 component alignment BEFORE cgltf_validate so neither cgltf_validate
    // nor cgltf_accessor_read_* ever does misaligned loads on damaged files.
    for (std::size_t i = 0; i < data->accessors_count; ++i) {
        const cgltf_accessor& a = data->accessors[i];
        const std::size_t align = cgltf_component_size(a.component_type);
        if (align > 1 && a.buffer_view) {
            const std::size_t off = a.buffer_view->offset + a.offset;
            const std::size_t stride = a.buffer_view->stride ? a.buffer_view->stride : a.stride;
            const auto base = reinterpret_cast<std::uintptr_t>(a.buffer_view->buffer ? a.buffer_view->buffer->data : nullptr);
            if ((base + off) % align != 0 || stride % align != 0) {
                return make_error("not valid glTF (misaligned accessor)");
            }
        }
        // cgltf_validate reads sparse indices too.
        if (a.is_sparse) {
            const auto misaligned = [](const cgltf_buffer_view* view, std::size_t offset,
                                       cgltf_component_type type) {
                const std::size_t size = cgltf_component_size(type);
                if (size <= 1 || !view || !view->buffer) {
                    return false;
                }
                const auto base = reinterpret_cast<std::uintptr_t>(view->buffer->data);
                return (base + view->offset + offset) % size != 0;
            };
            if (misaligned(a.sparse.indices_buffer_view, a.sparse.indices_byte_offset,
                           a.sparse.indices_component_type) ||
                misaligned(a.sparse.values_buffer_view, a.sparse.values_byte_offset, a.component_type)) {
                return make_error("not valid glTF (misaligned sparse accessor)");
            }
        }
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

bool has_pbr(const model::SurfaceMaterial& s) {
    // Any map besides the base colour.
    if (!s.normal.empty() || !s.roughness.empty() || !s.metallic.empty() || !s.height.empty() ||
        !s.occlusion.empty() || !s.alpha.empty() || !s.emission.empty()) {
        return true;
    }
    // Values a file without settings does not have. glTF's factors default to 1 and 1; write_glb writes
    // metallic 0 alone, so a model converted by us stays plain. So do Blender's own defaults (0 and 0.5):
    // nobody chose them, and models made before materials existed keep their look.
    const bool untouched = s.metallic_value == 0 && std::abs(s.roughness_value - 0.5f) < 0.001f;
    if (s.metallic_value < 1 && s.roughness_value < 1 && !untouched) {
        return true;
    }
    return s.type != model::MaterialType::Standard || s.coat > 0 || s.emission_strength > 0 || s.ior != 1.5f ||
           !s.layers.empty();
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

std::string number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.9g", static_cast<double>(v));
    return buf;
}

void put_u16(Bytes& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v & 0xffu));
    b.push_back(static_cast<std::uint8_t>((v >> 8) & 0xffu));
}

bool equal_ascii_ci(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        auto lo = [](unsigned char c) { return c >= 'A' && c <= 'Z' ? static_cast<unsigned char>(c + 32) : c; };
        if (lo(static_cast<unsigned char>(a[i])) != lo(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

} // namespace

Result<Bytes> write_glb(const model::Mesh& mesh, const ImportSettings& settings,
                        const model::SkeletalAnimationSet* animations) {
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
    const bool skinned = !mesh.bones.empty() && !mesh.skin.empty();
    if (skinned && mesh.bones.size() > kMaxBones) {
        return make_error("too many bones to export");
    }
    const Axes axes{settings.scale, settings.y_up};
    const Mat4 basis_to_eng = axes.to_engine_basis();
    const Mat4 basis_from_eng = axes.from_engine_basis();
    const auto to_gltf_mat = [&](const Mat4& eng) { return mat4_mul(basis_from_eng, mat4_mul(eng, basis_to_eng)); };
    const float s = settings.scale;
    const auto to_gltf = [&](Vec3 v) {
        return settings.y_up ? Vec3{v.x / s, v.z / s, -v.y / s} : Vec3{v.x / s, v.y / s, v.z / s};
    };
    const auto direction = [&](Vec3 v) { return settings.y_up ? Vec3{v.x, v.z, -v.y} : v; };

    // Compute bind-pose bone transforms if skinned.
    std::vector<Mat4> bind_local_eng, bind_world_eng, bind_local_gltf, bind_ibm_gltf;
    if (skinned) {
        const std::size_t nb = mesh.bones.size();
        bind_local_eng.resize(nb, Mat4::identity());
        for (std::size_t b = 0; b < nb; ++b) {
            bind_local_eng[b] = mesh.bones[b].transform;
        }
        if (animations && !animations->clips.empty()) {
            const auto& clip = animations->clips.front();
            for (std::size_t b = 0; b < nb; ++b) {
                for (const auto& tr : clip.tracks) {
                    if (equal_ascii_ci(tr.bone, mesh.bones[b].name) && !tr.local_transforms.empty()) {
                        bind_local_eng[b] = tr.local_transforms.front();
                        break;
                    }
                }
            }
        }
        bind_world_eng.resize(nb, Mat4::identity());
        std::vector<std::uint8_t> done(nb, 0);
        auto resolve = [&](auto&& self, std::size_t b, int depth) -> void {
            if (done[b] || depth > kMaxDepth) {
                return;
            }
            done[b] = 1;
            const std::int32_t p = mesh.bones[b].parent;
            if (p >= 0 && static_cast<std::size_t>(p) < nb && static_cast<std::size_t>(p) != b) {
                self(self, static_cast<std::size_t>(p), depth + 1);
                bind_world_eng[b] = mat4_mul(bind_world_eng[static_cast<std::size_t>(p)], bind_local_eng[b]);
            } else {
                bind_world_eng[b] = bind_local_eng[b];
            }
        };
        for (std::size_t b = 0; b < nb; ++b) {
            resolve(resolve, b, 0);
        }
        bind_local_gltf.resize(nb);
        bind_ibm_gltf.resize(nb);
        for (std::size_t b = 0; b < nb; ++b) {
            const Mat4 wg = to_gltf_mat(bind_world_eng[b]);
            bind_ibm_gltf[b] = mat4_inverse(wg);
            const std::int32_t p = mesh.bones[b].parent;
            if (p >= 0 && static_cast<std::size_t>(p) < nb && static_cast<std::size_t>(p) != b) {
                bind_local_gltf[b] = mat4_mul(mat4_inverse(to_gltf_mat(bind_world_eng[static_cast<std::size_t>(p)])), wg);
            } else {
                bind_local_gltf[b] = wg;
            }
        }
    }

    // Prepare posed positions/normals and per-vertex joint/weight arrays for skinned export.
    std::vector<Vec3> out_pos(mesh.vertices.size());
    std::vector<Vec3> out_norm(mesh.vertices.size());
    std::vector<std::array<std::uint16_t, 4>> out_joints;
    std::vector<std::array<float, 4>> out_weights;
    if (skinned) {
        out_joints.resize(mesh.vertices.size(), {0, 0, 0, 0});
        out_weights.resize(mesh.vertices.size(), {0, 0, 0, 0});
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            std::vector<const model::SkinInfluence*> infs;
            if (i < mesh.skin.size()) {
                for (const auto& inf : mesh.skin[i]) {
                    if (inf.bone < mesh.bones.size() && inf.weight > 0 && std::isfinite(inf.weight)) {
                        infs.push_back(&inf);
                    }
                }
            }
            std::stable_sort(infs.begin(), infs.end(),
                             [](const auto* a, const auto* b) { return a->weight > b->weight; });
            if (infs.size() > 4) {
                infs.resize(4);
            }
            float total = 0;
            for (const auto* inf : infs) {
                total += inf->weight;
            }
            if (infs.empty() || total <= 0) {
                out_pos[i] = to_gltf(mesh.vertices[i].position);
                out_norm[i] = direction(mesh.vertices[i].normal);
                out_weights[i][0] = 1.0f;
                continue;
            }
            Vec3 p_eng{}, n_eng{};
            for (std::size_t k = 0; k < infs.size(); ++k) {
                const float w = infs[k]->weight / total;
                out_joints[i][k] = static_cast<std::uint16_t>(infs[k]->bone);
                out_weights[i][k] = w;
                const Vec3 wp = mat4_point(bind_world_eng[infs[k]->bone], infs[k]->local_position);
                const Vec3 wn = mat4_dir(bind_world_eng[infs[k]->bone], infs[k]->local_normal);
                p_eng = {p_eng.x + w * wp.x, p_eng.y + w * wp.y, p_eng.z + w * wp.z};
                n_eng = {n_eng.x + w * wn.x, n_eng.y + w * wn.y, n_eng.z + w * wn.z};
            }
            out_pos[i] = to_gltf(p_eng);
            out_norm[i] = direction(normalized(n_eng));
        }
    } else {
        for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
            out_pos[i] = to_gltf(mesh.vertices[i].position);
            out_norm[i] = direction(mesh.vertices[i].normal);
        }
    }

    Bytes bin;
    struct View {
        std::size_t offset, length;
        int target; // 0 = omit target
    };
    std::vector<View> views;
    struct Accessor {
        std::size_t view;
        int component_type;
        std::size_t count;
        std::string type;
        bool normalized = false;
        std::string min_max; // optional ,"min":[...],"max":[...]
    };
    std::vector<Accessor> accessors;
    const auto begin_view = [&] {
        pad4(bin, 0);
        return bin.size();
    };
    const auto add_view = [&](std::size_t at, int target) {
        views.push_back({at, bin.size() - at, target});
        return views.size() - 1;
    };
    const auto add_accessor = [&](std::size_t view, int ct, std::size_t cnt, std::string type, bool norm = false,
                                  std::string min_max = {}) {
        accessors.push_back({view, ct, cnt, std::move(type), norm, std::move(min_max)});
        return accessors.size() - 1;
    };

    // Positions, normals, UVs, colours, joints, weights.
    Vec3 lo = out_pos[0], hi = lo;
    std::size_t at = begin_view();
    for (const Vec3& p : out_pos) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
        put_f32(bin, p.x);
        put_f32(bin, p.y);
        put_f32(bin, p.z);
    }
    const std::size_t acc_pos =
        add_accessor(add_view(at, 34962), 5126, mesh.vertices.size(), "VEC3", false,
                     ",\"min\":[" + number(lo.x) + "," + number(lo.y) + "," + number(lo.z) + "],\"max\":[" +
                         number(hi.x) + "," + number(hi.y) + "," + number(hi.z) + "]");
    at = begin_view();
    for (const Vec3& n : out_norm) {
        put_f32(bin, n.x);
        put_f32(bin, n.y);
        put_f32(bin, n.z);
    }
    const std::size_t acc_norm = add_accessor(add_view(at, 34962), 5126, mesh.vertices.size(), "VEC3");
    at = begin_view();
    for (const model::MeshVertex& v : mesh.vertices) {
        put_f32(bin, v.uv.x);
        put_f32(bin, v.uv.y);
    }
    const std::size_t acc_uv = add_accessor(add_view(at, 34962), 5126, mesh.vertices.size(), "VEC2");
    const bool colors = mesh.vertex_colors.size() == mesh.vertices.size();
    std::size_t acc_color = 0;
    if (colors) {
        at = begin_view();
        for (const std::uint32_t c : mesh.vertex_colors) {
            bin.push_back(static_cast<std::uint8_t>(c >> 16));
            bin.push_back(static_cast<std::uint8_t>(c >> 8));
            bin.push_back(static_cast<std::uint8_t>(c));
            bin.push_back(static_cast<std::uint8_t>(c >> 24));
        }
        acc_color = add_accessor(add_view(at, 34962), 5121, mesh.vertices.size(), "VEC4", true);
    }
    std::size_t acc_joints = 0, acc_weights = 0, acc_ibm = 0;
    if (skinned) {
        at = begin_view();
        for (const auto& j : out_joints) {
            for (const std::uint16_t idx : j) {
                put_u16(bin, idx);
            }
        }
        acc_joints = add_accessor(add_view(at, 34962), 5123, mesh.vertices.size(), "VEC4");
        at = begin_view();
        for (const auto& w : out_weights) {
            for (const float f : w) {
                put_f32(bin, f);
            }
        }
        acc_weights = add_accessor(add_view(at, 34962), 5126, mesh.vertices.size(), "VEC4");
        at = begin_view();
        for (const Mat4& ibm : bind_ibm_gltf) {
            for (const float f : to_column_major(ibm)) {
                put_f32(bin, f);
            }
        }
        acc_ibm = add_accessor(add_view(at, 0), 5126, mesh.bones.size(), "MAT4");
    }

    // One index list per material.
    const std::size_t material_count = std::max<std::size_t>(mesh.materials.size(), 1);
    std::vector<std::vector<std::uint32_t>> lists(material_count);
    for (const model::MeshTriangle& t : mesh.triangles) {
        auto& list = lists[std::min<std::size_t>(t.material, material_count - 1)];
        list.insert(list.end(), t.vertices.begin(), t.vertices.end());
    }
    struct Primitive {
        std::size_t acc, material;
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
        const std::size_t acc = add_accessor(add_view(at, 34963), 5125, lists[m].size(), "SCALAR");
        primitives.push_back({acc, m});
    }

    // Optional skeletal animations.
    struct AnimSamplerJson {
        std::size_t input, output;
    };
    struct AnimChannelJson {
        std::size_t sampler, node;
        std::string path;
    };
    struct AnimJson {
        std::string name;
        std::vector<AnimSamplerJson> samplers;
        std::vector<AnimChannelJson> channels;
    };
    std::vector<AnimJson> anims_json;
    if (skinned && animations) {
        for (const auto& clip : animations->clips) {
            if (clip.key_times_ms.empty()) {
                continue;
            }
            const std::size_t nk = clip.key_times_ms.size();
            at = begin_view();
            float t_min = static_cast<float>(clip.key_times_ms.front()) * 0.001f;
            float t_max = t_min;
            for (const std::uint32_t ms : clip.key_times_ms) {
                const float sec = static_cast<float>(ms) * 0.001f;
                t_min = std::min(t_min, sec);
                t_max = std::max(t_max, sec);
                put_f32(bin, sec);
            }
            const std::size_t acc_time = add_accessor(add_view(at, 0), 5126, nk, "SCALAR", false,
                                                      ",\"min\":[" + number(t_min) + "],\"max\":[" + number(t_max) + "]");
            AnimJson aj;
            aj.name = clip.name;
            for (std::size_t b = 0; b < mesh.bones.size(); ++b) {
                const model::BoneTrack* track = nullptr;
                for (const auto& tr : clip.tracks) {
                    if (equal_ascii_ci(tr.bone, mesh.bones[b].name) && tr.local_transforms.size() == nk) {
                        track = &tr;
                        break;
                    }
                }
                if (!track) {
                    continue;
                }
                std::vector<Vec3> ts(nk), ss(nk);
                std::vector<Vec4> qs(nk);
                for (std::size_t k = 0; k < nk; ++k) {
                    mat4_to_trs(to_gltf_mat(track->local_transforms[k]), ts[k], qs[k], ss[k]);
                }
                at = begin_view();
                for (const Vec3& v : ts) {
                    put_f32(bin, v.x);
                    put_f32(bin, v.y);
                    put_f32(bin, v.z);
                }
                const std::size_t acc_t = add_accessor(add_view(at, 0), 5126, nk, "VEC3");
                at = begin_view();
                for (const Vec4& q : qs) {
                    put_f32(bin, q.x);
                    put_f32(bin, q.y);
                    put_f32(bin, q.z);
                    put_f32(bin, q.w);
                }
                const std::size_t acc_r = add_accessor(add_view(at, 0), 5126, nk, "VEC4");
                at = begin_view();
                for (const Vec3& sc : ss) {
                    put_f32(bin, sc.x);
                    put_f32(bin, sc.y);
                    put_f32(bin, sc.z);
                }
                const std::size_t acc_s = add_accessor(add_view(at, 0), 5126, nk, "VEC3");
                const std::size_t node_id = 1 + b;
                aj.samplers.push_back({acc_time, acc_t});
                aj.channels.push_back({aj.samplers.size() - 1, node_id, "translation"});
                aj.samplers.push_back({acc_time, acc_r});
                aj.channels.push_back({aj.samplers.size() - 1, node_id, "rotation"});
                aj.samplers.push_back({acc_time, acc_s});
                aj.channels.push_back({aj.samplers.size() - 1, node_id, "scale"});
            }
            if (!aj.channels.empty()) {
                anims_json.push_back(std::move(aj));
            }
        }
    }
    pad4(bin, 0);

    // Build JSON.
    std::string scene_nodes = "0";
    std::vector<std::vector<std::size_t>> bone_children(skinned ? mesh.bones.size() : 0);
    if (skinned) {
        for (std::size_t b = 0; b < mesh.bones.size(); ++b) {
            const std::int32_t p = mesh.bones[b].parent;
            if (p >= 0 && static_cast<std::size_t>(p) < mesh.bones.size() && static_cast<std::size_t>(p) != b) {
                bone_children[static_cast<std::size_t>(p)].push_back(1 + b);
            } else {
                scene_nodes += "," + std::to_string(1 + b);
            }
        }
    }
    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"OpenEmery\"},\"scene\":0,"
                       "\"scenes\":[{\"nodes\":[" +
                       scene_nodes + "]}],\"nodes\":[{\"name\":\"model\",\"mesh\":0" + (skinned ? ",\"skin\":0" : "") + "}";
    if (skinned) {
        for (std::size_t b = 0; b < mesh.bones.size(); ++b) {
            Vec3 t{}, sc{1, 1, 1};
            Vec4 q{0, 0, 0, 1};
            mat4_to_trs(bind_local_gltf[b], t, q, sc);
            json += ",{\"name\":" + json_string(mesh.bones[b].name) + ",\"translation\":[" + number(t.x) + "," +
                    number(t.y) + "," + number(t.z) + "],\"rotation\":[" + number(q.x) + "," + number(q.y) + "," +
                    number(q.z) + "," + number(q.w) + "],\"scale\":[" + number(sc.x) + "," + number(sc.y) + "," +
                    number(sc.z) + "]";
            if (!bone_children[b].empty()) {
                json += ",\"children\":[";
                for (std::size_t k = 0; k < bone_children[b].size(); ++k) {
                    json += (k ? "," : "") + std::to_string(bone_children[b][k]);
                }
                json += "]";
            }
            json += "}";
        }
    }
    json += "],\"buffers\":[{\"byteLength\":" + std::to_string(bin.size()) + "}],\"bufferViews\":[";
    for (std::size_t i = 0; i < views.size(); ++i) {
        json += std::string(i ? "," : "") + "{\"buffer\":0,\"byteOffset\":" + std::to_string(views[i].offset) +
                ",\"byteLength\":" + std::to_string(views[i].length);
        if (views[i].target != 0) {
            json += ",\"target\":" + std::to_string(views[i].target);
        }
        json += "}";
    }
    json += "],\"accessors\":[";
    for (std::size_t i = 0; i < accessors.size(); ++i) {
        const auto& a = accessors[i];
        json += std::string(i ? "," : "") + "{\"bufferView\":" + std::to_string(a.view) +
                ",\"componentType\":" + std::to_string(a.component_type) +
                (a.normalized ? ",\"normalized\":true" : "") + ",\"count\":" + std::to_string(a.count) +
                ",\"type\":\"" + a.type + "\"" + a.min_max + "}";
    }
    json += "],\"meshes\":[{\"name\":\"model\",\"primitives\":[";
    for (std::size_t i = 0; i < primitives.size(); ++i) {
        json += std::string(i ? "," : "") + "{\"attributes\":{\"POSITION\":" + std::to_string(acc_pos) +
                ",\"NORMAL\":" + std::to_string(acc_norm) + ",\"TEXCOORD_0\":" + std::to_string(acc_uv) +
                (colors ? ",\"COLOR_0\":" + std::to_string(acc_color) : "") +
                (skinned ? ",\"JOINTS_0\":" + std::to_string(acc_joints) + ",\"WEIGHTS_0\":" + std::to_string(acc_weights)
                         : "") +
                "},\"indices\":" + std::to_string(primitives[i].acc);
        if (!mesh.materials.empty()) {
            json += ",\"material\":" + std::to_string(primitives[i].material);
        }
        json += "}";
    }
    json += "]}]";
    if (skinned) {
        json += ",\"skins\":[{\"inverseBindMatrices\":" + std::to_string(acc_ibm) + ",\"joints\":[";
        for (std::size_t b = 0; b < mesh.bones.size(); ++b) {
            json += (b ? "," : "") + std::to_string(1 + b);
        }
        json += "]}]";
    }
    if (!anims_json.empty()) {
        json += ",\"animations\":[";
        for (std::size_t i = 0; i < anims_json.size(); ++i) {
            const auto& aj = anims_json[i];
            json += std::string(i ? "," : "") + "{\"name\":" + json_string(aj.name) + ",\"samplers\":[";
            for (std::size_t k = 0; k < aj.samplers.size(); ++k) {
                json += std::string(k ? "," : "") + "{\"input\":" + std::to_string(aj.samplers[k].input) +
                        ",\"output\":" + std::to_string(aj.samplers[k].output) + ",\"interpolation\":\"LINEAR\"}";
            }
            json += "],\"channels\":[";
            for (std::size_t k = 0; k < aj.channels.size(); ++k) {
                json += std::string(k ? "," : "") + "{\"sampler\":" + std::to_string(aj.channels[k].sampler) +
                        ",\"target\":{\"node\":" + std::to_string(aj.channels[k].node) + ",\"path\":\"" +
                        aj.channels[k].path + "\"}}";
            }
            json += "]}";
        }
        json += "]";
    }
    if (!mesh.materials.empty()) {
        std::string images, textures, materials;
        std::size_t image_count = 0;
        for (std::size_t i = 0; i < mesh.materials.size(); ++i) {
            const model::MeshMaterial& m = mesh.materials[i];
            std::string material = "{\"name\":" + json_string(m.name) + ",\"pbrMetallicRoughness\":{";
            if (!m.texture.empty()) {
                images += std::string(image_count ? "," : "") + "{\"uri\":" + json_string(text::uri_path(m.texture)) + "}";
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
