#include "oe/bake/usage.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/compat.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/markers.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/core/text.hpp"
#include "oe/render/model_prepare.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <map>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace oe::bake {
namespace {
namespace native = codec::native;
namespace legacy = codec::legacy;

// Names the engine looks up itself (docs/modding/packaging.md lists where). `%` and a trailing
// fragment work as they do in scripts.
constexpr std::string_view kEngineNames[] = {
    "shader.vsf",
    "Audio/FX/sirens/Emsiren%s.wav",
    "Audio/FX/Vehicles/Rotor",
    "Audio/FX/Vehicles/Thwrotor",
    "Audio/FX/Vehicles/extinguish01.wav",
    "Audio/FX/Vehicles/extinguish03.wav",
    "Audio/FX/misc/railcrossing01.wav",
    "Audio/FX/misc/scoutlaptop.wav",
    "Audio/FX/misc/godown01.wav",
    "Audio/FX/misc/Watersplash01.wav",
    "Prototypes/Objects/Misc/buoy01.e4p",
    "Audio/FX/misc/gate01.wav",
    "Audio/FX/misc/crowd01.wav",
    "Audio/FX/misc/crowd02.wav",
    "Audio/FX/misc/electricity01.wav",
    "Audio/FX/misc/earthquake.wav",
    "Audio/FX/misc/hailstorm.wav",
    "Audio/FX/misc/failed.wav",
    "Audio/FX/misc/points.wav",
    "Audio/FX/misc/fistfight01.wav",
    "Audio/FX/misc/fistfight02.wav",
    "Audio/FX/destruction/explosion01.wav",
    "Audio/FX/destruction/explosion02.wav",
    "Audio/FX/destruction/explosion03.wav",
    "Audio/FX/destruction/explosion04.wav",
    "Audio/FX/destruction/explosion05.wav",
    "Audio/FX/destruction/explosion06.wav",
    "Audio/FX/destruction/mission_building_breakdown.wav",
    "Audio/FX/destruction/mission_building_breakdown2.wav",
    "Audio/FX/destruction/molotov01.wav",
    "Audio/FX/destruction/Glasbreak01.wav",
    "Audio/FX/equipment/Shot01.wav",
    "Audio/FX/equipment/Shot02.wav",
    "Audio/FX/equipment/Hose01.wav",
    "Audio/FX/equipment/fireextinguisher01.wav",
    "Audio/FX/equipment/fireextinguisher02.wav",
    "Textures/escape_person.dds",
    "Textures/litpolygon_glow.tga",
    "Models/Persons/adult_anim.vmo",
    "Prototypes/Persons/PersonPhysics.e4p",
    "Prototypes/Persons/Police/policeman_m.e4p",
    "Prototypes/Persons/Police/shooter.e4p",
    "Prototypes/Persons/Civil/civilman01.e4p",
    "Prototypes/Persons/Civil/civilman01_red.e4p",
};

// Folders whose files the engine finds by listing them or by a computed name.
constexpr std::string_view kKeptFolders[] = {
    "scripts/", "specs/", "ui/", "lang/", "strings/", "units/", "config/", "openemery/", "supervisor/",
    "emitters/", "fonts/", "video/", "bridges/", "maps/", "audio/fx/voices/", "audio/ambient/",
    "audio/soundtracks/", "textures/coronas/", "textures/lightmaps/", "textures/detailpoly/",
    "textures/timegradients/", "textures/smut/", "textures/dirtspots/", "prototypes/objects/equipment/",
    "materials/roads/",
};

std::string fold(std::string_view path) { return vfs::fold_case(vfs::normalize(path)); }

std::string_view extension_of(std::string_view key) {
    const auto slash = key.find_last_of('/');
    const auto dot = key.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    return key.substr(dot);
}

std::string_view name_of(std::string_view key) {
    const auto slash = key.find_last_of('/');
    return slash == std::string_view::npos ? key : key.substr(slash + 1);
}

std::string_view stem_of(std::string_view key) { return key.substr(0, key.size() - extension_of(key).size()); }

bool one_of(std::string_view value, std::initializer_list<std::string_view> list) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

bool is_script_key(std::string_view key) { return one_of(extension_of(key), {".script", ".pscript"}); }

struct Ref {
    std::string text;
    bool material = false; // a model's material texture
    bool translucency = false; // ... of a material that looks for translucency in it at load
    bool source = false;       // a picture a material (.oemat.toml) is made of; a whole path
};

struct Extracted {
    std::vector<Ref> refs;
    std::vector<std::string> wheels;
    std::string warning;
};

// Every quoted string; comments are skipped. `hash`: `#` starts a comment (TOML), else `//` and
// `/* */` do (scripts, shader and config text).
void quoted_strings(std::string_view text, bool hash, std::vector<Ref>& out) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (hash && c == '#') {
            i = std::min(text.find('\n', i), text.size());
        } else if (!hash && c == '/' && i + 1 < text.size() && text[i + 1] == '/') {
            i = std::min(text.find('\n', i), text.size());
        } else if (!hash && c == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            const auto end = text.find("*/", i + 2);
            i = end == std::string_view::npos ? text.size() : end + 1;
        } else if (c == '"' || c == '\'') {
            std::string value;
            std::size_t j = i + 1;
            for (; j < text.size() && text[j] != c && text[j] != '\n'; ++j) {
                if (text[j] == '\\' && j + 1 < text.size() && (text[j + 1] == c || text[j + 1] == '\\')) {
                    ++j;
                }
                value += text[j];
            }
            // An unmatched quote (an apostrophe in prose) is not a string.
            if (j < text.size() && text[j] == c) {
                if (!value.empty()) {
                    out.push_back({std::move(value)});
                }
                i = j;
            }
        }
    }
}

