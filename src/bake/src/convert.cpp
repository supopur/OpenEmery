#include "convert.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/image/bc1.hpp"
#include "oe/codec/image/dds.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/materials/convert.hpp"
#include "oe/net/lan.hpp"
#include "oe/render/model_prepare.hpp"
#include "oe/render/mesh_lod.hpp"
#include "oe/render/texture_decode.hpp"
#include "oe/render/texture_streaming.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/vfs/container.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <array>

namespace oe::bake::detail {
namespace {
namespace native = codec::native;
namespace legacy = codec::legacy;

std::string fold(std::string_view path) { return vfs::fold_case(vfs::normalize(path)); }

std::string_view extension_of(std::string_view key) {
    const auto slash = key.find_last_of('/');
    const auto dot = key.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash)) {
        return {};
    }
    return key.substr(dot);
}

std::string without_extension(const std::string& path) {
    return path.substr(0, path.size() - extension_of(path).size());
}

// The mod's own copy, unwrapped.
Result<Bytes> read_mod(const Context& context, const std::string& path) {
    auto raw = context.mod.read_raw(fold(path));
    if (!raw || !vfs::is_container(*raw)) {
        return raw;
    }
    return vfs::unwrap_container(*raw);
}

vfs::PackCodec codec_for(std::string_view path, const Bytes& data) {
    const std::string key = fold(path);
    const auto ext = extension_of(key);
    // Already compressed, or played as it streams: stored as it is.
    for (const std::string_view stored : {".dds", ".png", ".jpg", ".jpeg", ".ogg", ".mpg", ".wav", ".oemap",
                                          ".oemesh", ".oeproto", ".oelod"}) {
        if (ext == stored) {
            return vfs::PackCodec::Store;
        }
    }
    return native::is_baked_map(data) || native::is_baked_prototype(data) || native::is_baked_mesh(data)
               ? vfs::PackCodec::Store
               : vfs::PackCodec::Deflate;
}

// The digest multiplayer compares is of `described` (the file before conversion), under `path`.
void emit(const Context& context, Converted& out, const std::string& path, Bytes data,
          const Bytes* described = nullptr) {
    Output output;
    output.path = path;
    if (context.purpose == Purpose::Bake && net::is_gameplay_content(fold(path))) {
        auto digest = net::content_digest(fold(path), described ? *described : data);
        if (digest) {
            output.hash = *digest;
        } else {
            out.errors.push_back(path + ": " + digest.error().message);
        }
    }
    output.codec = codec_for(path, data);
    output.data = std::move(data);
    out.outputs.push_back(std::move(output));
}

void keep(const Context& context, Converted& out, const std::string& path, Bytes data, std::string why = {}) {
    out.kept_legacy = std::move(why);
    emit(context, out, path, std::move(data));
}

bool mod_has(const Context& context, std::string_view path) { return context.mod_keys.contains(fold(path)); }

