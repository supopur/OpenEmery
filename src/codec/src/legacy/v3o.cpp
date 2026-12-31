#include "oe/codec/legacy/v3o.hpp"

#include "oe/codec/native/baked.hpp"

#include "oe/core/text.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace oe::codec::legacy {
namespace {

// Fixed-point scales of the format (docs/formats/v3o.md).
constexpr float kPositionScale = 100.0f;
// Normals are stored x256; they are normalized on read, so no scale is needed.
constexpr float kUvScale = 1024.0f;
constexpr float kWeightScale = 1024.0f;
constexpr float kMatrixScale = 16384.0f;

// Collects warnings by kind, so that one broken pattern repeated on 100 000
// lines produces one message with a count.
class Warnings {
public:
    void add(const std::string& kind, std::size_t line) {
        auto& e = entries_[kind];
        if (e.count++ == 0) {
            e.first_line = line;
        }
    }
    void flush(std::vector<std::string>* out) const {
        if (!out) {
            return;
        }
        for (const auto& [kind, e] : entries_) {
            std::string where;
            if (e.first_line != 0) {
                where = "line " + std::to_string(e.first_line);
            }
            if (e.count > 1) {
                where += (where.empty() ? "" : ", ") + std::to_string(e.count) + " times";
            }
            out->push_back(where.empty() ? kind : kind + " (" + where + ")");
        }
    }

private:
    struct Entry {
        std::size_t count = 0;
        std::size_t first_line = 0;
    };
    std::map<std::string, Entry> entries_;
};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

bool is_letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

// Splits a record line into its tag (leading letters) and comma-separated fields.
// Accepts "D, 1, 2", "M,open0,300" and the broken "CBOX -1.0, 2.0". A trailing
// empty field (from a trailing comma) is dropped.
// Returns the tag; the fields go into `storage` (reused between lines).
std::string_view split_record(std::string_view line, std::vector<std::string_view>& storage) {
    std::size_t i = 0;
    while (i < line.size() && is_letter(line[i])) {
        ++i;
    }
    const std::string_view tag = line.substr(0, i);
    std::string_view rest = trim(line.substr(i));
    if (!rest.empty() && rest.front() == ',') {
        rest.remove_prefix(1);
    }
    storage.clear();
    std::size_t start = 0;
    for (std::size_t k = 0; k <= rest.size(); ++k) {
        if (k == rest.size() || rest[k] == ',') {
            storage.push_back(trim(rest.substr(start, k - start)));
            start = k + 1;
        }
    }
    if (!storage.empty() && storage.back().empty()) {
        storage.pop_back();
    }
    return tag;
}

std::optional<std::int64_t> to_int(std::string_view s) {
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
    }
    // The common case in place: up to 18 digits cannot overflow.
    const bool negative = !s.empty() && s.front() == '-';
    const std::size_t first = negative ? 1 : 0;
    if (s.size() > first && s.size() - first <= 18) {
        std::int64_t v = 0;
        for (std::size_t i = first; i < s.size(); ++i) {
            const auto digit = static_cast<unsigned>(static_cast<unsigned char>(s[i]) - '0');
            if (digit > 9) {
                return std::nullopt;
            }
            v = v * 10 + digit;
        }
        return negative ? -v : v;
    }
    std::int64_t v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || p != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return v;
}

std::optional<float> to_float(std::string_view s) {
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
    }
    float v = 0;
    const auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc() || p != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return v;
}

// Parses fields[first .. first+n) as integers; false if any is missing or bad.
template <std::size_t N>
bool ints(const std::vector<std::string_view>& f, std::size_t first, std::array<std::int64_t, N>& out) {
    if (f.size() < first + N) {
        return false;
    }
    for (std::size_t i = 0; i < N; ++i) {
        auto v = to_int(f[first + i]);
        if (!v) {
            return false;
        }
        out[i] = *v;
    }
    return true;
}

Vec3 scaled(std::int64_t x, std::int64_t y, std::int64_t z, float scale) {
    return {static_cast<float>(x) / scale, static_cast<float>(y) / scale, static_cast<float>(z) / scale};
}