// Attribute values and element text; XML comments are skipped.
void xml_strings(std::string_view text, std::vector<Ref>& out) {
    const auto add = [&](std::string_view s) {
        const auto first = s.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) {
            return;
        }
        s = s.substr(first, s.find_last_not_of(" \t\r\n") - first + 1);
        out.push_back({std::string(s)});
        // Lists in one value: "a.wav;b.wav".
        if (s.find_first_of(";,|") != std::string_view::npos) {
            for (std::size_t at = 0; at < s.size();) {
                const auto end = std::min(s.find_first_of(";,|", at), s.size());
                if (end > at) {
                    out.push_back({std::string(s.substr(at, end - at))});
                }
                at = end + 1;
            }
        }
    };
    std::size_t i = 0;
    while (i < text.size()) {
        if (text.substr(i).starts_with("<!--")) {
            const auto end = text.find("-->", i + 4);
            i = end == std::string_view::npos ? text.size() : end + 3;
        } else if (text[i] == '<') {
            ++i;
            while (i < text.size() && text[i] != '>') {
                const char q = text[i];
                if (q == '"' || q == '\'') {
                    const auto end = std::min(text.find(q, i + 1), text.size());
                    add(text.substr(i + 1, end - i - 1));
                    i = end;
                }
                ++i;
            }
            ++i;
        } else {
            const auto end = std::min(text.find('<', i), text.size());
            add(text.substr(i, end - i));
            i = end;
        }
    }
}

// Runs of printable bytes in a binary file that look like names.
void binary_strings(ByteView data, std::vector<Ref>& out) {
    std::string run;
    const auto flush = [&] {
        if (run.size() >= 5 && run.size() <= 260 && run.find_first_of("./\\") != std::string::npos) {
            out.push_back({run});
        }
        run.clear();
    };
    for (const auto byte : data) {
        if (byte >= 0x20 && byte < 0x7f) {
            run += static_cast<char>(byte);
        } else {
            flush();
        }
    }
    flush();
}

void tree_strings(const model::PropertyNode& node, int depth, std::vector<Ref>& out) {
    for (const auto& p : node.properties) {
        if (const auto* s = std::get_if<std::string>(&p.value)) {
            out.push_back({*s});
        }
    }
    if (depth < 32) {
        for (const auto& child : node.children) {
            tree_strings(child, depth + 1, out);
        }
    }
}

void wheel_refs(const model::PropertyDocument& doc, std::vector<std::string>& out) {
    const auto* proto = doc.root.child("Prototype");
    if (!proto) {
        return;
    }
    for (const auto& list : proto->children) {
        if (vfs::fold_case(list.name) != "wheels") {
            continue;
        }
        for (const auto& child : list.children) {
            if (auto file = child.get_string("Filename"); file && !file->empty()) {
                out.push_back(std::move(*file));
            }
        }
    }
}