void convert_map(const Context& context, const Job& job, Bytes data, Converted& out) {
    const std::string stem = without_extension(job.path);
    if (mod_has(context, stem + ".oemap") || mod_has(context, stem + "/map.toml")) {
        return keep(context, out, job.path, std::move(data), "map: the mod already has it as a native map");
    }
    const auto failed = [&](const std::string& why) {
        out.warnings.push_back(job.path + ": not converted: " + why);
        keep(context, out, job.path, std::move(data), "map: conversion failed");
    };
    editor::MapDocument document;
    if (auto read = document.read(data); !read) {
        return failed(read.error().message);
    }
    // The export is opened in the editor, which wants the floor with the map. A bake leaves the
    // floor where it is, so that a higher mod can still replace it.
    if (context.purpose == Purpose::Export) {
        const auto read = [&](const std::string& path) -> std::optional<Bytes> {
            auto bytes = context.files.read(path);
            return bytes ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
        };
        const std::string& floor_path = document.map().floor_texture;
        auto beside = native::read_floor_beside(floor_path, read);
        if (!beside) {
            return failed(beside.error().message);
        }
        if (*beside) {
            document.set_floor(std::move(**beside));
        } else if (const auto bytes = read(floor_path)) {
            auto eft = legacy::read_eft(*bytes);
            if (!eft) {
                return failed(floor_path + ": " + eft.error().message);
            }
            document.set_floor(std::move(*eft));
        }
    }
    auto files = native::write_map(document.native());
    if (!files) {
        return failed(files.error().message);
    }
    const auto same = [&](const native::NativeMap& back) {
        const auto written = legacy::write_e4m(back.map);
        return written && *written == data;
    };
    if (context.purpose == Purpose::Bake) {
        auto baked = native::bake_map(*files);
        if (!baked) {
            return failed(baked.error().message);
        }
        auto back = native::read_baked_map(*baked);
        if (!back || !same(*back)) {
            return failed("it would not read back the same");
        }
        emit(context, out, job.path, std::move(*baked), &data);
        out.conversion = "map -> baked native map (same name)";
    } else {
        auto back = native::read_map(*files);
        if (!back || !same(*back)) {
            return failed("it would not read back the same");
        }
        for (auto& [name, bytes] : *files) {
            emit(context, out, stem + "/" + name, std::move(bytes));
        }
        out.conversion = "map -> native map folder";
    }
}

void convert_map_folder(const Context& context, const Job& job, Converted& out) {
    native::FileSet files;
    for (const std::string& path : job.folder) {
        auto data = read_mod(context, path);
        if (!data) {
            out.errors.push_back(path + ": " + data.error().message);
            return;
        }
        files.emplace(path.substr(job.path.size() + 1), std::move(*data));
    }
    auto baked = native::bake_map(files);
    if (!baked) {
        out.warnings.push_back(job.path + ": not converted: " + baked.error().message);
        out.kept_legacy = "map folder: conversion failed";
        for (auto& [name, data] : files) {
            emit(context, out, job.path + "/" + name, std::move(data));
        }
        return;
    }
    emit(context, out, job.path + ".oemap", std::move(*baked));
    out.conversion = "native map folder -> .oemap";
}

void convert_prototype(const Context& context, const Job& job, Bytes data, Converted& out) {
    const std::string native_path = native::native_prototype_path(job.path);
    if (native::is_baked_prototype(data) || mod_has(context, native_path) ||
        mod_has(context, native::baked_prototype_path(job.path))) {
        return keep(context, out, job.path, std::move(data), "prototype: the mod already has a native one");
    }
    const auto failed = [&](const std::string& why) {
        out.warnings.push_back(job.path + ": not converted: " + why);
        keep(context, out, job.path, std::move(data), "prototype: conversion failed");
    };
    auto doc = legacy::read_e4p(data);
    if (!doc) {
        return failed(doc.error().message);
    }
    const auto* node = doc->root.child("Prototype");
    if (!node) {
        return keep(context, out, job.path, std::move(data), "prototype: no Prototype node");
    }
    const std::vector<model::Light> lamps = legacy::read_lights(*node);
    // No sidecar: it stays a file of its own, read as for any legacy prototype.
    const model::PrototypeDefinition def = legacy::convert_prototype(*doc, job.path);
    const auto same = [&](const native::Table& table) {
        auto back = native::prototype_from_table(table);
        return back && back->tree == def.tree && back->lamps == lamps;
    };
    if (context.purpose == Purpose::Bake) {
        auto baked = native::bake_prototype(def);
        if (!baked) {
            return failed(baked.error().message);
        }
        auto back = native::read_baked_prototype(*baked);
        if (!back || !same(*back)) {
            return failed("it would not read back the same");
        }
        emit(context, out, job.path, std::move(*baked), &data);
        out.conversion = "prototype -> baked (same name)";
        return;
    }
    // The export replaces the file by `.oeproto.toml`. The engine reads that a little differently
    // from an `.e4p`; where that could be seen, the `.e4p` stays.
    if (mod_has(context, native::light_setup_path(job.path))) {
        return keep(context, out, job.path, std::move(data), "prototype: has a light sidecar");
    }
    if (context.wheels.contains(fold(job.path)) &&
        (!lamps.empty() || std::any_of(node->children.begin(), node->children.end(), [](const auto& list) {
             return std::any_of(list.children.begin(), list.children.end(),
                                [](const auto& child) { return child.name == "Child"; });
         }))) {
        return keep(context, out, job.path, std::move(data), "prototype: a wheel with lamps or attachments");
    }
    const std::string text = native::write_prototype(def);
    auto table = native::parse_prototype(text);
    if (!table || !same(*table)) {
        return failed("it would not read back the same");
    }
    emit(context, out, native_path, Bytes(text.begin(), text.end()));
    out.conversion = "prototype -> .oeproto.toml";
}

