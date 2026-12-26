#include "oe/bake/project.hpp"

#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/native/baked.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/editor/map_picture.hpp"
#include "oe/editor/map_properties.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <set>

namespace oe::bake {
namespace {
namespace fs = std::filesystem;
namespace native = codec::native;

fs::path utf8(const std::string& path) {
    return fs::path(std::u8string(path.begin(), path.end()));
}

// Include the filename and byte count so splitting an input in two changes the key.
struct Fingerprint {
    std::uint64_t hash = 14695981039346656037ull;

    void add(std::string_view name, ByteView bytes) {
        for (const auto c : name) {
            hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        }
        hash = (hash ^ bytes.size()) * 1099511628211ull;
        for (const auto byte : bytes) {
            hash = (hash ^ byte) * 1099511628211ull;
        }
    }

    std::string text() const { return std::to_string(hash); }
};

bool safe_target(const fs::path& root, const fs::path& relative) {
    if (relative.empty() || relative.has_root_path()) {
        return false;
    }
    auto path = root;
    std::error_code ec;
    for (const auto& part : relative) {
        if (part == ".." || part == ".") {
            return false;
        }
        path /= part;
        if (fs::is_symlink(path, ec) || (ec && ec != std::errc::no_such_file_or_directory)) {
            return false;
        }
    }
    path += ".tmp";
    return !fs::is_symlink(path, ec) && (!ec || ec == std::errc::no_such_file_or_directory);
}

struct Job {
    fs::path root;
    vfs::Vfs files;
    Report report;
    native::Table inputs, outputs;
    native::FileSet prototypes;
    std::map<std::string, std::vector<std::string>> children;
    std::set<std::string> missing;

    void error(const std::string& name, const std::string& why) {
        report.errors.push_back(name + ": " + why);
    }

    void publish(const std::string& name, ByteView bytes, bool record = true) {
        const auto relative = fs::path(".oe-bake") / utf8(name);
        if (!safe_target(root, relative)) {
            return error(name, "unsafe output path");
        }
        const auto target = root / relative;
        if (record) {
            Fingerprint key;
            key.add(name, bytes);
            outputs.set(name, key.text());
        }
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            return error(name, ec.message());
        }
        if (auto old = editor::read_file(target); old && std::ranges::equal(*old, bytes)) {
            report.unchanged += record;
            return;
        }
        if (auto saved = editor::write_file_atomic(target, bytes); !saved) {
            return error(name, saved.error().message);
        }
        report.written += record;
    }

    void check_prototype(const std::string& owner, const std::string& path) {
        if (!path.empty() && !files.exists(path) && !files.exists(native::native_prototype_path(path)) &&
            !files.exists(native::baked_prototype_path(path)) && missing.insert(owner + "\n" + path).second) {
            report.warnings.push_back(owner + ": missing prototype " + path);
        }
    }

    void map(const std::string& name) {
        const auto folder = root / utf8(name);
        std::error_code ec;
        if (fs::exists(folder / ".oesave", ec) || ec) {
            return error(name, "unfinished save, recover the map first");
        }
        auto sources = editor::read_map_folder(folder, false);
        if (!sources) {
            return error(name, sources.error().message);
        }
        const auto target = name + ".oemap";
        Fingerprint key;
        for (const auto& [path, data] : *sources) {
            key.add(path, data);
        }
        inputs.set(target, key.text());
        auto old = editor::read_file(root / ".oe-bake" / utf8(target));
        native::NativeMap decoded;
        auto baked = native::bake_map(*sources, old ? ByteView(*old) : ByteView{}, &report.reused_blocks,
                                      &decoded);
        if (!baked) {
            return error(name, baked.error().message);
        }
        const auto& m = decoded.map;
        const auto problems = editor::settings_problems(
            {m.time_gradient, m.start_time, m.environment, m.boundaries, m.scoring, m.conditions});
        for (const auto& problem : problems) {
            report.warnings.push_back(name + ": " + problem);
        }
        for (const auto& object : m.objects) {
            check_prototype(name, object.prototype);
        }
        for (const auto& entity : m.entities) {
            for (const auto& spawn : entity.spawns) {
                check_prototype(name, spawn.prototype);
            }
        }
        if (!decoded.picture.empty()) {
            auto image = codec::image::read_image(decoded.picture);
            if (!image) {
                return error(name + "/minimap.png", image.error().message);
            }
            auto dds = editor::picture_dds(*image);
            if (!dds) {
                return error(name + "/minimap.png", dds.error().message);
            }
            publish(name + ".dds", *dds);
        }
        publish(target, *baked);
    }