// The textures a model looks for translucency in at load (`infer_opacity`, render::translucent_triangles).
void translucency_refs(const model::Mesh& mesh, std::vector<Ref>& out) {
    for (const auto& material : mesh.materials) {
        if (material.extra.get_int("infer_opacity").value_or(0) != 0) {
            out.push_back({material.texture, true, true});
        }
    }
}

bool parseable(std::string_view key) {
    return one_of(extension_of(key),
                  {".e4p", ".e3p", ".v3o", ".e4m", ".oemap", ".oeproto", ".oemesh", ".glb", ".gltf", ".xml",
                   ".toml", ".script", ".pscript", ".txt", ".cfg", ".def", ".ini", ".json", ".oes", ".vsf",
                   ".smu", ".info"});
}

// What a material names: its pictures, the material it extends and its layers. The pictures of the layers
// count as its own, so that they stay if its textures cannot be made.
void material_refs(const vfs::Vfs& files, const std::string& path, ByteView data, Extracted& out) {
    const native::MaterialReader read = [&](const std::string& p) { return files.read(p); };
    const native::MaterialExists exists = [&](const std::string& p) { return files.exists(p); };
    const auto maps = [&](const model::SurfaceMaterial& m) {
        for (const model::MapRef* map : {&m.base_color, &m.normal, &m.roughness, &m.metallic, &m.height,
                                         &m.occlusion, &m.alpha, &m.emission}) {
            if (!map->empty()) {
                out.refs.push_back({map->path, false, false, true});
            }
        }
    };
    const auto material = native::read_material(path, read, exists);
    if (!material) {
        out.warning = path + ": " + material.error().message;
        quoted_strings(oe::text::decode_legacy_text(data), true, out.refs);
        return;
    }
    maps(*material);
    const auto with_suffix = [](std::string name) {
        if (!native::is_material_path(name)) {
            name += native::kMaterialSuffix;
        }
        return name;
    };
    if (const std::string parent = native::material_parent(data); !parent.empty()) {
        out.refs.push_back({with_suffix(parent)});
    }
    for (const model::MaterialLayer& layer : material->layers) {
        out.refs.push_back({with_suffix(layer.material)});
        if (!layer.mask.empty()) {
            out.refs.push_back({layer.mask.path, false, false, true});
        }
        if (const auto inner = native::read_material(with_suffix(layer.material), read, exists)) {
            maps(*inner);
        }
    }
}

// The JSON of a .glb: names of buffers beside it, which the codec's reference list does not give.
void glb_strings(ByteView data, std::vector<Ref>& out) {
    if (data.size() < 20) {
        return;
    }
    std::uint32_t length = 0;
    for (int i = 3; i >= 0; --i) {
        length = (length << 8) | data[12 + static_cast<std::size_t>(i)];
    }
    if (length <= data.size() - 20) {
        quoted_strings({reinterpret_cast<const char*>(data.data()) + 20, length}, false, out);
    }
}