constexpr std::uint32_t kMaxSide = 8192; // textures over this are left alone

// A texture as the asset loader makes it: a DDS as it is, a picture with its own mips.
std::optional<model::Texture> load_like_the_game(const Bytes& data) {
    if (codec::image::is_dds(data)) {
        auto texture = codec::image::read_dds(data);
        return texture ? std::optional<model::Texture>(std::move(*texture)) : std::nullopt;
    }
    auto image = codec::image::read_image(data);
    return image ? std::optional<model::Texture>(render::with_mips(*image)) : std::nullopt;
}

// A material's texture as the material rules see it. `pixels` is kept only where asked for.
struct BakeTexture {
    TextureFact fact;
    std::optional<model::Texture> pixels;
};

TextureFact fact_of(const model::Texture& texture) {
    return {true, render::has_cutouts(texture), render::carries_shine_mask(texture),
            render::invisible_placeholder(texture)};
}

class BakeTextures final : public render::MaterialTextures {
  public:
    std::vector<BakeTexture> materials;
    bool usable(std::size_t i) const override { return materials[i].fact.usable; }
    bool cut_out(std::size_t i) const override { return materials[i].fact.holes; }
    bool invisible(std::size_t i) const override { return materials[i].fact.invisible; }
    bool shine_mask(std::size_t i) const override { return materials[i].fact.shine_mask; }
    bool reflection_mask(std::size_t i) const override { return materials[i].fact.reflection_mask; }
    const model::Texture* pixels(std::size_t i) const override {
        return materials[i].pixels ? &*materials[i].pixels : nullptr;
    }
};

// The loader's choice among the paths of a material's texture reference (AssetLoader::texture_for_model).
BakeTexture find_texture(const Context& context, const std::string& model_path, const std::string& reference,
                         bool with_pixels) {
    for (const auto& candidate : render::model_texture_candidates(model_path, reference)) {
        if (!context.files.exists(candidate)) {
            continue;
        }
        const std::string key = fold(candidate);
        if (!with_pixels) {
            const std::lock_guard lock(context.textures->mutex);
            if (const auto at = context.textures->known.find(key); at != context.textures->known.end()) {
                if (!at->second.usable) {
                    continue;
                }
                if (!at->second.reflection_mask) {
                    return {at->second, std::nullopt};
                }
            }
        }
        BakeTexture found;
        if (const auto data = context.files.read(candidate)) {
            if (auto texture = load_like_the_game(*data)) {
                found.fact = fact_of(*texture);
                const auto stem = without_extension(candidate) + "_refmask";
                for (const auto* suffix : render::kReflectionMaskExtensions) {
                    if (context.files.exists(stem + suffix)) {
                        // A broken mask will be ignored at load. The input hash protects that case.
                        found.fact.reflection_mask = true;
                        break;
                    }
                }
                if (with_pixels || found.fact.reflection_mask) {
                    found.pixels = std::move(texture);
                }
            }
        }
        {
            const std::lock_guard lock(context.textures->mutex);
            context.textures->known.emplace(key, found.fact);
        }
        if (found.fact.usable) {
            return found;
        }
    }
    return {};
}

