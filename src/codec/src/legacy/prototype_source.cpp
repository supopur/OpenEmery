#include "oe/codec/legacy/prototype_source.hpp"

#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/baked.hpp"

#include <algorithm>
#include <set>

namespace oe::codec::legacy {
namespace {

constexpr int kMaxExtendsDepth = 8;

std::string_view text_of(const Bytes& data) {
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool is_native_path(const std::string& path) {
    return lower(path).ends_with(native::kPrototypeExtension);
}

void remove_lights_node(model::PropertyDocument& doc) {
    for (model::PropertyNode& top : doc.root.children) {
        if (top.name != "Prototype") {
            continue;
        }
        for (std::size_t i = 0; i < top.children.size(); ++i) {
            if (top.children[i].name != "lights") {
                continue;
            }
            top.children.erase(top.children.begin() + static_cast<std::ptrdiff_t>(i));
            // Keep the grouping of the other children (it is almost always one group per child).
            std::size_t start = 0;
            for (std::size_t g = 0; g < top.child_groups.size(); ++g) {
                if (i < start + top.child_groups[g]) {
                    if (--top.child_groups[g] == 0) {
                        top.child_groups.erase(top.child_groups.begin() + static_cast<std::ptrdiff_t>(g));
                    }
                    break;
                }
                start += top.child_groups[g];
            }
            break;
        }
        break;
    }
}

// The file under a legacy name: an `.e4p` (the whole tree), or the baked form a baked mod keeps
// there (the tree without `<lights>`, and the lamps). Either way a legacy prototype to the engine.
struct LegacyFile {
    model::PropertyDocument tree;
    std::vector<model::Light> lamps;
    bool baked = false;
};

Result<LegacyFile> read_legacy(const FileReader& read, const std::string& path) {
    const auto data = read(path);
    if (!data) {
        return make_error(path + ": not found");
    }
    LegacyFile out;
    if (native::is_baked_prototype(*data)) {
        auto table = native::read_baked_prototype(*data);
        if (!table) {
            return make_error(path + ": " + table.error().message);
        }
        auto def = native::prototype_from_table(*table);
        if (!def) {
            return make_error(path + ": " + def.error().message);
        }
        out.tree = std::move(def->tree);
        out.lamps = std::move(def->lamps);
        out.baked = true;
        return out;
    }
    auto doc = read_e4p(*data);
    if (!doc) {
        return make_error(path + ": " + doc.error().message);
    }
    if (const model::PropertyNode* proto = doc->root.child("Prototype")) {
        out.lamps = read_lights(*proto);
    }
    out.tree = std::move(*doc);
    return out;
}

// The `hide` and `move` entries of a sidecar applied to the lamps (below).
void apply_sidecar(model::PrototypeDefinition& out, const model::LightSetup& sidecar);

struct Loaded {
    native::Table table; // complete
    bool native = false;
    std::string file;
    std::optional<native::Table> base;
    std::vector<std::string> warnings;
};

Result<Loaded> load_complete(const FileReader& read, const std::string& path, int depth,
                             std::set<std::string>& visited) {
    if (depth > kMaxExtendsDepth) {
        return make_error(path + ": extends goes more than " + std::to_string(kMaxExtendsDepth) + " deep");
    }
    if (!visited.insert(lower(native::native_prototype_path(path))).second) {
        return make_error(path + ": extends itself (a cycle)");
    }
    Loaded out;
    const std::string native_path = native::native_prototype_path(path);
    if (const auto data = read(native_path)) {
        auto own = native::parse_prototype(text_of(*data));
        if (!own) {
            return make_error(native_path + ": " + own.error().message);
        }
        out.native = true;
        out.file = native_path;
        const std::string extends = native::prototype_extends(*own);
        if (extends.empty()) {
            auto def = native::prototype_from_table(*own, &out.warnings);
            if (!def) {
                return make_error(native_path + ": " + def.error().message);
            }
            out.table = native::prototype_table(*def);
        } else {
            auto base = load_complete(read, extends, depth + 1, visited);
            if (!base) {
                return make_error(native_path + ": base " + base.error().message);
            }
            auto resolved = native::resolve_prototype(base->table, *own);
            if (!resolved) {
                return make_error(native_path + ": " + resolved.error().message);
            }
            out.table = std::move(*resolved);
            out.base = std::move(base->table);
        }
        return out;
    }
    if (is_native_path(path)) {
        return make_error(path + ": not found");
    }
    auto doc = read_legacy(read, path);
    if (!doc) {
        return make_error(doc.error().message);
    }
    model::LightSetup sidecar;
    bool has_sidecar = false;
    if (const auto data = read(native::light_setup_path(path))) {
        if (auto file = native::read_light_setup(text_of(*data))) {
            sidecar = std::move(file->setup);
            has_sidecar = true;
        } else {
            out.warnings.push_back(native::light_setup_path(path) + ": " + file.error().message);
        }
    }
    out.file = path;
    model::PrototypeDefinition converted;
    converted.origin = "legacy:" + path;
    converted.tree = std::move(doc->tree);
    converted.lamps = std::move(doc->lamps);
    if (!doc->baked) {
        remove_lights_node(converted.tree);
    }
    if (has_sidecar) {
        apply_sidecar(converted, sidecar);
    }
    out.table = native::prototype_table(converted);
    return out;
}

} // namespace

std::vector<std::string> prototype_file_names(const std::string& path) {
    if (is_native_path(path)) {
        return {path};
    }
    return {native::baked_prototype_path(path), native::native_prototype_path(path), path};
}

model::PrototypeDefinition convert_prototype(const model::PropertyDocument& doc, const std::string& source,
                                             const model::LightSetup* sidecar) {
    model::PrototypeDefinition out;
    out.origin = "legacy:" + source;
    out.tree = doc;
    if (const model::PropertyNode* proto = doc.root.child("Prototype")) {
        out.lamps = read_lights(*proto);
    }
    remove_lights_node(out.tree);
    if (sidecar) {
        apply_sidecar(out, *sidecar);
    }
    return out;
}

namespace {

void apply_sidecar(model::PrototypeDefinition& out, const model::LightSetup& sidecar) {
    out.setup = sidecar;
    model::LightSetup& setup = out.setup;
    // `move`: the lamp's corona somewhere else; `index` counts the lamps of that id in file order.
    std::vector<model::LightMove> kept_moves;
    for (const model::LightMove& m : setup.moves) {
        std::uint32_t n = 0;
        bool found = false;
        for (model::Light& l : out.lamps) {
            if (l.id == m.legacy) {
                if (!m.index || *m.index == n) {
                    l.position = m.position;
                    found = true;
                }
                ++n;
            }
        }
        if (!found) {
            kept_moves.push_back(m); // a lamp of an attached prototype: the renderer still moves it
        }
    }
    setup.moves = std::move(kept_moves);
    // `hide`: the lamps of these ids draw nothing, unless a sidecar light takes the id over.
    std::set<std::uint32_t> taken;
    for (const model::SetupLight& l : setup.lights) {
        taken.insert(l.legacy.begin(), l.legacy.end());
    }
    std::vector<std::uint32_t> kept_hidden;
    for (const std::uint32_t id : setup.hidden) {
        const bool own = std::any_of(out.lamps.begin(), out.lamps.end(), [&](const auto& l) { return l.id == id; });
        if (!own) {
            kept_hidden.push_back(id);
        } else if (taken.contains(id)) {
            kept_hidden.push_back(id); // taken over: the lamp stays for the light that shows it
        }
    }
    std::erase_if(out.lamps, [&](const model::Light& l) {
        return std::find(setup.hidden.begin(), setup.hidden.end(), l.id) != setup.hidden.end() &&
               !taken.contains(l.id);
    });
    setup.hidden = std::move(kept_hidden);
}

} // namespace

Result<native::Table> prototype_table_of(const FileReader& read, const std::string& path) {
    std::set<std::string> visited;
    auto loaded = load_complete(read, path, 0, visited);
    if (!loaded) {
        return make_error(loaded.error().message);
    }
    return std::move(loaded->table);
}

Result<OpenedPrototype> open_prototype(const FileReader& read, const std::string& path) {
    std::set<std::string> visited;
    auto loaded = load_complete(read, path, 0, visited);
    if (!loaded) {
        return make_error(loaded.error().message);
    }
    auto def = native::prototype_from_table(loaded->table, &loaded->warnings);
    if (!def) {
        return make_error(def.error().message);
    }
    OpenedPrototype out;
    out.definition = std::move(*def);
    out.native = loaded->native;
    out.file = std::move(loaded->file);
    out.base = std::move(loaded->base);
    out.warnings = std::move(loaded->warnings);
    return out;
}

Result<PrototypeSource> read_prototype_source(const FileReader& read, const std::string& path) {
    PrototypeSource out;
    const auto baked = native::baked_prototype_path(path);
    auto binary = read(baked);
    if (binary || is_native_path(path) || read(native::native_prototype_path(path))) {
        auto table = [&]() -> Result<native::Table> {
            if (binary) {
                return native::read_baked_prototype(*binary);
            }
            std::set<std::string> visited;
            auto loaded = load_complete(read, path, 0, visited);
            if (!loaded) {
                return loaded.error();
            }
            out.warnings = std::move(loaded->warnings);
            return std::move(loaded->table);
        }();
        if (!table) {
            return make_error((binary ? baked : path) + ": " + table.error().message);
        }
        auto def = native::prototype_from_table(*table, &out.warnings);
        if (!def) {
            return make_error(def.error().message);
        }
        out.tree = std::move(def->tree);
        out.lamps = std::move(def->lamps);
        out.setup = std::move(def->setup);
        out.native = true;
        out.file = binary ? baked : native::native_prototype_path(path);
        return out;
    }
    auto doc = read_legacy(read, path);
    if (!doc) {
        return make_error(doc.error().message);
    }
    out.lamps = std::move(doc->lamps);
    out.tree = std::move(doc->tree);
    out.file = path;
    return out;
}

Result<model::PropertyDocument> read_prototype_tree(const FileReader& read, const std::string& path) {
    if (!is_native_path(path) && !read(native::native_prototype_path(path)) &&
        !read(native::baked_prototype_path(path))) {
        auto doc = read_legacy(read, path);
        if (!doc) {
            return doc.error();
        }
        return std::move(doc->tree);
    }
    auto source = read_prototype_source(read, path);
    if (!source) {
        return source.error();
    }
    return std::move(source->tree);
}

} // namespace oe::codec::legacy
