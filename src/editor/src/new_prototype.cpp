#include "oe/editor/new_prototype.hpp"

#include "oe/codec/native/markers.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/project.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace oe::editor {
using model::PropertyNode;

namespace {

PropertyNode& child(PropertyNode& parent, const char* name) {
    parent.children.push_back({name, {}, {}, {}});
    return parent.children.back();
}

// UTF-8 Latin letters that have an ASCII base letter.
struct Plain {
    std::string_view from;
    char to;
};
constexpr Plain kPlain[] = {
    {"á", 'a'}, {"ä", 'a'}, {"à", 'a'}, {"â", 'a'}, {"ą", 'a'}, {"å", 'a'}, {"č", 'c'}, {"ć", 'c'},
    {"ç", 'c'}, {"ď", 'd'}, {"é", 'e'}, {"ě", 'e'}, {"è", 'e'}, {"ê", 'e'}, {"ë", 'e'}, {"ę", 'e'},
    {"í", 'i'}, {"î", 'i'}, {"ï", 'i'}, {"ĺ", 'l'}, {"ľ", 'l'}, {"ł", 'l'}, {"ň", 'n'}, {"ń", 'n'},
    {"ñ", 'n'}, {"ó", 'o'}, {"ö", 'o'}, {"ô", 'o'}, {"ő", 'o'}, {"ø", 'o'}, {"ŕ", 'r'}, {"ř", 'r'},
    {"š", 's'}, {"ś", 's'}, {"ť", 't'}, {"ú", 'u'}, {"ů", 'u'}, {"ü", 'u'}, {"ű", 'u'}, {"ý", 'y'},
    {"ž", 'z'}, {"ź", 'z'}, {"ż", 'z'}, {"ß", 's'}, {"Á", 'A'}, {"Ä", 'A'}, {"Č", 'C'}, {"Ď", 'D'},
    {"É", 'E'}, {"Ě", 'E'}, {"Í", 'I'}, {"Ľ", 'L'}, {"Ł", 'L'}, {"Ň", 'N'}, {"Ó", 'O'}, {"Ö", 'O'},
    {"Ř", 'R'}, {"Š", 'S'}, {"Ť", 'T'}, {"Ú", 'U'}, {"Ů", 'U'}, {"Ü", 'U'}, {"Ý", 'Y'}, {"Ž", 'Z'}};

// "base:" and "mod:" off, '/' between folders.
std::string relative_path(std::string_view path) {
    return vfs::parse(path).path;
}

// The path of a model or prototype as prototype files write it: the mod over the game.
std::string reference(std::string_view path) {
    return "mod:" + relative_path(path);
}

std::string e4p_of(const std::string& native) {
    return native.substr(0, native.size() - std::string_view(codec::native::kPrototypeExtension).size()) +
           ".e4p";
}

// "a/b.e4p" or "a/b.oeproto.toml" -> "a/b.oeproto.toml".
std::string source_of(const std::string& source) {
    return codec::native::native_prototype_path(source);
}

PropertyNode* top(model::PrototypeDefinition& definition) {
    for (PropertyNode& node : definition.tree.root.children) {
        if (node.name == "Prototype") {
            return &node;
        }
    }
    return nullptr;
}

} // namespace

std::string file_name_from(std::string_view name) {
    std::string out;
    bool gap = false;
    const auto add = [&](char c) {
        if (gap && !out.empty()) {
            out += '_';
        }
        gap = false;
        out += c;
    };
    for (std::size_t i = 0; i < name.size() && out.size() < 64;) {
        const char c = name[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') {
            add(c);
            ++i;
            continue;
        }
        const auto plain = std::find_if(std::begin(kPlain), std::end(kPlain), [&](const Plain& p) {
            return name.substr(i).starts_with(p.from);
        });
        if (plain != std::end(kPlain)) {
            add(plain->to);
            i += plain->from.size();
        } else {
            gap = true;
            ++i;
        }
    }
    return out;
}

const char* default_folder(PrototypeKind kind) {
    switch (kind) {
    case PrototypeKind::Vehicle:
        return "Prototypes/Vehicles";
    case PrototypeKind::Person:
        return "Prototypes/Persons";
    case PrototypeKind::House:
        return "Prototypes/Houses";
    case PrototypeKind::OpenHouse:
        return "Prototypes/OpenHouses";
    case PrototypeKind::Particle:
    case PrototypeKind::Object:
        break;
    }
    return "Prototypes/Objects";
}