// `<mesh file>.oelod`: what prepare_mesh would do at every load, for the model as it is and as a
// reflective one (AlphaReflection), where that differs. The loader takes it only if its own inputs
// hash the same, so anything not reproduced here is just computed at load as before.
void add_levels(const Context& context, Converted& out, const std::string& mesh_path,
                const native::BakedMesh& baked) {
    const std::string target = mesh_path + ".oelod";
    const model::Mesh& mesh = baked.mesh;
    if (context.purpose != Purpose::Bake || mod_has(context, target) || !mesh.skin.empty() ||
        !mesh.morph_animations.empty()) {
        return;
    }
    const render::RenderMesh built = render::build_render_mesh(mesh);
    if (!render::prepared_mesh_storable(built)) {
        return;
    }
    BakeTextures textures;
    textures.materials.resize(built.materials.size());
    for (std::size_t i = 0; i < mesh.materials.size() && i < built.materials.size(); ++i) {
        const bool with_pixels = mesh.materials[i].extra.get_int("infer_opacity").value_or(0) != 0;
        const std::int32_t k = i < baked.material_image.size() ? baked.material_image[i] : -1;
        if (k >= 0 && static_cast<std::size_t>(k) < baked.images.size() &&
            !baked.images[static_cast<std::size_t>(k)].data.empty()) {
            // The model's own image: no file is looked for, readable or not.
            if (auto image = codec::image::read_image(baked.images[static_cast<std::size_t>(k)].data)) {
                auto texture = render::with_mips(*image);
                textures.materials[i].fact = fact_of(texture);
                if (with_pixels) {
                    textures.materials[i].pixels = std::move(texture);
                }
            }
        } else {
            textures.materials[i] = find_texture(context, mesh_path, mesh.materials[i].texture, with_pixels);
        }
    }
    Bytes file;
    std::optional<render::MeshHash> first;
    for (const bool reflective : {false, true}) {
        render::RenderMesh variant = built;
        render::apply_material_rules(mesh, variant, reflective, textures);
        const render::MeshHash hash = render::hash_prepare_inputs(variant);
        if (first == hash) {
            continue;
        }
        first = hash;
        render::prepare_mesh(variant);
        render::append_prepared_mesh(file, hash, variant);
    }
    if (!file.empty()) {
        emit(context, out, target, std::move(file));
    }
}

void add_levels_of(const Context& context, Converted& out, const std::string& mesh_path, const Bytes& data) {
    if (const auto mesh = native::read_baked_mesh(data)) {
        add_levels(context, out, mesh_path, *mesh);
    }
}

void convert_model(const Context& context, const Job& job, Bytes data, Converted& out) {
    if (context.purpose == Purpose::Export) {
        // A request for `.v3o` is not answered by a `.glb`, the server's readers (bounds, interior
        // walk meshes) read `.v3o`, and glTF has no place for the material values or morph clips.
        return keep(context, out, job.path, std::move(data), "model: kept .v3o (glTF would not be the same)");
    }
    if (native::is_baked_mesh(data)) {
        add_levels_of(context, out, job.path, data);
        return keep(context, out, job.path, std::move(data));
    }
    auto mesh = legacy::read_v3o(data);
    if (!mesh) {
        out.warnings.push_back(job.path + ": not converted: " + mesh.error().message);
        return keep(context, out, job.path, std::move(data), "model: cannot be read");
    }
    native::BakedMesh source;
    source.mesh = std::move(*mesh);
    auto baked = native::bake_mesh(source);
    if (baked) {
        auto back = native::read_baked_mesh(*baked);
        if (back && back->mesh == source.mesh) {
            emit(context, out, job.path, std::move(*baked), &data);
            out.conversion = "model -> baked mesh (same name)";
            add_levels(context, out, job.path, source);
            return;
        }
    }
    keep(context, out, job.path, std::move(data), "model: the baked mesh cannot hold it exactly");
}