Extracted extract(const vfs::Vfs& files, const std::string& path, const std::string& key) {
    Extracted out;
    const auto data = files.read(path);
    if (!data) {
        out.warning = path + ": " + data.error().message;
        return out;
    }
    const auto ext = extension_of(key);
    const ByteView bytes(*data);
    const auto references = [&](model::AssetKind kind, bool material) {
        if (auto refs = legacy::asset_references(kind, bytes)) {
            for (auto& r : *refs) {
                out.refs.push_back({std::move(r), material});
            }
        } else {
            out.warning = path + ": " + refs.error().message;
        }
    };
    if (native::is_material_path(key)) {
        material_refs(files, path, bytes, out);
    } else if (ext == ".e4p" || ext == ".e3p" || ext == ".oeproto") {
        references(model::AssetKind::Prototype, false);
        auto doc = legacy::read_prototype_tree(
            [&](const std::string& p) -> std::optional<Bytes> {
                // This file only: what a variant extends is one of its references.
                return fold(p) == key ? std::optional<Bytes>(*data) : std::nullopt;
            },
            path);
        if (doc) {
            tree_strings(doc->root, 0, out.refs);
            wheel_refs(*doc, out.wheels);
        }
    } else if (ext == ".v3o") {
        references(model::AssetKind::Model, true);
        if (auto mesh = legacy::read_v3o(bytes)) {
            translucency_refs(*mesh, out.refs);
        }
    } else if (ext == ".oemesh") {
        if (auto mesh = native::read_baked_mesh(bytes)) {
            for (const auto& material : mesh->mesh.materials) {
                out.refs.push_back({material.texture, true});
            }
            translucency_refs(mesh->mesh, out.refs);
        }
    } else if (ext == ".glb") {
        references(model::AssetKind::Model, false);
        glb_strings(bytes, out.refs);
    } else if (ext == ".e4m") {
        references(model::AssetKind::Map, false);
        binary_strings(bytes, out.refs);
        // Materials on polygons: not an asset kind of the legacy codec.
        if (auto map = legacy::read_e4m(bytes)) {
            for (const auto& entity : map->entities) {
                if (entity.mesh) {
                    for (const auto& material : entity.mesh->materials) {
                        if (native::is_material_path(material.texture)) {
                            out.refs.push_back({material.texture});
                        }
                    }
                }
            }
        }
    } else if (ext == ".oemap") {
        if (auto map = native::read_baked_map(bytes)) {
            for (const auto& object : map->map.objects) {
                out.refs.push_back({object.prototype});
                tree_strings(object.extra, 0, out.refs);
            }
            for (const auto& proto : map->map.precache) {
                out.refs.push_back({proto});
            }
            for (const auto& entity : map->map.entities) {
                out.refs.push_back({entity.reference});
                for (const auto& spawn : entity.spawns) {
                    out.refs.push_back({spawn.prototype});
                }
                if (entity.mesh) {
                    for (const auto& material : entity.mesh->materials) {
                        out.refs.push_back({material.texture});
                    }
                }
            }
            for (const auto& layer : map->map.paint.layers) {
                out.refs.push_back({layer.material});
            }
            out.refs.push_back({map->map.floor_texture});
            out.refs.push_back({map->map.time_gradient});
        } else {
            out.warning = path + ": " + map.error().message;
        }
    } else if (ext == ".smu" || ext == ".vsf") {
        binary_strings(bytes, out.refs);
    } else {
        const std::string text = oe::text::decode_legacy_text(bytes);
        if (ext == ".xml" || ext == ".info") {
            xml_strings(text, out.refs);
        } else if (ext == ".toml") {
            quoted_strings(text, true, out.refs);
        } else {
            quoted_strings(text, false, out.refs);
            if (ext == ".txt" || ext == ".cfg" || ext == ".def" || ext == ".ini") {
                binary_strings(bytes, out.refs);
            }
        }
    }
    return out;
}

enum class How : std::uint8_t { Direct, Pattern };

class Scan {
  public:
    Scan(const vfs::Vfs& files, const std::vector<ModFile>& mod) : files_(files) {
        for (const ModFile& file : mod) {
            const std::string key = fold(file.path);
            UsageFile out;
            out.path = file.path;
            out.size = file.size;
            out.junk = is_junk_path(file.path);
            mod_.emplace(key, std::move(out));
        }
        for (const std::string& path : files.list()) {
            const std::string key = fold(path);
            const auto at = mod_.find(key);
            if (at != mod_.end() && at->second.junk) {
                continue;
            }
            add_node(key, path, at == mod_.end() ? nullptr : &at->second);
        }
    }