model::PrototypeDefinition blank_prototype(PrototypeKind kind, const std::string& name,
                                           const std::string& model, const std::optional<Aabb>& bounds) {
    model::PrototypeDefinition out;
    PropertyNode& root = child(out.tree.root, "Prototype");
    const bool vehicle = kind == PrototypeKind::Vehicle, person = kind == PrototypeKind::Person,
               house = kind == PrototypeKind::House || kind == PrototypeKind::OpenHouse;
    const auto set = [&](const char* key, model::PropertyValue value) { root.set(key, std::move(value)); };
    const auto text = [&](const char* key, const char* value) { set(key, std::string(value)); };
    set("Name", name);
    set("isparticle", 0);
    set("ModelName", model.empty() ? std::string() : reference(model));
    text("HalfBurnedModelName", "");
    text("FullBurnedModelName", "");
    // Placement, TerrainClass and Flags: the values most of the game's files of the kind have.
    set("Placement", vehicle || person ? 6 : house ? 1 : 2);
    set("CastShadow", 1);
    set("ReceiveShadow", person || vehicle || house ? 1 : 0);
    set("Lit", person ? 1 : 0);
    set("Ambient", 0);
    set("PureAmbient", 0);
    set("Collision", 1);
    set("ShadowCull", 0);
    set("Flags", 0);
    set("TerrainClass", vehicle ? 1 : person ? 9 : 0);
    text("TerrainNameN", "Barricade");
    text("TerrainNameHB", "Barricade");
    text("TerrainNameFB", "Barricade");
    set("FakeShadow", vehicle || person ? 1 : 0);
    set("Reflection", vehicle ? 1 : 0);
    set("DirtSpot", vehicle ? 1 : 0);
    set("AlphaReflection", 0);
    if (vehicle) {
        set("Sound", 1);
        set("Gender", 0);
        set("TaskType", 0);
        text("Material", "EmVehicle_01");
        text("Driver", "");
        set("ResistanceShot", 0.0f);
        set("NumPassengers", 0);
        set("NumTransports", 0);
        set("SmokeLevelDuration", 1.5f);
    } else if (person) {
        set("Voice", -1);
        set("Gender", 0);
        set("Role", 1);
        set("SquadType", 0);
        text("Material", "Person");
        set("AnimalRole", 0);
    }

    child(root, "Children");
    PropertyNode& physics = child(root, "PhysicsObject");
    if (person) {
        physics.set("FileRef", std::string("mod:Prototypes/Persons/PersonPhysics.e4p"));
        physics.set("Enabled", 0);
        physics.set("UseAlwayPhysicsGeometry", 1);
    } else {
        physics.set("version", std::string("0.1"));
        physics.set("collMode", 4);
        physics.set("freezed", 1);
        physics.set("refBody", 0);
        physics.set("Enabled", 0);
        physics.set("UseAlwayPhysicsGeometry", vehicle ? 1 : 0);
        if (bounds) {
            const Vec3 lo = bounds->min, hi = bounds->max;
            const Vec3 size{hi.x - lo.x, hi.y - lo.y, hi.z - lo.z};
            const Vec3 middle{(lo.x + hi.x) / 2, (lo.y + hi.y) / 2, (lo.z + hi.z) / 2};
            if (std::isfinite(size.x + size.y + size.z) && size.x > 0 && size.y > 0 && size.z > 0) {
                physics.set("modelTransX", middle.x);
                physics.set("modelTransY", middle.y);
                physics.set("modelTransZ", middle.z);
                PropertyNode& body = child(physics, "RigidBody");
                body.set("collMode", 4);
                for (int i = 0; i < 9; ++i) {
                    body.set("R" + std::to_string(i), i % 4 == 0 ? 1.0f : 0.0f);
                }
                body.set("rollfrict", 0.25f);
                PropertyNode& shape = child(body, "Geom");
                shape.set("class", 1);
                shape.set("mass", vehicle ? 1000.0f : 10.0f);
                shape.set("density", 1.0f);
                shape.set("friction", 30.0f);
                shape.set("bounce", 0.2f);
                shape.set("bounceVel", 0.1f);
                shape.set("width", size.x);
                shape.set("height", size.y);
                shape.set("length", size.z);
            }
        }
    }
    child(root, "animations");
    child(root, "defanim").set("name", std::string("none"));
    PropertyNode& commands = child(root, "commands");
    if (vehicle || person) {
        child(commands, "command").set("name", std::string("MoveTo"));
    }
    return out;
}