// A mod's own glTF: the loader takes `<name>.oemesh` when the source is not there.
void convert_gltf(const Context& context, const Job& job, Bytes data, Converted& out) {
    const std::string stem = without_extension(job.path);
    const std::string other = extension_of(fold(job.path)) == ".glb" ? ".gltf" : ".glb";
    if (context.purpose == Purpose::Export || mod_has(context, stem + ".oemesh") || mod_has(context, stem + other)) {
        return keep(context, out, job.path, std::move(data));
    }
    codec::gltf::ImportSettings settings;
    if (auto text = context.files.read(stem + ".import.toml")) {
        if (auto parsed = codec::gltf::parse_import_settings(
                std::string_view(reinterpret_cast<const char*>(text->data()), text->size()))) {
            settings = *parsed;
        }
    }
    const auto slash = job.path.find_last_of('/');
    const std::string dir = slash == std::string::npos ? "" : job.path.substr(0, slash + 1);
    auto imported = codec::gltf::read_gltf(data, settings, [&](const std::string& name) -> std::optional<Bytes> {
        auto bytes = context.files.read(dir + name);
        return bytes ? std::optional<Bytes>(std::move(*bytes)) : std::nullopt;
    });
    if (!imported) {
        out.warnings.push_back(job.path + ": not converted: " + imported.error().message);
        return keep(context, out, job.path, std::move(data), "glTF: cannot be read");
    }
    // .oemesh has no place for these; the game reads the source, with the files beside it.
    if (std::any_of(imported->surfaces.begin(), imported->surfaces.end(),
                    [](const auto& surface) { return codec::gltf::has_pbr(surface); })) {
        return keep(context, out, job.path, std::move(data), "glTF: kept as it is, .oemesh cannot hold its PBR materials");
    }
    native::BakedMesh source;
    source.mesh = std::move(imported->mesh);
    source.animations = std::move(imported->animations);
    source.material_image = std::move(imported->material_image);
    for (auto& image : imported->images) {
        source.images.push_back({std::move(image.name), std::move(image.uri), std::move(image.data)});
    }
    auto baked = native::bake_mesh(source);
    if (baked) {
        auto back = native::read_baked_mesh(*baked);
        if (back && *back == source) {
            emit(context, out, stem + ".oemesh", std::move(*baked));
            out.conversion = "glTF -> .oemesh";
            add_levels(context, out, stem + ".oemesh", source);
            return;
        }
    }
    keep(context, out, job.path, std::move(data), "glTF: the baked mesh cannot hold it exactly");
}