    Usage run(const UsageOptions& options) {
        Usage out;
        roots();
        const unsigned threads =
            options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
        std::size_t done = 0;
        for (std::size_t from = 0; from < queue_.size();) {
            const std::size_t count = std::min<std::size_t>(queue_.size() - from, 512);
            std::vector<Extracted> results(count);
            std::atomic<std::size_t> next{0};
            const auto work = [&] {
                for (std::size_t i = next.fetch_add(1); i < count; i = next.fetch_add(1)) {
                    const Node& node = *queue_[from + i];
                    try {
                        results[i] = extract(files_, node.path, node.key);
                    } catch (const std::exception& e) {
                        results[i].warning = node.path + ": " + e.what();
                    }
                }
            };
            {
                std::vector<std::jthread> pool;
                for (unsigned t = 1; t < threads; ++t) {
                    pool.emplace_back(work);
                }
                work();
            }
            // Applied in queue order, so the reasons are the same on every run.
            for (std::size_t i = 0; i < count; ++i) {
                const Node& node = *queue_[from + i];
                if (!results[i].warning.empty() && node.file) {
                    out.warnings.push_back(results[i].warning);
                }
                for (const Ref& ref : results[i].refs) {
                    if (ref.source) {
                        material_source(node.path, node.key, ref);
                    } else {
                        match(node.path, node.key, ref);
                    }
                }
                for (const std::string& wheel : results[i].wheels) {
                    out.wheels.insert(fold(vfs::parse(wheel).path));
                }
            }
            from += count;
            done += count;
            if (options.progress && !options.progress("scan", done, queue_.size())) {
                out.cancelled = true;
                break;
            }
        }
        for (auto& [key, file] : mod_) {
            if (file.junk) {
                file.why = "never kept";
            } else if (!file.used) {
                file.why = "nothing refers to it";
            }
            file.model_texture_only = file.used && !file.by_pattern && material_.contains(key) && !other_.contains(key);
            if (const auto at = source_users_.find(key); at != source_users_.end() && file.used && !file.by_pattern &&
                                                         !other_.contains(key) && !material_.contains(key) &&
                                                         !replaced_.contains(key)) {
                file.source_of.assign(at->second.begin(), at->second.end());
            }
            out.files.push_back(file);
        }
        return out;
    }

  private:
    struct Node {
        std::string key, path;
        UsageFile* file; // null: a lower layer's
        bool queued = false;
    };

    void add_node(const std::string& key, const std::string& path, UsageFile* file) {
        const auto [at, added] = nodes_.emplace(key, Node{key, path, file});
        if (added) {
            names_.emplace(std::string(name_of(at->first)), &at->second);
        }
    }

    void enqueue(Node& node) {
        if (!node.queued) {
            node.queued = true;
            if (parseable(node.key)) {
                queue_.push_back(&node);
            }
        }
    }

    // `node` is used because of `why`.
    void hit(Node& node, How how, const std::string& why, bool material, bool source = false) {
        if (node.file) {
            UsageFile& file = *node.file;
            if (!file.used) {
                file.used = true;
                file.by_pattern = how == How::Pattern;
                file.why = why;
            } else if (file.by_pattern && how == How::Direct) {
                file.by_pattern = false;
                file.why = why;
            }
            if (!source) {
                (material ? material_ : other_).insert(node.key);
            }
            file.opacity_inferred |= translucent_;
        }
        const bool first = !node.queued;
        enqueue(node);
        if (first) {
            sidecars(node, how);
        }
    }

    // A picture a material is made of: exactly the file it names.
    void material_source(const std::string& referrer, const std::string& referrer_key, const Ref& ref) {
        const auto at = nodes_.find(vfs::fold_case(vfs::parse(ref.text).path));
        if (at == nodes_.end()) {
            return;
        }
        if (at->second.file) {
            source_users_[at->first].insert(referrer_key);
        }
        hit(at->second, How::Direct, "a picture of " + referrer, false, true);
    }

    bool direct(const std::string& key, How how, const std::string& why, bool material) {
        const auto at = nodes_.find(key);
        if (at == nodes_.end()) {
            return false;
        }
        hit(at->second, how, why, material);
        return true;
    }

    // A file under any of the names the engine reads for `key`.
    bool named(const std::string& key, How how, const std::string& why, bool material) {
        bool found = direct(key, how, why, material);
        const auto ext = extension_of(key);
        const std::string stem(stem_of(key));
        if (ext == ".e4p") {
            found |= direct(fold(native::native_prototype_path(key)), how, why, material);
            found |= direct(fold(native::baked_prototype_path(key)), how, why, material);
        } else if (ext == ".e4m") {
            found |= direct(stem + ".oemap", how, why, material);
            found |= folder(stem + "/", how, why);
        } else if (ext == ".v3o" || ext == ".glb" || ext == ".gltf") {
            found |= direct(stem + ".oemesh", how, why, material);
        } else if (ext == ".wav") {
            found |= direct(stem + ".ogg", how, why, material);
        } else if (ext == ".ogg") {
            found |= direct(stem + ".wav", how, why, material);
        }
        return found;
    }

    bool folder(const std::string& prefix, How how, const std::string& why) {
        bool found = false;
        for (auto at = nodes_.lower_bound(prefix); at != nodes_.end() && at->first.starts_with(prefix); ++at) {
            hit(at->second, how, why, false);
            found = true;
        }
        return found;
    }