Vec3 unit_normal(std::int64_t x, std::int64_t y, std::int64_t z) {
    const double dx = static_cast<double>(x), dy = static_cast<double>(y), dz = static_cast<double>(z);
    const double len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len == 0) {
        return {};
    }
    return {static_cast<float>(dx / len), static_cast<float>(dy / len), static_cast<float>(dz / len)};
}

struct RawBlend {
    Vec3 position;
    Vec3 normal;
};

struct RawBone {
    model::MeshBone bone;
    std::vector<std::pair<std::int64_t, std::int64_t>> weights; // 1-based vertex, weight * 1024
};

struct RawTriangle {
    std::array<std::int64_t, 3> v{};
    std::int64_t surface = 0;
    std::size_t line = 0;
};

class V3oParser {
public:
    Result<model::Mesh> summary(ByteView data, bool clips) {
        // Find records directly. Even the encoding scan of a large helicopter
        // reads millions of morph coordinates unrelated to simulation.
        if (native::is_baked_mesh(data) || data.empty()) return read_v3o(data);
        std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
        if (text.starts_with("DDS ") || text.starts_with("\xff\xfe") || text.starts_with("\xfe\xff") ||
            text.substr(0, 64).find('\0') != std::string_view::npos) return read_v3o(data);
        if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
        while (!text.empty() && text.back() == '\0') text.remove_suffix(1);
        // Same line boundary, whitespace, tag and field rules as line().
        const auto scan = [&](std::string_view tag) {
            // The single-character search uses memchr even in a debug build.
            std::size_t at = 0;
            while ((at = text.find(tag.front(), at)) != std::string_view::npos) {
                const auto start = at++;
                if (!text.substr(start).starts_with(tag)) continue;
                at = start + tag.size();
                if (at < text.size() && is_letter(text[at])) continue;
                auto prev = start;
                while (prev && (text[prev - 1] == ' ' || text[prev - 1] == '\t')) --prev;
                if (prev && text[prev - 1] != '\r' && text[prev - 1] != '\n') continue;
                const auto end = text.find_first_of("\r\n", at);
                const auto record = trim(text.substr(start, end - start));
                // Clip names in legacy code pages require whole-file detection.
                if (std::ranges::any_of(record, [](unsigned char c) { return c >= 128; })) return false;
                split_record(record, fields_);
                if (tag == "CBOX") {
                    if (cbox(fields_)) return true;
                } else {
                    morph_key(fields_);
                }
                if (end == text.npos) break;
                at = end;
            }
            return true;
        };
        if (!scan("CBOX") || !have_bounds_ || (clips && !scan("M"))) return read_v3o(data);
        return std::move(mesh_);
    }

    Result<model::Mesh> parse(ByteView data, std::vector<std::string>* warnings) {
        // A model is text. Reject binary files early (BFERF and KH ship a DDS
        // texture named emcase2.v3o).
        const std::size_t head = std::min<std::size_t>(data.size(), 64);
        if (head >= 4 && data[0] == 'D' && data[1] == 'D' && data[2] == 'S' && data[3] == ' ') {
            return make_error("not a text model: a DDS texture under a model's name");
        }
        for (std::size_t i = 0; i < head; ++i) {
            if (data[i] == 0) {
                return make_error("not a text model (binary data)");
            }
        }
        // Zero padding at the end (BFERF jumppad01.V3O) is dropped.
        std::size_t end = data.size();
        while (end > 0 && data[end - 1] == 0) {
            --end;
        }
        if (end != data.size()) {
            warn_.add("zero bytes at end of file ignored", 0);
        }
        // UTF-8 (and so ASCII), as nearly every model is, is parsed where it lies.
        const ByteView body = data.first(end);
        const text::Encoding encoding = text::detect_encoding(body);
        std::string converted;
        std::string_view text;
        if (encoding == text::Encoding::Utf8 || encoding == text::Encoding::Utf8Bom) {
            text = std::string_view(reinterpret_cast<const char*>(body.data()), body.size());
            if (encoding == text::Encoding::Utf8Bom) {
                text.remove_prefix(3);
            }
        } else {
            converted = text::decode_legacy_text(body);
            text = converted;
        }

        reserve(text);
        std::size_t line_no = 0;
        std::size_t pos = 0;
        while (pos < text.size()) {
            std::size_t eol = pos;
            while (eol < text.size() && text[eol] != '\r' && text[eol] != '\n') {
                ++eol;
            }
            ++line_no;
            line(text.substr(pos, eol - pos), line_no);
            // "\r\n" is one line break; a lone "\r" or "\n" is one too.
            pos = eol;
            if (pos < text.size() && text[pos] == '\r') {
                ++pos;
            }
            if (pos < text.size() && text[pos] == '\n') {
                ++pos;
            }
        }

        if (!seen_record_) {
            return make_error("no model records found");
        }
        model::Mesh mesh = build();
        warn_.flush(warnings);
        return mesh;
    }

private:
    // Room for the vertices and faces, so that the vectors grow once. Only a guess: a line that
    // starts with D or P is nearly always such a record.
    void reserve(std::string_view text) {
        std::size_t vertices = 0, faces = 0;
        for (std::size_t at = 0; at < text.size();) {
            if (at + 1 < text.size() && !is_letter(text[at + 1])) {
                vertices += text[at] == 'D';
                faces += text[at] == 'P';
            }
            const std::size_t next = text.find('\n', at);
            at = next == std::string_view::npos ? text.size() : next + 1;
        }
        mesh_.vertices.reserve(vertices);
        triangles_.reserve(faces);
    }

