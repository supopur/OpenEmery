#include "oe/codec/legacy/asset_refs.hpp"

#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/codec/native/prototype.hpp"

#include <algorithm>
#include <cstring>
#include <array>
#include <unordered_set>

namespace oe::codec::legacy {
namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::string extension(std::string_view path) {
    const auto slash = path.find_last_of("/\\:");
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    return lower(path.substr(dot + 1));
}

constexpr std::array<std::string_view, 5> kImages{"dds", "png", "tga", "jpg", "bmp"};

// References in the order found, without repeats.
class References {
  public:
    void add(std::string_view text) {
        if (text.size() < 3 || text.size() > 512 || !asset_kind(text) || !seen_.emplace(lower(text)).second) {
            return;
        }
        out_.emplace_back(text);
    }
    // Every text of a native file: tree properties, lamp textures, `extends`.
    void add_native(const native::Value& value, int depth = 0) {
        if (const auto* s = std::get_if<std::string>(&value.data)) {
            add(*s);
        } else if (depth > 64) {
            return;
        } else if (const auto* a = std::get_if<native::Array>(&value.data)) {
            for (const auto& item : *a) {
                add_native(item, depth + 1);
            }
        } else if (const auto* t = std::get_if<native::Table>(&value.data)) {
            for (const auto& entry : t->entries) {
                add_native(entry.second, depth + 1);
            }
        }
    }
    // As add_native, for a material: "arm.png:g" names a channel of a picture.
    void add_material(const native::Value& value, int depth = 0) {
        if (const auto* s = std::get_if<std::string>(&value.data)) {
            std::string_view text = *s;
            if (text.size() > 2 && text[text.size() - 2] == ':') {
                text.remove_suffix(2);
            }
            add(text);
        } else if (depth > 8) {
            return;
        } else if (const auto* a = std::get_if<native::Array>(&value.data)) {
            for (const auto& item : *a) {
                add_material(item, depth + 1);
            }
        } else if (const auto* t = std::get_if<native::Table>(&value.data)) {
            for (const auto& entry : t->entries) {
                add_material(entry.second, depth + 1);
            }
        }
    }
    void add(const model::PropertyNode& node, int depth = 0) {
        for (const auto& p : node.properties) {
            if (const auto* s = std::get_if<std::string>(&p.value)) {
                add(*s);
            }
        }
        if (depth < 32) {
            for (const auto& c : node.children) {
                add(c, depth + 1);
            }
        }
    }
    std::vector<std::string> take() { return std::move(out_); }

  private:
    std::vector<std::string> out_;
    std::unordered_set<std::string> seen_;
};

} // namespace

std::optional<model::AssetKind> asset_kind(std::string_view path) {
    const std::string ext = extension(path);
    if (lower(path).ends_with(native::kPrototypeExtension)) {
        return model::AssetKind::Prototype;
    }
    if (native::is_material_path(path)) {
        return model::AssetKind::Material;
    }
    // Pictures of materials; the original game knows none, so not in kImages.
    if (ext == "exr") {
        return model::AssetKind::Texture;
    }
    if (ext == "e4p" || ext == "e3p") {
        return model::AssetKind::Prototype;
    }
    if (ext == "v3o" || ext == "glb" || ext == "gltf") {
        return model::AssetKind::Model;
    }
    if (std::find(kImages.begin(), kImages.end(), ext) != kImages.end()) {
        return model::AssetKind::Texture;
    }
    if (ext == "wav" || ext == "ogg") {
        return model::AssetKind::Sound;
    }
    if (ext == "e4m") {
        return model::AssetKind::Map;
    }
    return std::nullopt;
}