    // Files the engine reads because `node` is there.
    void sidecars(const Node& node, How how) {
        const std::string why = "goes with " + node.path;
        const std::string& key = node.key;
        const std::string stem(stem_of(key));
        const auto ext = extension_of(key);
        const auto& images = render::kReflectionMaskExtensions;
        if (!stem.ends_with("_refmask") &&
            std::find(std::begin(images), std::end(images), ext) != std::end(images)) {
            for (const auto* suffix : images) {
                if (direct(stem + "_refmask" + suffix, how, why, false) && node.file) {
                    // The loader looks for glass in the albedo. Keep its original alpha values.
                    node.file->opacity_inferred = true;
                }
            }
        }
        direct(key + ".surface.png", how, why, false);
        direct(key + ".response.png", how, why, false);
        direct(key + ".oelod", how, why, false); // the stored levels of detail of a baked model
        folder(key + ".materials/", how, why);
        if (native::is_material_path(key)) {
            folder(stem + ".baked/", how, why); // textures the mod already has made
        }
        direct(fold(native::marker_path(key)), how, why, false);
        if (ext == ".v3o" || ext == ".glb" || ext == ".gltf" || ext == ".oemesh") {
            const std::string slots(native::kSlotsSuffix);
            direct(key + slots, how, why, false);
            if (ext == ".oemesh") { // its slots are named after the source
                for (const std::string_view source : {".v3o", ".glb", ".gltf"}) {
                    direct(stem + std::string(source) + slots, how, why, false);
                }
            }
            direct(stem + ".vmo", how, why, false);
            direct(stem + ".import.toml", how, why, false);
            direct(stem + ".oemesh", how, why, false);
        } else if (ext == ".eft") {
            folder(stem + ".floor/", how, why);
        } else if (ext == ".e4p") {
            direct(fold(native::light_setup_path(key)), how, why, false);
            direct(fold(native::native_prototype_path(key)), how, why, false);
            direct(fold(native::baked_prototype_path(key)), how, why, false);
            // What a carried casualty becomes (the simulation builds this name).
            named(stem + "injured.e4p", how, why, false);
        }
    }

    void pattern_keep(const std::string& pattern, const std::string& why, bool full_path) {
        if (!patterns_.insert(pattern + (full_path ? "/" : "")).second) {
            return;
        }
        for (auto& [key, node] : nodes_) {
            if (glob_match(pattern, full_path ? std::string_view(key) : name_of(key))) {
                hit(node, How::Pattern, why, false);
            }
        }
    }

    void match(const std::string& referrer, const std::string& referrer_key, const Ref& ref) {
        std::string_view text = ref.text;
        if (text.size() < 3 || text.size() > 260 || text.find('\n') != std::string_view::npos) {
            return;
        }
        const auto slash = referrer_key.find_last_of('/');
        const std::string dir = slash == std::string::npos ? std::string() : referrer_key.substr(0, slash + 1);
        const bool script = is_script_key(referrer_key);
        std::string seen = dir;
        seen += '\n';
        seen += ref.text;
        seen += ref.material ? "\nm" : (script ? "\ns" : "\n");
        seen += ref.translucency ? "t" : "";
        if (!seen_.insert(std::move(seen)).second) {
            return;
        }
        const auto parsed = vfs::parse(text);
        const std::string s = vfs::fold_case(parsed.path);
        if (s.size() < 2) {
            return;
        }
        const bool slashed = text.find_first_of("/\\") != std::string_view::npos;
        const bool ends_slash = text.back() == '/' || text.back() == '\\';
        const std::string why = referrer.empty() ? "the engine looks it up" : "named by " + referrer;
        const std::string pattern_why = why + " (\"" + ref.text + "\")";
        translucent_ = ref.translucency; // for the files this reference hits
        struct Reset {
            bool& flag;
            ~Reset() { flag = false; }
        } reset{translucent_};

        if (s.find('%') != std::string::npos) {
            std::string pattern;
            std::size_t literal = 0;
            for (std::size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%') {
                    std::size_t j = i + 1;
                    while (j < s.size() && std::string_view("-+ #.0123456789lh*").find(s[j]) != std::string_view::npos) {
                        ++j;
                    }
                    if (j < s.size() && std::string_view("sdifuxc").find(s[j]) != std::string_view::npos) {
                        pattern += '*';
                        i = j;
                        continue;
                    }
                }
                pattern += s[i];
                literal += s[i] == '/' ? 0 : 1;
            }
            if (literal >= 3 && pattern.find('*') != std::string::npos) {
                if (extension_of(pattern).empty()) {
                    pattern += '*';
                }
                pattern_keep(pattern, pattern_why, slashed);
            }
            return;
        }
        if (ends_slash) {
            folder(s + "/", How::Pattern, pattern_why);
            folder(dir + s + "/", How::Pattern, pattern_why);
            return;
        }
        if (parsed.device == "lang") {
            pattern_keep("lang/*/" + s + "*", pattern_why, true);
            return;
        }