    void prototype(const std::string& name) {
        Fingerprint key;
        auto opened = codec::legacy::open_prototype([&](const std::string& path) -> std::optional<Bytes> {
            auto data = files.read(path);
            if (!data) {
                return std::nullopt;
            }
            key.add(path, *data);
            return std::move(*data);
        }, name);
        if (!opened) {
            return error(name, opened.error().message);
        }
        for (const auto& warning : opened->warnings) {
            report.warnings.push_back(name + ": " + warning);
        }
        const auto* node = opened->definition.tree.root.child("Prototype");
        if (!node) {
            return error(name, "missing Prototype node");
        }
        if (const auto model = node->get_string("ModelName");
            model && !model->empty() && !files.exists(*model) && !files.exists(native::baked_mesh_path(*model))) {
            report.warnings.push_back(name + ": missing model " + *model);
        }
        auto& edges = children[vfs::fold_case(name)];
        for (const auto& list : node->children) {
            for (const auto& child : list.children) {
                const auto ref = child.get_string("Filename");
                if (child.name != "Child" || !ref || ref->empty()) {
                    continue;
                }
                check_prototype(name + " / " + list.name, *ref);
                const auto parsed = vfs::parse(*ref);
                if (parsed.device != "base") {
                    edges.push_back(vfs::fold_case(native::native_prototype_path(parsed.path)));
                }
            }
        }
        const auto target = native::baked_prototype_path(name);
        inputs.set(target, key.text());
        auto old = editor::read_file(root / ".oe-bake" / utf8(target));
        auto baked = native::bake_prototype(opened->definition, old ? ByteView(*old) : ByteView{},
                                            &report.reused_blocks);
        if (!baked) {
            return error(name, baked.error().message);
        }
        prototypes.emplace(target, std::move(*baked));
    }

    void mesh(const std::string& name) {
        auto data = files.read(name);
        if (!data) {
            return error(name, "cannot read model");
        }
        Fingerprint key;
        key.add(name, *data);
        codec::gltf::ImportSettings settings;
        const std::size_t dot = name.find_last_of('.');
        const std::size_t slash = name.find_last_of("/\\");
        const std::string stem = (dot != std::string::npos && (slash == std::string::npos || dot > slash))
                                     ? name.substr(0, dot)
                                     : name;
        const std::string settings_path = stem + ".import.toml";
        if (files.exists(settings_path)) {
            if (auto text = files.read(settings_path)) {
                key.add(settings_path, *text);
                if (auto parsed = codec::gltf::parse_import_settings(
                        std::string_view(reinterpret_cast<const char*>(text->data()), text->size()))) {
                    settings = *parsed;
                } else {
                    report.warnings.push_back(settings_path + ": " + parsed.error().message);
                }
            }
        }
        const std::string dir = slash == std::string::npos ? "" : name.substr(0, slash);
        auto imported = codec::gltf::read_gltf(*data, settings, [&](const std::string& rel) -> std::optional<Bytes> {
            const std::string full = dir.empty() ? rel : dir + "/" + rel;
            auto ext = files.read(full);
            if (!ext) {
                return std::nullopt;
            }
            key.add(full, *ext);
            return std::move(*ext);
        });
        if (!imported) {
            return error(name, imported.error().message);
        }
        for (const auto& warning : imported->warnings) {
            report.warnings.push_back(name + ": " + warning);
        }
        native::BakedMesh bm;
        bm.mesh = std::move(imported->mesh);
        bm.animations = std::move(imported->animations);
        bm.material_image = std::move(imported->material_image);
        bm.images.reserve(imported->images.size());
        for (auto& img : imported->images) {
            bm.images.push_back({std::move(img.name), std::move(img.uri), std::move(img.data)});
        }
        const auto target = native::baked_mesh_path(name);
        inputs.set(target, key.text());
        auto old = editor::read_file(root / ".oe-bake" / utf8(target));
        auto baked = native::bake_mesh(bm, old ? ByteView(*old) : ByteView{}, &report.reused_blocks);
        if (!baked) {
            return error(name, baked.error().message);
        }
        publish(target, *baked);
    }

