#include "assets.hpp"

#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/vmo.hpp"
#include "oe/render/animation.hpp"
#include "oe/render/math.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

namespace oe::viewer {
namespace {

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

std::string join(const std::string& dir, const std::string& rel) {
    return dir.empty() ? rel : dir + "/" + rel;
}

// Rotation stored as nine space-separated numbers, row by row.
std::optional<Mat3> parse_rotation(const std::string& s) {
    std::istringstream in(s);
    in.imbue(std::locale::classic());
    Mat3 m;
    for (int i = 0; i < 9; ++i) {
        if (!(in >> m.m[static_cast<std::size_t>(i / 3)][static_cast<std::size_t>(i % 3)])) {
            return std::nullopt;
        }
    }
    return m;
}

} // namespace

std::string parent_path(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    if (slash != std::string::npos) {
        return path.substr(0, slash);
    }
    const auto colon = path.find(':');
    return colon == std::string::npos ? std::string() : path.substr(0, colon + 1);
}

std::string asset_key(const std::string& path) {
    const vfs::ParsedPath p = vfs::parse(path);
    return (p.device == "base" ? "base:" : "") + vfs::fold_case(p.path);
}

std::optional<Bytes> Assets::read(const std::string& path) const {
    auto data = vfs_.read(path);
    if (!data) {
        return std::nullopt;
    }
    return std::move(*data);
}

std::optional<std::uint32_t> Assets::texture(const std::string& path) {
    const std::string key = asset_key(path);
    if (auto it = textures_.find(key); it != textures_.end()) {
        return it->second;
    }
    std::optional<std::uint32_t> handle;
    if (auto data = read(path)) {
        Result<std::uint32_t> h = make_error("unknown");
        if (codec::image::is_dds(*data)) {
            auto t = codec::image::read_dds(*data);
            h = t ? renderer_.create_texture(*t) : Result<std::uint32_t>(t.error());
        } else {
            auto img = codec::image::read_image(*data);
            h = img ? renderer_.create_texture(*img) : Result<std::uint32_t>(img.error());
        }
        if (h) {
            handle = *h;
            ++stats_.textures;
        } else {
            ++stats_.textures_failed;
            warnings.push_back(path + ": " + h.error().message);
        }
    }
    textures_[key] = handle;
    return handle;
}

std::uint32_t Assets::texture_for_model(const std::string& model_path, const std::string& reference) {
    if (reference.empty() || reference == "0") {
        return render::kNoTexture;
    }
    // Candidate paths: as a virtual path ("mod:..."), relative to the model's
    // folder, the bare file name in the model's folder (for absolute paths of the
    // author's machine), and the bare file name in the shared "basedata" folder
    // (base-game models use textures from there). Each with the given extension,
    // then the other image extensions: the original falls back to .dds when e.g. a
    // .tif is missing.
    const std::string dir = parent_path(model_path);
    std::string ref = reference;
    std::replace(ref.begin(), ref.end(), '\\', '/');
    std::vector<std::string> bases;
    if (ref.find(':') != std::string::npos && ref.find(':') > 1) {
        bases.push_back(ref);
    } else if (ref.size() < 2 || ref[1] != ':') {
        bases.push_back(join(dir, ref));
    }
    bases.push_back(join(dir, file_name(ref)));
    bases.push_back("basedata/" + file_name(ref));
    for (const auto& base : bases) {
        if (vfs_.exists(base)) {
            if (auto t = texture(base)) {
                return *t;
            }
        }
    }
    for (const auto& base : bases) {
        const std::string stem = without_extension(base);
        for (const char* ext : {".dds", ".png", ".tga", ".jpg", ".bmp"}) {
            if (vfs_.exists(stem + ext)) {
                if (auto t = texture(stem + ext)) {
                    return *t;
                }
            }
        }
    }
    ++stats_.textures_missing;
    warnings.push_back("texture not found: " + reference + " (model " + model_path + ")");
    return render::kNoTexture;
}

const model::SkeletalAnimationSet* Assets::animations(const std::string& path) {
    const std::string key = asset_key(path);
    auto it = animations_.find(key);
    if (it == animations_.end()) {
        std::optional<model::SkeletalAnimationSet> set;
        if (auto data = read(path)) {
            if (auto r = codec::legacy::read_vmo(*data)) {
                set = std::move(*r);
            } else {
                warnings.push_back(path + ": " + r.error().message);
            }
        }
        it = animations_.emplace(key, std::move(set)).first;
    }
    return it->second ? &*it->second : nullptr;
}

std::vector<const model::SkeletalAnimationSet*> Assets::animations_for(const Model& m) {
    std::vector<const model::SkeletalAnimationSet*> out;
    for (const char* ext : {".vmo", ".VMO"}) {
        const std::string own = without_extension(m.path) + ext;
        if (vfs_.exists(own)) {
            if (auto* a = animations(own)) {
                out.push_back(a);
                break;
            }
        }
    }
    // Persons share one animation library (docs/formats/vmo.md).
    if (m.mesh.bones.size() == 20) {
        if (auto* a = animations("mod:Models/Persons/adult_anim.vmo")) {
            out.push_back(a);
        }
    }
    return out;
}

void Assets::pose_bind(Model& m) {
    for (const auto* set : animations_for(m)) {
        if (set->clips.empty()) {
            continue;
        }
        const auto& clip = set->clips.front();
        const auto tracks = render::match_tracks(m.mesh.bones, clip);
        if (std::count(tracks.begin(), tracks.end(), -1) != 0) {
            continue;
        }
        std::vector<Mat4> local(m.mesh.bones.size());
        render::sample_clip(clip, tracks, 0, local);
        const auto world = render::bone_world_transforms(m.mesh.bones, local);
        render::skin(m.mesh, world, m.render.vertices);
        m.render.bounds = render::compute_bounds(m.render.vertices);
        m.posed = true;
        return;
    }
    ++stats_.skinned_unposed;
    warnings.push_back("no bind pose for skinned model " + m.path);
}

const Model* Assets::model(const std::string& path, bool dynamic) {
    const std::string key = asset_key(path) + (dynamic ? "#dynamic" : "");
    if (auto it = models_.find(key); it != models_.end()) {
        return it->second.get();
    }
    std::unique_ptr<Model> m;
    if (auto data = read(path)) {
        std::vector<std::string> warn;
        if (auto mesh = codec::legacy::read_v3o(*data, &warn)) {
            m = std::make_unique<Model>();
            m->path = path;
            m->mesh = std::move(*mesh);
            m->render = render::build_render_mesh(m->mesh);
            m->skinned = !m->mesh.skin.empty() && !m->mesh.bones.empty();
            for (std::size_t i = 0; i < m->mesh.materials.size() && i < m->render.materials.size(); ++i) {
                const auto& src = m->mesh.materials[i];
                auto& dst = m->render.materials[i];
                dst.texture = texture_for_model(path, src.texture);
                // SRF field 7 = 2 marks alpha-tested surfaces (docs/formats/v3o.md).
                dst.alpha = src.extra.get_int("srf7").value_or(0) == 2 ? render::AlphaMode::Test
                                                                       : render::AlphaMode::Opaque;
            }
            if (m->skinned && !dynamic) {
                pose_bind(*m);
            }
            auto gpu = renderer_.create_mesh(m->render, dynamic);
            if (gpu) {
                m->gpu_mesh = *gpu;
                ++stats_.models;
            } else {
                warnings.push_back(path + ": " + gpu.error().message);
                m.reset();
            }
        } else {
            warnings.push_back(path + ": " + mesh.error().message);
        }
    } else {
        warnings.push_back("model not found: " + path);
    }
    if (!m) {
        ++stats_.models_failed;
    }
    return (models_[key] = std::move(m)).get();
}

void Assets::collect_parts(const std::string& path, const Mat4& parent, int depth,
                           std::vector<PrototypePart>& out) {
    auto data = read(path);
    if (!data) {
        ++stats_.prototypes_failed;
        warnings.push_back("prototype not found: " + path);
        return;
    }
    auto doc = codec::legacy::read_e4p(*data);
    if (!doc) {
        ++stats_.prototypes_failed;
        warnings.push_back(path + ": " + doc.error().message);
        return;
    }
    const model::PropertyNode* proto = doc->root.child("Prototype");
    if (!proto) {
        ++stats_.prototypes_failed;
        warnings.push_back(path + ": no Prototype node");
        return;
    }
    // Particle prototypes name a model but draw particles; skip them for now.
    if (proto->get_int("isparticle").value_or(0) != 0) {
        return;
    }
    const std::string model_name = proto->get_string("ModelName").value_or("");
    if (!model_name.empty()) {
        if (const Model* m = model(model_name)) {
            out.push_back({m, parent});
        }
    } else if (depth == 0) {
        ++stats_.prototypes_without_model;
    }
    if (depth >= 4) {
        return;
    }
    // Attached prototypes: "Child" nodes in lists such as Children, Wheels, Doors
    // and Superstructures, each placed relative to this prototype.
    for (const auto& list : proto->children) {
        for (const auto& c : list.children) {
            const std::string file = c.name == "Child" ? c.get_string("Filename").value_or("") : "";
            if (file.empty()) {
                continue;
            }
            const Vec3 pos{c.get_float("PosX").value_or(0), c.get_float("PosY").value_or(0),
                           c.get_float("PosZ").value_or(0)};
            const Mat3 rot = parse_rotation(c.get_string("Rotation").value_or("")).value_or(Mat3{});
            collect_parts(file, render::operator*(parent, render::affine(rot, pos)), depth + 1, out);
        }
    }
}

const std::vector<PrototypePart>& Assets::prototype(const std::string& path) {
    const std::string key = asset_key(path);
    if (auto it = prototypes_.find(key); it != prototypes_.end()) {
        return it->second;
    }
    std::vector<PrototypePart> parts;
    ++stats_.prototypes;
    collect_parts(path, Mat4{}, 0, parts);
    return prototypes_[key] = std::move(parts);
}

} // namespace oe::viewer