    void line(std::string_view raw, std::size_t n) {
        const std::string_view l = trim(raw);
        if (l.empty()) {
            return;
        }
        if (l.starts_with("//")) {
            comment(l.substr(2));
            return;
        }
        if (l.front() == '[') {
            header(l);
            return;
        }
        const std::string_view tag = split_record(l, fields_);
        const auto& f = fields_;
        bool ok = true;
        if (tag == "D") {
            ok = vertex(f, n);
        } else if (tag == "P") {
            ok = polygon(f, n);
        } else if (tag == "SRF") {
            ok = surface(f);
        } else if (tag == "BP") {
            ok = blend(f);
        } else if (tag == "K") {
            ok = bone(f);
        } else if (tag == "M") {
            ok = morph_key(f);
        } else if (tag == "A") {
            ok = morph_vertex(f, n);
        } else if (tag == "CBOX") {
            ok = cbox(f);
        } else if (tag == "N") {
            ok = sphere(f);
        } else if (tag == "BOX") {
            std::array<std::int64_t, 6> b{};
            ok = ints(f, 0, b); // derived from CBOX; only checked
            seen_record_ = seen_record_ || ok;
        } else {
            warn_.add("unknown line skipped", n);
            return;
        }
        if (!ok) {
            warn_.add("malformed " + std::string(tag) + " record skipped", n);
        }
    }

    void comment(std::string_view c) {
        c = trim(c);
        const auto colon = c.find(':');
        if (colon == std::string_view::npos || c.starts_with("<")) {
            return;
        }
        const std::string_view key = trim(c.substr(0, colon));
        if (!key.empty() && key.find(' ') == std::string_view::npos) {
            mesh_.metadata.properties.push_back(
                model::Property{std::string(key), std::string(trim(c.substr(colon + 1)))});
        }
    }

    void header(std::string_view h) {
        // Flags such as [SKELETAL] and counts such as [NUMVERTICES=n] are not
        // needed: records are read until the end of the file. Counts in mod files
        // are often wrong, and the original engine evidently ignores them too.
        if (h.starts_with("[VNUM=")) {
            const auto close = h.find(']');
            mesh_.metadata.set("format_version", std::string(h.substr(6, close == std::string_view::npos
                                                                              ? std::string_view::npos
                                                                              : close - 6)));
        } else if (h.starts_with("[Exporter=") || h == "[v3o-Tool]") {
            const auto close = h.find(']');
            mesh_.metadata.set("exporter", std::string(h.substr(1, close == std::string_view::npos
                                                                         ? std::string_view::npos
                                                                         : close - 1)));
        }
    }