    void check_children() {
        // Iterative DFS: a malformed mod can contain arbitrarily long chains.
        std::set<std::string> active, done;
        for (const auto& [root_name, edges] : children) {
            if (done.contains(root_name)) {
                continue;
            }
            std::vector<std::pair<std::string, std::size_t>> stack{{root_name, 0}};
            active.insert(root_name);
            while (!stack.empty()) {
                auto& [name, next] = stack.back();
                const auto& refs = children.at(name);
                if (next == refs.size()) {
                    active.erase(name);
                    done.insert(name);
                    stack.pop_back();
                    continue;
                }
                const auto& child = refs[next++];
                if (active.contains(child)) {
                    error(name, "child cycle through " + child);
                } else if (children.contains(child) && !done.contains(child)) {
                    active.insert(child);
                    stack.emplace_back(child, 0);
                }
            }
        }
    }
};
} // namespace

namespace {
void run(Job& job, const std::vector<fs::path>& below) {
    const fs::path& root = job.root;
    std::set<std::string> inputs;
    auto layers = below;
    layers.push_back(root);
    for (std::size_t i = 0; i < layers.size(); ++i) {
        auto mount = vfs::DirectoryMount::open(layers[i]);
        if (!mount) {
            job.error("mount", mount.error().message);
            return;
        }
        if (i + 1 == layers.size()) {
            (*mount)->for_each([&](const std::string& path) {
                const auto key = vfs::fold_case(path);
                if ((key.starts_with("maps/") && key.ends_with("/map.toml")) ||
                    key.ends_with(native::kPrototypeExtension) || key.ends_with(".glb") || key.ends_with(".gltf")) {
                    if (!key.starts_with(".") && safe_target(root, utf8(path))) {
                        inputs.insert(path);
                    }
                }
            });
        }
        job.files.add_mount(std::to_string(i), std::move(*mount));
    }
    const auto cache = fs::path(".oe-bake");
    if (!safe_target(root, cache)) {
        job.error("project", "unsafe bake folder");
        return;
    }
    if (inputs.empty()) {
        job.error("project", "no native maps, prototypes or models to bake");
        return;
    }
    std::error_code ec;
    fs::create_directories(root / cache, ec);
    editor::FileLock lock;
    if (ec || !safe_target(root, cache / "lock") || !lock.try_lock(root / cache / "lock")) {
        job.error("project", "cannot lock the bake folder");
        return;
    }
    // a.glb and a.gltf would both be a.oemesh: bake neither.
    std::map<std::string, std::vector<std::string>> meshes;
    for (const auto& path : inputs) {
        const auto key = vfs::fold_case(path);
        if (key.ends_with(".glb") || key.ends_with(".gltf")) {
            meshes[vfs::fold_case(native::baked_mesh_path(path))].push_back(path);
        }
    }
    for (const auto& path : inputs) {
        const auto key = vfs::fold_case(path);
        try {
            if (key.ends_with("/map.toml")) {
                job.map(path.substr(0, path.size() - 9));
            } else if (key.ends_with(".glb") || key.ends_with(".gltf")) {
                const auto target = native::baked_mesh_path(path);
                const auto& sources = meshes[vfs::fold_case(target)];
                if (sources.size() > 1) {
                    job.error(path, "more than one model bakes to " + target + ", rename one");
                } else {
                    job.mesh(path);
                }
            } else {
                job.prototype(path);
            }
        } catch (const std::exception& e) {
            job.error(path, e.what());
        }
    }
    job.check_children();
    if (job.report.errors.empty()) {
        for (const auto& [name, data] : job.prototypes) {
            job.publish(name, data);
        }
    }
    if (job.report.errors.empty()) {
        native::Table manifest;
        manifest.set("version", 1);
        manifest.set("inputs", std::move(job.inputs));
        manifest.set("outputs", std::move(job.outputs));
        const auto text = native::write_toml(manifest);
        job.publish("manifest.toml", Bytes(text.begin(), text.end()), false);
    }
}
} // namespace

Report project(const fs::path& root, const std::vector<fs::path>& below) {
    Job job;
    // Callers run this on a worker: an escaped exception would end the editor.
    try {
        job.root = root;
        run(job, below);
    } catch (const std::exception& e) {
        job.error("bake", e.what());
    } catch (...) {
        job.error("bake", "unexpected failure");
    }
    return job.report;
}

} // namespace oe::bake