// A model's own texture as blocks with every mip level, under the same name (the texture loader
// goes by the content): BC1 where it is opaque, BC3 where it is not. A compressed DDS without mips
// keeps its blocks and only gets the smaller levels.
void convert_texture(const Context& context, const Job& job, Bytes data, Converted& out) {
    const auto unchanged = [&](std::string why = {}) {
        keep(context, out, job.path, std::move(data), std::move(why));
    };
    model::Texture loaded; // as the game has it from this file
    model::Image image;    // its top level
    bool own_blocks = false;
    if (codec::image::is_dds(data)) {
        auto texture = codec::image::read_dds(data);
        if (!texture || texture->width > kMaxSide || texture->height > kMaxSide) {
            return unchanged();
        }
        const bool plain = texture->format == model::PixelFormat::Rgba8;
        own_blocks = !plain && texture->mip_levels == 1 &&
                     (texture->format == model::PixelFormat::Bc1 || texture->format == model::PixelFormat::Bc3);
        if (!plain && !own_blocks) {
            return unchanged();
        }
        loaded = std::move(*texture);
        image = render::decode_texture(loaded);
    } else {
        const auto size = codec::image::image_size(data);
        if (!size || size->width > kMaxSide || size->height > kMaxSide) {
            return unchanged("texture: unreadable or very large");
        }
        auto decoded = codec::image::read_image(data);
        if (!decoded) {
            return unchanged("texture: unreadable or very large");
        }
        image = std::move(*decoded);
        loaded = render::with_mips(image);
    }
    if (!image.valid() || image.width == 0 || image.height == 0 || image.width % 4 != 0 || image.height % 4 != 0) {
        return unchanged("texture: size is not a multiple of 4");
    }
    bool opaque = true, translucent = false;
    for (std::size_t i = 3; i < image.rgba.size(); i += 4) {
        opaque = opaque && image.rgba[i] == 255;
        translucent = translucent || (image.rgba[i] >= 16 && image.rgba[i] <= 239);
    }
    // Lossy alpha compression can change which triangles the loader draws as glass.
    if (job.opacity_inferred && translucent && loaded.format == model::PixelFormat::Rgba8) {
        return unchanged("texture: a model looks for translucency in it at load");
    }
    const auto format = opaque ? model::PixelFormat::Bc1 : model::PixelFormat::Bc3;
    model::Texture encoded;
    if (own_blocks) {
        if (loaded.format == model::PixelFormat::Bc1 && !opaque) {
            return unchanged(); // BC1's see-through texels: the smaller levels would lose them
        }
        const model::Texture chain = render::with_mips(image);
        const std::size_t top = model::texture_level_size(loaded.format, loaded.width, loaded.height);
        encoded = loaded;
        encoded.mip_levels = chain.mip_levels;
        encoded.data.edit().resize(top);
        if (loaded.format == model::PixelFormat::Bc1) {
            const auto lower = codec::image::encode_bc1_lower_levels(image);
            if (!lower) {
                return unchanged("texture: encoding failed");
            }
            encoded.data.edit().insert(encoded.data.edit().end(), lower->begin(), lower->end());
        } else {
            const auto all = codec::image::encode_bc_levels(chain, loaded.format);
            if (!all) {
                return unchanged("texture: encoding failed");
            }
            encoded.data.edit().insert(encoded.data.edit().end(), all->data.begin() + static_cast<std::ptrdiff_t>(top),
                                all->data.end());
        }
    } else {
        // Authored mips are kept; without them, opaque pictures get the encoder's and transparent
        // ones those the game would make (render::with_mips).
        Result<model::Texture> result =
            loaded.format == model::PixelFormat::Rgba8 && codec::image::is_dds(data) && loaded.mip_levels > 1
                ? codec::image::encode_bc_levels(loaded, format)
            : opaque ? codec::image::encode_bc1(image)
                     : codec::image::encode_bc_levels(render::with_mips(image), format);
        if (!result) {
            return unchanged("texture: encoding failed");
        }
        encoded = std::move(*result);
    }
    // The material rules must answer the same for what is written.
    if (render::has_cutouts(loaded) != render::has_cutouts(encoded) ||
        render::invisible_placeholder(loaded) != render::invisible_placeholder(encoded) ||
        render::carries_shine_mask(loaded) != render::carries_shine_mask(encoded)) {
        return unchanged("texture: compressed it would be drawn differently");
    }
    auto dds = codec::image::write_dds_bc(encoded);
    if (!dds) {
        return unchanged("texture: encoding failed");
    }
    emit(context, out, job.path, std::move(*dds));
    out.conversion = own_blocks ? "model texture -> mips added (same name)"
                     : opaque   ? "model texture -> BC1 with mips (same name)"
                                : "model texture -> BC3 with mips (same name)";
}

