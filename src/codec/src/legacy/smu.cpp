#include "oe/codec/legacy/smu.hpp"

#include <cstring>
#include <string>

namespace oe::codec::legacy {
namespace {

// Record layout, as ten little-endian 32-bit words: position f32[3], padding,
// normal f32[3], padding, uv f32[2]. Padding words are always 0.
constexpr std::size_t kWords = kSmuRecordSize / 4;
constexpr std::size_t kPadWords[] = {3, 7};

float to_float(std::uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

void put_u32(Bytes& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    }
}

void put_f32(Bytes& out, float f) {
    std::uint32_t bits;
    std::memcpy(&bits, &f, sizeof bits);
    put_u32(out, bits);
}

} // namespace

Result<model::DecalMesh> read_smu(ByteView data) {
    if (data.size() % kSmuRecordSize != 0) {
        return make_error("size " + std::to_string(data.size()) + " is not a multiple of " +
                          std::to_string(kSmuRecordSize));
    }
    model::DecalMesh mesh;
    mesh.vertices.resize(data.size() / kSmuRecordSize);
    ByteReader r(data);
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        std::uint32_t w[kWords];
        for (auto& word : w) {
            auto v = r.u32();
            if (!v) {
                return make_error("truncated record " + std::to_string(i)); // unreachable: size checked
            }
            word = *v;
        }
        for (const std::size_t pad : kPadWords) {
            if (w[pad] != 0) {
                return make_error("non-zero padding in record " + std::to_string(i) + " at offset " +
                                  std::to_string(i * kSmuRecordSize + pad * 4));
            }
        }
        mesh.vertices[i] = model::DecalVertex{
            .position = {to_float(w[0]), to_float(w[1]), to_float(w[2])},
            .normal = {to_float(w[4]), to_float(w[5]), to_float(w[6])},
            .uv = {to_float(w[8]), to_float(w[9])},
        };
    }
    return mesh;
}

Bytes write_smu(const model::DecalMesh& mesh) {
    Bytes out;
    out.reserve(mesh.vertices.size() * kSmuRecordSize);
    for (const auto& v : mesh.vertices) {
        put_f32(out, v.position.x);
        put_f32(out, v.position.y);
        put_f32(out, v.position.z);
        put_u32(out, 0);
        put_f32(out, v.normal.x);
        put_f32(out, v.normal.y);
        put_f32(out, v.normal.z);
        put_u32(out, 0);
        put_f32(out, v.uv.x);
        put_f32(out, v.uv.y);
    }
    return out;
}

} // namespace oe::codec::legacy