        const auto ext = extension_of(s);
        const bool known = legacy::asset_kind(s).has_value();
        bool found = named(s, How::Direct, why, ref.material);
        if (known) {
            for (const std::string& candidate : legacy::reference_candidates(referrer, ref.text)) {
                found |= named(fold(vfs::parse(candidate).path), How::Direct, why, ref.material);
            }
        } else if (ext.empty() && (slashed || s.find(' ') == std::string::npos)) {
            // A material named without its ending.
            found |= direct(s + std::string(native::kMaterialSuffix), How::Direct, why, false);
            for (const std::string_view suffix : {".e4p", ".e4m", ".v3o", ".dds", ".png", ".tga", ".jpg", ".bmp",
                                                  ".wav", ".ogg", ".mpg", ".xml", ".script", ".smu", ".vmo", ".toml",
                                                  ".oes", ".eft"}) {
                const std::string with = ref.text + std::string(suffix);
                found |= named(s + std::string(suffix), How::Direct, why, ref.material);
                if (legacy::asset_kind(with)) {
                    for (const std::string& candidate : legacy::reference_candidates(referrer, with)) {
                        found |= named(fold(vfs::parse(candidate).path), How::Direct, why, ref.material);
                    }
                }
            }
        } else {
            found |= direct(dir + s, How::Direct, why, ref.material);
        }
        if (found) {
            // A folder of the same name is also part of the reference ("Audio/FX/crowd").
            // A script may go on to add to it.
            if (slashed && ext.empty()) {
                folder(script ? s : s + "/", How::Pattern, pattern_why);
            }
            return;
        }
        // A part of a name that is put together at run time.
        if (slashed) {
            if (s.size() >= 4) {
                folder(s, How::Pattern, pattern_why);
            }
            return;
        }
        if (!ext.empty()) {
            if (!known) {
                return;
            }
            const std::string name(s);
            const auto range = names_.equal_range(name);
            for (auto at = range.first; at != range.second; ++at) {
                hit(*at->second, How::Pattern, pattern_why, false);
            }
            if (range.first == range.second && script && stem_of(s).size() >= 3) {
                pattern_keep("*" + s, pattern_why, false);
            }
        } else if (script && s.size() >= 4 && s.front() == '_') {
            pattern_keep("*" + s + ".*", pattern_why, false);
        } else if (script && s.size() >= 4 && s.back() == '_') {
            pattern_keep(s + "*", pattern_why, false);
        }
    }

    // A file that stands in place of one of the game or a lower mod is always kept: without it the
    // other one would silently come back.
    void keep_replacements() {
        const std::size_t layers = files_.mount_count();
        for (auto& [key, node] : nodes_) {
            if (!node.file) {
                continue;
            }
            for (std::size_t i = layers > 0 ? layers - 1 : 0; i-- > 0;) {
                const vfs::Mount& mount = files_.mount(i);
                if (!mount.find(key)) {
                    continue;
                }
                UsageFile& file = *node.file;
                file.used = true;
                file.by_pattern = false;
                file.why = "replaces a file of " + (i == 0 ? std::string("the game") : mount.folder_name());
                // Not counted as a reference: what names it decides whether it is a model texture only.
                const bool first = !node.queued;
                enqueue(node);
                if (first) {
                    sidecars(node, How::Direct);
                }
                replaced_.insert(key);
                break;
            }
        }
    }

    void roots() {
        keep_replacements();
        // Everything the lower layers hold can refer into the mod.
        for (auto& [key, node] : nodes_) {
            if (!node.file) {
                enqueue(node);
                sidecars(node, How::Direct); // the mod's files beside a lower layer's
            }
        }
        for (auto& [key, node] : nodes_) {
            if (!node.file) {
                continue;
            }
            const auto ext = extension_of(key);
            const auto slash = key.find('/');
            std::string why;
            for (const std::string_view prefix : kKeptFolders) {
                if (key.starts_with(prefix)) {
                    why = "in " + std::string(prefix) + ", which the engine reads by name or listing";
                }
            }
            if (is_script_key(key)) {
                why = "a script";
            } else if (one_of(ext, {".xml", ".toml", ".cfg", ".def"}) && !native::is_material_path(key) &&
                       !key.ends_with(native::kSlotsSuffix)) {
                // A material is kept if something names it, a model's slots if the model is.
                why = "a settings file";
            } else if (slash == std::string::npos &&
                       (key.starts_with("e4mod.") || key == kKeepFile || key == "shader.vsf")) {
                why = "the mod's own information";
            } else if (key.starts_with("textures/") && key.find('/', 9) == std::string::npos) {
                why = "in textures/, which effects are named from";
            }
            if (!why.empty()) {
                hit(node, How::Direct, why, false);
            }
        }
        for (const std::string_view name : kEngineNames) {
            match("", "", {std::string(name)});
        }
        // The engine's own compatibility rules name prototypes and sounds.
        std::vector<Ref> compat;
        quoted_strings(native::built_in_compat_text(), true, compat);
        for (const Ref& ref : compat) {
            match("", "", ref);
        }
        keep_list();
    }

    void keep_list() {
        const auto data = files_.read(std::string(kKeepFile));
        if (!data) {
            return;
        }
        const std::string text = oe::text::decode_legacy_text(*data);
        for (std::size_t at = 0; at < text.size();) {
            const auto end = std::min(text.find('\n', at), text.size());
            std::string_view line(text.data() + at, end - at);
            at = end + 1;
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) {
                line.remove_suffix(1);
            }
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) {
                line.remove_prefix(1);
            }
            if (line.empty() || line.front() == '#') {
                continue;
            }
            std::string pattern(line);
            std::replace(pattern.begin(), pattern.end(), '\\', '/');
            pattern = vfs::fold_case(pattern);
            pattern_keep(pattern, "in " + std::string(kKeepFile) + " (\"" + std::string(line) + "\")",
                         pattern.find('/') != std::string::npos);
        }
    }

    const vfs::Vfs& files_;
    std::map<std::string, UsageFile> mod_; // by folded path
    std::map<std::string, Node> nodes_;    // every visible file
    std::unordered_multimap<std::string, Node*> names_;
    std::vector<Node*> queue_;
    std::unordered_set<std::string> seen_, material_, other_, patterns_, replaced_;
    std::map<std::string, std::set<std::string>> source_users_; // picture -> the materials made of it
    bool translucent_ = false;
};

} // namespace