    bool surface(const std::vector<std::string_view>& f) {
        if (f.size() < 5) {
            return false;
        }
        model::MeshMaterial m;
        m.name = std::string(f[0]);
        m.texture = std::string(f[4]);
        // Fields after the name, except the texture, have no established meaning
        // yet (docs/formats/v3o.md); keep them under their field numbers.
        for (std::size_t i = 1; i < f.size(); ++i) {
            if (i == 4) {
                continue;
            }
            const std::string key = "srf" + std::to_string(i + 1);
            if (auto v = to_int(f[i]); v && *v >= INT32_MIN && *v <= INT32_MAX) {
                m.extra.properties.push_back(model::Property{key, static_cast<std::int32_t>(*v)});
            } else {
                m.extra.properties.push_back(model::Property{key, std::string(f[i])});
            }
        }
        // Blender2v3o exports translucent covers with either the opaque or cutout
        // setting. Let the loader check the part of the atlas used by each surface.
        const auto mode = m.extra.get_int("srf7");
        if ((mode == 0 || mode == 2) && mesh_.metadata.get_string("exporter") == "Exporter=Blender2v3o") {
            m.extra.set("infer_opacity", 1);
        }
        mesh_.materials.push_back(std::move(m));
        seen_record_ = true;
        return true;
    }

    // Every D line takes an index, whatever it holds: skipping one would move all later
    // vertices up and join faces to the wrong points. What cannot be read is zero; a
    // Blender exporter writes 35-digit UVs for some vertices.
    bool vertex(const std::vector<std::string_view>& f, std::size_t n) {
        std::array<std::int64_t, 8> v{};
        if (!ints(f, 0, v)) {
            for (std::size_t i = 0; i < v.size(); ++i) {
                const auto value = i < f.size() ? to_int(f[i]) : std::nullopt;
                v[i] = value.value_or(0);
            }
            warn_.add("unreadable numbers in a D record read as zero", n);
        }
        mesh_.vertices.push_back(model::MeshVertex{
            scaled(v[0], v[1], v[2], kPositionScale), unit_normal(v[3], v[4], v[5]),
            Vec2{static_cast<float>(v[6]) / kUvScale, static_cast<float>(v[7]) / kUvScale}});
        seen_record_ = true;
        return true;
    }

    bool blend(const std::vector<std::string_view>& f) {
        std::array<std::int64_t, 8> v{};
        if (!ints(f, 0, v)) {
            return false;
        }
        blends_[key(v[6], v[7])] = RawBlend{scaled(v[0], v[1], v[2], kPositionScale), unit_normal(v[3], v[4], v[5])};
        return true;
    }

    bool polygon(const std::vector<std::string_view>& f, std::size_t n) {
        std::array<std::int64_t, 4> v{};
        if (!ints(f, 0, v) || f.size() < 9) {
            return false;
        }
        if (v[0] != 3) {
            warn_.add("polygon with " + std::to_string(v[0]) + " vertices skipped", n);
            return true;
        }
        auto surface = to_int(f[8]);
        if (!surface) {
            return false;
        }
        triangles_.push_back(RawTriangle{{v[1], v[2], v[3]}, *surface, n});
        seen_record_ = true;
        return true;
    }

    bool bone(const std::vector<std::string_view>& f) {
        // name, parent, next sibling, first child, bounds[6], matrix[16], flag, 7 reserved, count, pairs
        constexpr std::size_t kCountField = 34;
        if (f.size() < kCountField + 1) {
            return false;
        }
        std::array<std::int64_t, 1> parent{};
        std::array<std::int64_t, 6> b{};
        std::array<std::int64_t, 16> m{};
        if (!ints(f, 1, parent) || !ints(f, 4, b) || !ints(f, 10, m)) {
            return false;
        }
        auto count = to_int(f[kCountField]);
        if (!count || *count < 0) {
            return false;
        }
        RawBone rb;
        rb.bone.name = std::string(f[0]);
        rb.bone.parent = static_cast<std::int32_t>(parent[0]) - 1;
        rb.bone.local_bounds = Aabb{scaled(b[0], b[1], b[2], kPositionScale), scaled(b[3], b[4], b[5], kPositionScale)};
        for (std::size_t r = 0; r < 4; ++r) {
            for (std::size_t c = 0; c < 4; ++c) {
                rb.bone.transform.m[r][c] = static_cast<float>(m[r * 4 + c]) / kMatrixScale;
            }
        }
        const std::size_t pairs = std::min<std::size_t>(static_cast<std::size_t>(*count), (f.size() - kCountField - 1) / 2);
        if (pairs != static_cast<std::size_t>(*count)) {
            warn_.add("bone weight list shorter than its count", 0);
        }
        for (std::size_t i = 0; i < pairs; ++i) {
            auto vi = to_int(f[kCountField + 1 + 2 * i]);
            auto w = to_int(f[kCountField + 2 + 2 * i]);
            if (!vi || !w) {
                return false;
            }
            rb.weights.emplace_back(*vi, *w);
        }
        bones_.push_back(std::move(rb));
        seen_record_ = true;
        return true;
    }