Result<CreatedPrototype> make_prototype(const codec::legacy::FileReader& read, const NewPrototype& request) {
    if (request.name.empty() || request.name.size() > 100) {
        return make_error("Give it a name.");
    }
    if (request.file.empty() || file_name_from(request.file) != request.file) {
        return make_error("The file name has letters, digits, '_' and '-' only.");
    }
    std::string folder = relative_path(request.folder);
    while (!folder.empty() && folder.back() == '/') {
        folder.pop_back();
    }
    const std::string folded = vfs::fold_case(folder);
    if (folded != "prototypes" && !folded.starts_with("prototypes/")) {
        return make_error("The folder must be in Prototypes.");
    }
    CreatedPrototype out;
    out.path = folder + "/" + request.file + codec::native::kPrototypeExtension;
    const std::string e4p = e4p_of(out.path);
    if (read(reference(out.path)) || read(reference(e4p))) {
        return make_error(request.file + " is already there: choose another name.");
    }

    codec::native::Table table;
    if (request.start == PrototypeStart::Model) {
        if (request.model.empty()) {
            return make_error("Choose a model.");
        }
        model::PrototypeDefinition made =
            blank_prototype(request.kind, request.name, request.model, request.bounds);
        made.tree.path = reference(e4p);
        out.text = codec::native::write_prototype(made);
    } else {
        if (request.source.empty()) {
            return make_error("Choose what to start from.");
        }
        auto opened = codec::legacy::open_prototype(read, request.source);
        if (!opened) {
            return opened.error();
        }
        model::PrototypeDefinition made = std::move(opened->definition);
        made.origin.clear();
        made.extends.clear();
        made.tree.path = reference(e4p);
        PropertyNode* root = top(made);
        if (!root) {
            return make_error("The source is not a prototype.");
        }
        root->set("Name", request.name);
        if (!request.model.empty()) {
            root->set("ModelName", reference(request.model));
        }
        if (request.start == PrototypeStart::Copy) {
            out.text = codec::native::write_prototype(made);
        } else {
            auto base = codec::legacy::prototype_table_of(read, request.source);
            if (!base) {
                return base.error();
            }
            made.extends = reference(request.source);
            codec::native::Table own =
                codec::native::diff_prototype(*base, codec::native::prototype_table(made));
            out.text = codec::native::write_prototype_table(own);
        }
        // The markers of the name maps use, else of the native file's own name.
        const std::string from = relative_path(source_of(request.source));
        for (const std::string& of : {e4p_of(from), from}) {
            if (const auto markers = read(reference(codec::native::marker_path(of)))) {
                out.markers.assign(markers->begin(), markers->end());
                break;
            }
        }
    }
    return out;
}

Result<CreatedPrototype> create_prototype(const codec::legacy::FileReader& read,
                                          const std::filesystem::path& mod_folder,
                                          const NewPrototype& request) {
    auto made = make_prototype(read, request);
    if (!made) {
        return made;
    }
    const auto write = [&](const std::string& path, const std::string& text) -> Result<void> {
        const std::filesystem::path file = file_in_folder(mod_folder, path);
        if (file.empty()) {
            return make_error("The file is not inside the mod's folder.");
        }
        std::error_code error;
        if (std::filesystem::exists(file, error)) {
            return make_error(path + " is already there.");
        }
        std::filesystem::create_directories(file.parent_path(), error);
        if (error) {
            return make_error("cannot create the folder: " + error.message());
        }
        return write_file_atomic(
            file, ByteView(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
    };
    if (auto written = write(made->path, made->text); !written) {
        return written.error();
    }
    if (!made->markers.empty()) {
        // Beside it: the prototype is there even if this fails.
        static_cast<void>(write(codec::native::marker_path(e4p_of(made->path)), made->markers));
    }
    return made;
}

} // namespace oe::editor