bool glob_match(std::string_view pattern, std::string_view text) {
    std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            mark = t;
        } else if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == text[t])) {
            ++p;
            ++t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

bool is_junk_path(std::string_view path) {
    const std::string key = fold(path);
    for (std::size_t at = 0; at < key.size();) {
        const auto end = std::min(key.find('/', at), key.size());
        const std::string_view part(key.data() + at, end - at);
        const bool folder = end < key.size();
        if (folder && one_of(part, {".oe-editor", ".oe-bake", ".git", ".svn", ".vs", ".vscode", ".idea", "__macosx"})) {
            return true;
        }
        if (folder && at == 0 && part == "save") {
            return true;
        }
        at = end + 1;
    }
    const auto name = name_of(key);
    return name == ".ds_store" || name == "thumbs.db" || name == "desktop.ini" || name.starts_with("._") ||
           name == ".gitignore" || name == ".gitattributes" ||
           one_of(extension_of(key), {".bak", ".old", ".tmp", ".oenew", ".zip", ".rar", ".7z", ".e4mod", ".oemod",
                                      ".e4s"});
}

Usage scan_usage(const vfs::Vfs& files, const std::vector<ModFile>& mod, const UsageOptions& options) {
    return Scan(files, mod).run(options);
}

} // namespace oe::bake