Result<std::vector<std::string>> asset_references(model::AssetKind kind, ByteView data) {
    References refs;
    if (kind == model::AssetKind::Material) {
        auto table = native::read_table(data);
        if (!table) {
            return table.error();
        }
        refs.add_material(native::Value(std::move(*table)));
    } else if (kind == model::AssetKind::Prototype && native::is_baked_prototype(data)) {
        auto table = native::read_baked_prototype(data);
        if (!table) {
            return table.error();
        }
        refs.add_native(native::Value(std::move(*table)));
    } else if (kind == model::AssetKind::Prototype && !detect_e4p(data)) {
        auto table = native::parse_prototype({reinterpret_cast<const char*>(data.data()), data.size()});
        if (!table) {
            return table.error();
        }
        refs.add_native(native::Value(std::move(*table)));
    } else if (kind == model::AssetKind::Prototype) {
        auto doc = legacy::read_e4p(data);
        if (!doc) {
            return doc.error();
        }
        refs.add(doc->root);
    } else if (kind == model::AssetKind::Model && data.size() >= 4 && std::memcmp(data.data(), "glTF", 4) == 0) {
        // A .glb: the textures it names by file (images inside it are not references).
        auto in = gltf::read_gltf(data);
        if (!in) {
            return in.error();
        }
        for (const gltf::Image& image : in->images) {
            refs.add(image.uri);
        }
    } else if (kind == model::AssetKind::Model && !data.empty() && data[0] == '{') {
        // A .gltf needs its buffers to be read; the textures are found when it is loaded.
    } else if (kind == model::AssetKind::Model) {
        auto mesh = legacy::read_v3o(data);
        if (!mesh) {
            return mesh.error();
        }
        for (const auto& material : mesh->materials) {
            refs.add(material.texture);
        }
    } else if (kind == model::AssetKind::Map) {
        auto map = legacy::read_e4m(data);
        if (!map) {
            return map.error();
        }
        for (const auto& object : map->objects) {
            refs.add(object.prototype);
            refs.add(object.extra);
        }
        for (const auto& prototype : map->precache) {
            refs.add(prototype);
        }
        for (const auto& entity : map->entities) {
            refs.add(entity.reference);
            for (const auto& choice : entity.spawns) {
                refs.add(choice.prototype);
            }
            if (entity.mesh) {
                for (const auto& material : entity.mesh->materials) {
                    refs.add(material.texture);
                }
            }
        }
        refs.add(map->floor_texture);
        refs.add(map->time_gradient);
        refs.add(map->extra);
    }
    return refs.take();
}

std::vector<std::string> reference_candidates(std::string_view referrer, std::string_view reference) {
    std::string ref(reference);
    std::replace(ref.begin(), ref.end(), '\\', '/');
    std::string dir(referrer);
    std::replace(dir.begin(), dir.end(), '\\', '/');
    const auto slash = dir.find_last_of('/');
    dir = slash == std::string::npos ? std::string() : dir.substr(0, slash + 1);
    const auto name_at = ref.find_last_of('/');
    const std::string name = name_at == std::string::npos ? ref : ref.substr(name_at + 1);

    std::vector<std::string> out;
    const auto colon = ref.find(':');
    if (colon != std::string::npos && colon > 1) {
        out.push_back(ref); // "mod:...", "base:..."
    } else if (colon == std::string::npos) {
        out.push_back(ref);
        out.push_back(dir + ref);
    } // a path on the author's machine ("c:/..."): only its file name below
    out.push_back(dir + name);
    // Shared folders the game looks in for a bare name: the textures of coronas, radiation,
    // ground details, skies, smut and dirt spots, and the sounds.
    const auto kind = asset_kind(ref);
    if (kind == model::AssetKind::Sound) {
        for (const char* folder : {"Audio/", "Audio/FX/", "Audio/Ambient/"}) {
            out.push_back(folder + ref);
        }
    }
    const bool image = kind == model::AssetKind::Texture;
    if (image) {
        out.push_back("basedata/" + name);
        out.push_back("Textures/" + ref);
        for (const char* folder : {"Textures/Coronas/", "Textures/Lightmaps/", "Textures/Detailpoly/",
                                   "Textures/Timegradients/", "Textures/Smut/", "Textures/Dirtspots/"}) {
            out.push_back(folder + name);
        }
        // The original falls back to other image types when the one named is missing.
        const std::size_t exact = out.size();
        for (std::size_t i = 0; i < exact; ++i) {
            const std::string stem = out[i].substr(0, out[i].find_last_of('.') + 1);
            for (const auto ext : kImages) {
                out.push_back(stem + std::string(ext));
            }
        }
    }
    return out;
}

Result<model::ModInfo> read_legacy_mod_info(ByteView data) {
    auto doc = legacy::read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* root = doc->root.child("e4mod");
    const model::PropertyNode* mod = root ? root->child("mod") : nullptr;
    if (!mod) {
        return make_error("no <e4mod><mod> element");
    }
    model::ModInfo info;
    info.name = mod->get_string("name").value_or("");
    info.author = mod->get_string("author").value_or("");
    info.info = mod->get_string("comment").value_or("");
    // `major` and `minor` are the game version the mod needs, not the mod's own: it has none.
    if (const auto major = mod->get_string("major").value_or(""); !major.empty()) {
        info.em4_version = major + "." + mod->get_string("minor").value_or("0");
    }
    return info;
}

} // namespace oe::codec::legacy