    bool morph_key(const std::vector<std::string_view>& f) {
        if (f.size() < 2) {
            return false;
        }
        auto duration = to_int(f[1]);
        if (!duration || *duration < 0) {
            return false;
        }
        // The key name is the animation name followed by the frame number ("open0").
        std::string_view name = f[0];
        while (!name.empty() && name.back() >= '0' && name.back() <= '9') {
            name.remove_suffix(1);
        }
        if (mesh_.morph_animations.empty() || mesh_.morph_animations.back().name != name) {
            mesh_.morph_animations.push_back(model::MorphAnimation{std::string(name), {}});
        }
        mesh_.morph_animations.back().keys.push_back(
            model::MorphKey{static_cast<std::uint32_t>(std::min<std::int64_t>(*duration, UINT32_MAX)), {}});
        return true;
    }

    bool morph_vertex(const std::vector<std::string_view>& f, std::size_t n) {
        std::array<std::int64_t, 7> v{};
        if (!ints(f, 0, v)) {
            return false;
        }
        if (mesh_.morph_animations.empty()) {
            warn_.add("morph vertex before any morph key skipped", n);
            return true;
        }
        if (v[0] < 1) {
            return false;
        }
        mesh_.morph_animations.back().keys.back().vertices.push_back(model::MorphVertex{
            static_cast<std::uint32_t>(v[0] - 1), scaled(v[1], v[2], v[3], kPositionScale), unit_normal(v[4], v[5], v[6])});
        return true;
    }

    bool cbox(const std::vector<std::string_view>& f) {
        if (f.size() < 6) {
            return false;
        }
        std::array<float, 6> b{};
        for (std::size_t i = 0; i < 6; ++i) {
            auto v = to_float(f[i]);
            if (!v) {
                return false;
            }
            b[i] = *v;
        }
        if (!have_bounds_) { // a few mod files repeat CBOX; the first one counts
            mesh_.bounds = Aabb{{b[0], b[1], b[2]}, {b[3], b[4], b[5]}};
            have_bounds_ = true;
        }
        seen_record_ = true;
        return true;
    }