// A material: its file stays as it is, its pictures become the textures beside it.
void convert_material(const Context& context, const Job& job, Bytes data, Converted& out) {
    MaterialResult result;
    result.path = job.path;
    constexpr std::array kParts{materials::Part::Color, materials::Part::Surface, materials::Part::Response};
    for (const materials::Part part : kParts) {
        if (mod_has(context, materials::baked_file(job.path, part))) {
            result.complete = true;
            out.material = std::move(result);
            return keep(context, out, job.path, std::move(data), "material: the mod already has it baked");
        }
    }
    const auto failed = [&](const std::string& why) {
        out.warnings.push_back(job.path + ": not converted, its pictures are kept: " + why);
        result.baked_bytes = 0;
        result.baked_side = 0;
        out.material = std::move(result);
        keep(context, out, job.path, std::move(data), "material: conversion failed");
    };
    std::set<std::string> counted;
    const materials::FileReader read = [&](const std::string& path) {
        auto bytes = context.files.read(path);
        if (bytes && !native::is_material_path(path) && counted.insert(fold(path)).second) {
            result.source_bytes += bytes->size();
        }
        return bytes;
    };
    const native::MaterialExists exists = [&](const std::string& path) { return context.files.exists(path); };
    const materials::MaterialLookup lookup = [&](const std::string& path) {
        return native::read_material(path, read, exists);
    };
    std::vector<std::string> warnings;
    const auto material = native::read_material(job.path, read, exists, &warnings);
    out.warnings.insert(out.warnings.end(), warnings.begin(), warnings.end());
    if (!material) {
        return failed(material.error().message);
    }
    const auto set = materials::convert(*material, read, lookup);
    if (!set) {
        return failed(set.error().message);
    }
    for (const std::string& warning : set->warnings) {
        out.warnings.push_back(job.path + ": " + warning);
    }
    const std::array textures{&set->color, &set->surface, &set->response};
    std::vector<std::pair<std::string, Bytes>> files;
    for (std::size_t i = 0; i < textures.size(); ++i) {
        const auto& texture = *textures[i];
        if (!texture) {
            continue;
        }
        auto dds = codec::image::write_dds_bc(*texture);
        if (!dds) {
            return failed(dds.error().message);
        }
        result.baked_side = std::max({result.baked_side, texture->width, texture->height});
        result.baked_bytes += dds->size();
        files.emplace_back(materials::baked_file(job.path, kParts[i]), std::move(*dds));
    }
    result.source_side = set->source_side;
    // A warning is a map left out: its picture stays. When in doubt a file is kept.
    result.complete = set->warnings.empty();
    keep(context, out, job.path, std::move(data));
    if (!files.empty()) {
        out.conversion = "material pictures -> DDS textures";
    }
    for (auto& [path, bytes] : files) {
        emit(context, out, path, std::move(bytes));
    }
    out.material = std::move(result);
}

} // namespace

Converted convert(const Context& context, const Job& job) {
    Converted out;
    if (!job.folder.empty()) {
        convert_map_folder(context, job, out);
        return out;
    }
    auto read = read_mod(context, job.path);
    if (!read) {
        out.errors.push_back(job.path + ": " + read.error().message);
        return out;
    }
    Bytes data = std::move(*read);
    const std::string key = fold(job.path);
    const auto ext = extension_of(key);
    const bool baking = context.purpose == Purpose::Bake;
    if (baking && native::is_material_path(key)) {
        convert_material(context, job, std::move(data), out);
    } else if (ext == ".e4m" && context.native_maps) {
        convert_map(context, job, std::move(data), out);
    } else if (ext == ".e4p" && context.native_prototypes) {
        convert_prototype(context, job, std::move(data), out);
    } else if (ext == ".v3o") {
        convert_model(context, job, std::move(data), out);
    } else if (ext == ".glb" || ext == ".gltf") {
        convert_gltf(context, job, std::move(data), out);
    } else if (ext == ".oemesh") {
        add_levels_of(context, out, job.path, data);
        keep(context, out, job.path, std::move(data));
    } else if (baking && job.model_texture_only &&
               (ext == ".png" || ext == ".tga" || ext == ".bmp" || ext == ".jpg" || ext == ".jpeg" || ext == ".dds")) {
        convert_texture(context, job, std::move(data), out);
    } else if (baking && ext == ".script" &&
               !mod_has(context, job.path + std::string(script::kCompiledScriptSuffix))) {
        const std::string compiled = script::write_compiled_legacy_script(
            std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
        emit(context, out, job.path, std::move(data));
        if (!compiled.empty()) {
            emit(context, out, job.path + std::string(script::kCompiledScriptSuffix),
                 Bytes(compiled.begin(), compiled.end()));
            out.conversion = "script -> preprocessed beside it";
        }
    } else {
        keep(context, out, job.path, std::move(data));
    }
    return out;
}

} // namespace oe::bake::detail