    bool sphere(const std::vector<std::string_view>& f) {
        std::array<std::int64_t, 4> v{};
        if (!ints(f, 0, v)) {
            return false;
        }
        mesh_.sphere_center = Vec3{static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2])};
        mesh_.sphere_radius = static_cast<float>(v[3]);
        seen_record_ = true;
        return true;
    }

    static std::uint64_t key(std::int64_t vertex, std::int64_t bone) {
        return (static_cast<std::uint64_t>(vertex) << 32) ^ static_cast<std::uint32_t>(bone);
    }

    model::Mesh build() {
        const auto nv = static_cast<std::int64_t>(mesh_.vertices.size());

        // Triangles: 1-based vertex and surface indices.
        bool need_default_material = false;
        mesh_.triangles.reserve(triangles_.size());
        for (const auto& t : triangles_) {
            if (t.v[0] < 1 || t.v[0] > nv || t.v[1] < 1 || t.v[1] > nv || t.v[2] < 1 || t.v[2] > nv) {
                warn_.add("triangle with a vertex index out of range skipped", t.line);
                continue;
            }
            std::int64_t s = t.surface - 1;
            if (s < 0 || s >= static_cast<std::int64_t>(mesh_.materials.size())) {
                warn_.add("triangle with a surface index out of range uses the first surface", t.line);
                s = 0;
                need_default_material = mesh_.materials.empty();
            }
            mesh_.triangles.push_back(model::MeshTriangle{
                {static_cast<std::uint32_t>(t.v[0] - 1), static_cast<std::uint32_t>(t.v[1] - 1),
                 static_cast<std::uint32_t>(t.v[2] - 1)},
                static_cast<std::uint32_t>(s)});
        }
        if (need_default_material) {
            mesh_.materials.push_back(model::MeshMaterial{});
        }

        // Skinning: bones in file order; a vertex's first bone uses the D position,
        // every further bone the BP record for (vertex, bone).
        if (!bones_.empty()) {
            const auto nb = static_cast<std::int64_t>(bones_.size());
            mesh_.skin.resize(mesh_.vertices.size());
            for (std::size_t b = 0; b < bones_.size(); ++b) {
                auto& bone = bones_[b].bone;
                if (bone.parent < -1 || bone.parent >= nb) {
                    warn_.add("bone parent index out of range; bone made a root", 0);
                    bone.parent = -1;
                }
                for (const auto& [v1, w] : bones_[b].weights) {
                    if (v1 < 1 || v1 > nv) {
                        warn_.add("bone weight for a vertex index out of range skipped", 0);
                        continue;
                    }
                    const auto vi = static_cast<std::size_t>(v1 - 1);
                    auto& influences = mesh_.skin[vi];
                    model::SkinInfluence inf{static_cast<std::uint32_t>(b), static_cast<float>(w) / kWeightScale,
                                             mesh_.vertices[vi].position, mesh_.vertices[vi].normal};
                    if (!influences.empty()) {
                        auto it = blends_.find(key(v1, static_cast<std::int64_t>(b) + 1));
                        if (it != blends_.end()) {
                            inf.local_position = it->second.position;
                            inf.local_normal = it->second.normal;
                        } else {
                            warn_.add("second bone of a vertex has no blend vertex; using the first bone's position", 0);
                        }
                    }
                    influences.push_back(inf);
                }
                mesh_.bones.push_back(std::move(bone));
            }
        }

        if (!have_bounds_ && !mesh_.vertices.empty() && bones_.empty()) {
            warn_.add("no CBOX record; bounds computed from the vertices", 0);
            Aabb b{mesh_.vertices[0].position, mesh_.vertices[0].position};
            for (const auto& v : mesh_.vertices) {
                b.min = {std::min(b.min.x, v.position.x), std::min(b.min.y, v.position.y), std::min(b.min.z, v.position.z)};
                b.max = {std::max(b.max.x, v.position.x), std::max(b.max.y, v.position.y), std::max(b.max.z, v.position.z)};
            }
            mesh_.bounds = b;
        }

        // Morph vertex indices must point at existing vertices.
        for (auto& anim : mesh_.morph_animations) {
            for (auto& k : anim.keys) {
                const auto before = k.vertices.size();
                std::erase_if(k.vertices, [&](const model::MorphVertex& mv) { return mv.vertex >= mesh_.vertices.size(); });
                if (k.vertices.size() != before) {
                    warn_.add("morph vertex index out of range skipped", 0);
                }
            }
        }
        return std::move(mesh_);
    }

    model::Mesh mesh_;
    std::vector<RawTriangle> triangles_;
    std::vector<RawBone> bones_;
    std::unordered_map<std::uint64_t, RawBlend> blends_;
    std::vector<std::string_view> fields_;
    Warnings warn_;
    bool seen_record_ = false;
    bool have_bounds_ = false;
};

} // namespace

Result<model::Mesh> read_v3o(ByteView data, std::vector<std::string>* warnings) {
    // A baked mod holds the converted mesh under the name the prototypes use.
    if (native::is_baked_mesh(data)) {
        auto baked = native::read_baked_mesh(data);
        if (!baked) {
            return make_error(baked.error().message);
        }
        return std::move(baked->mesh);
    }
    return V3oParser().parse(data, warnings);
}

Result<model::Mesh> read_v3o_summary(ByteView data, bool include_clips) {
    return V3oParser().summary(data, include_clips);
}

} // namespace oe::codec::legacy
