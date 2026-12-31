// oe-tool: command-line access to the engine's file layers, for development and
// compatibility testing. See `oe-tool help`.

#include "map_tile.hpp"
#include "assets.hpp"
#include "mod_bake.hpp"
#include "oe/bake/project.hpp"
#include "oe/codec/gltf/gltf.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4mod.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fonts.hpp"
#include "oe/codec/legacy/lights.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/smu.hpp"
#include "oe/codec/legacy/tex.hpp"
#include "oe/codec/legacy/v3o.hpp"
#include "oe/codec/legacy/vmo.hpp"
#include "oe/codec/legacy/vsf.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/codec/native/lights.hpp"
#include "oe/codec/native/floor_import.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/prototype.hpp"
#include "oe/editor/map_document.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/model/light_convert.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"
#include "scripts.hpp"
#include "script_bench.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

bool ends_with_folded(const std::string& path, std::string_view ext) {
    return path.size() >= ext.size() && oe::vfs::fold_case(path.substr(path.size() - ext.size())) == ext;
}

// Result of checking files of one format with its codec.
struct FormatCheck {
    std::size_t files = 0, ok = 0, round_trip_ok = 0, round_trip_tested = 0;
    std::map<std::string, std::size_t> variants;
    std::map<std::string, std::size_t> warnings; // warning kind -> files with it
    std::vector<std::string> failures;
};

std::size_t count_grouped_nodes(const oe::model::PropertyNode& n) {
    std::size_t total = n.child_groups.empty() ? 0 : 1;
    for (const auto& c : n.children) {
        total += count_grouped_nodes(c);
    }
    return total;
}

void check_prototype(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    using namespace oe::codec::legacy;
    ++c.files;
    E4pEncoding enc{};
    auto doc = read_e4p(data, &enc);
    if (!doc) {
        c.failures.push_back(rel + ": " + doc.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[enc == E4pEncoding::Binary ? "binary" : "xml"];
    if (enc == E4pEncoding::Binary) {
        if (count_grouped_nodes(doc->root) != 0) {
            ++c.variants["binary-with-multi-node-groups"];
        }
        ++c.round_trip_tested;
        auto written = write_e4p_binary(*doc);
        if (written && *written == data) {
            ++c.round_trip_ok;
        } else {
            c.failures.push_back(rel + ": binary round trip differs");
        }
    }
}

void check_model(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    ++c.files;
    std::vector<std::string> warnings;
    auto mesh = oe::codec::legacy::read_v3o(data, &warnings);
    if (!mesh) {
        c.failures.push_back(rel + ": " + mesh.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[warnings.empty() ? "clean" : "with-warnings"];
    ++c.variants[!mesh->bones.empty() ? "skinned" : !mesh->morph_animations.empty() ? "morph" : "rigid"];
    for (const auto& w : warnings) {
        ++c.warnings[w.substr(0, w.find(" ("))];
    }
}

void check_animation(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    using namespace oe::codec::legacy;
    ++c.files;
    VmoVariant variant{};
    auto set = read_vmo(data, &variant);
    if (!set) {
        c.failures.push_back(rel + ": " + set.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[variant == VmoVariant::Int16Bounds ? "VMOTA" : "VMOTC"];
    ++c.round_trip_tested;
    auto written = write_vmo(*set, variant);
    if (written && *written == data) {
        ++c.round_trip_ok;
    } else {
        c.failures.push_back(rel + ": round trip differs");
    }
}

void check_smu(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    ++c.files;
    auto mesh = oe::codec::legacy::read_smu(data);
    if (!mesh) {
        c.failures.push_back(rel + ": " + mesh.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[mesh->vertices.empty() ? "empty" : "non-empty"];
    ++c.round_trip_tested;
    if (oe::codec::legacy::write_smu(*mesh) == data) {
        ++c.round_trip_ok;
    } else {
        c.failures.push_back(rel + ": round trip differs");
    }
}

// Bitmap fonts. `.def` is checked everywhere: no other kind of .def file exists
// in the known corpora.
void check_font(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    using namespace oe::codec::legacy;
    ++c.files;
    const bool xff = ends_with_folded(rel, ".xff"), vfn = ends_with_folded(rel, ".vfn");
    auto font = xff ? read_xff(data) : vfn ? read_vfn(data) : read_def(data);
    if (!font) {
        c.failures.push_back(rel + ": " + font.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[xff ? "xff" : vfn ? "vfn" : "def"];
}

void check_map(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    using namespace oe::codec::legacy;
    ++c.files;
    auto map = read_e4m(data);
    if (!map) {
        c.failures.push_back(rel + ": " + map.error().message);
        return;
    }
    ++c.ok;
    ++c.variants["v" + std::to_string(map->extra.get_int("v2").value_or(0))];
    ++c.round_trip_tested;
    auto written = write_e4m(*map);
    if (written && *written == data) {
        ++c.round_trip_ok;
    } else {
        c.failures.push_back(rel + ": round trip differs" +
                             (written ? "" : " (" + written.error().message + ")"));
    }
}

void check_floor_texture(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    using namespace oe::codec::legacy;
    ++c.files;
    auto texture = read_eft(data);
    if (!texture) {
        c.failures.push_back(rel + ": " + texture.error().message);
        return;
    }
    ++c.ok;
    ++c.round_trip_tested;
    auto written = write_eft(*texture);
    if (written && *written == data) {
        ++c.round_trip_ok;
    } else {
        c.failures.push_back(rel + ": round trip differs");
    }
}

void check_xml(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    ++c.files;
    auto doc = oe::codec::legacy::read_legacy_xml(data);
    if (!doc) {
        c.failures.push_back(rel + ": " + doc.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[doc->root.children.size() == 1 ? "one-root" : "several-roots"];
}

void check_texture(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    ++c.files;
    auto texture = oe::codec::legacy::read_tex(data);
    if (!texture) {
        c.failures.push_back(rel + ": " + texture.error().message);
        return;
    }
    ++c.ok;
    ++c.variants[texture->format == oe::model::PixelFormat::R16 ? "16-bit" : "24-bit"];
}

void check_shader_library(const std::string& rel, const oe::Bytes& data, FormatCheck& c) {
    ++c.files;
    auto doc = oe::codec::legacy::read_vsf(data);
    if (!doc) {
        c.failures.push_back(rel + ": " + doc.error().message);
        return;
    }
    ++c.ok;
    for (const auto& block : doc->root.children) {
        ++c.variants[block.name];
    }
}

// One row per checked format: a label, the file extensions, and the check.
struct FormatChecker {
    const char* label;
    std::vector<std::string_view> extensions;
    void (*check)(const std::string&, const oe::Bytes&, FormatCheck&);
};

const std::vector<FormatChecker>& format_checkers() {
    static const std::vector<FormatChecker> checkers = {
        {"prototypes (.e4p/.e3p)", {".e4p", ".e3p"}, check_prototype},
        {"models (.v3o)", {".v3o"}, check_model},
        {"animations (.vmo)", {".vmo"}, check_animation},
        {"smut patches (.smu)", {".smu"}, check_smu},
        {"fonts (.xff/.vfn/.def)", {".xff", ".vfn", ".def"}, check_font},
        {"maps (.e4m)", {".e4m"}, check_map},
        {"XML (.xml)", {".xml"}, check_xml},
        {"raw textures (.tex)", {".tex"}, check_texture},
        {"shader libraries (.vsf)", {".vsf"}, check_shader_library},
        {"floor textures (.eft)", {".eft"}, check_floor_texture},
    };
    return checkers;
}

void print_check(const char* name, const FormatCheck& c) {
    if (c.files == 0) {
        return;
    }
    std::printf("%s: read %zu/%zu", name, c.ok, c.files);
    for (const auto& [v, n] : c.variants) {
        std::printf(" %s=%zu", v.c_str(), n);
    }
    if (c.round_trip_tested) {
        std::printf(", byte-exact round trip %zu/%zu", c.round_trip_ok, c.round_trip_tested);
    }
    std::printf("\n");
    for (const auto& [w, n] : c.warnings) {
        std::printf("  warning in %zu files: %s\n", n, w.c_str());
    }
    for (std::size_t i = 0; i < c.failures.size() && i < 20; ++i) {
        std::printf("  fail: %s\n", c.failures[i].c_str());
    }
}

constexpr const char* kUsage = R"(oe-tool - OpenEmery development tool

Usage:
  oe-tool ls     --base <dir> [--mod <dir>]...          list visible files (mods override base)
  oe-tool cat    --base <dir> [--mod <dir>]... <path>   write a file to stdout, container unwrapped
  oe-tool prototype-convert --base <dir> [--mod <dir>]... <prototype.e4p>
                                                        print the complete native prototype including lights
            [--name <name>] [--path <new-path>] [--strip-commands] [--remove-child <name>]...
  oe-tool lights-convert --base <dir> [--mod <dir>]... <prototype.e4p>
                                                        print a light sidecar made of the prototype's
                                                        blue and special lights (docs/modding/vehicle-lights.md)
  oe-tool bake [--base <Data dir>] [--mod <lower mod>]... <project>
                                                        bake saved native maps and prototypes into .oe-bake/
  oe-tool mod-bake --base <Data dir> [--mod <lower mod>]... <mod dir> <out.oemod>
                                                        the mod as one file: converted, without unused files
  oe-tool mod-export --base <Data dir> [--mod <lower mod>]... <mod dir> <out dir>
                                                        the same as an editable folder
  oe-tool mod-unused --base <Data dir> [--mod <lower mod>]... <mod dir>
                                                        report what would not be kept
            (all three: --report <file[.toml]>; docs/modding/packaging.md)
  oe-tool mod-toml <mod dir>                            write mod.toml from the legacy e4mod.info
  oe-tool map-import --base <dir> [--mod <dir>]... --out <folder> <map.e4m>
                                                        save a legacy map as a native map folder
                                                        (docs/formats/native-map.md) and check that it
                                                        reads back the same
  oe-tool map-tile --base <dir> [--mod <dir>]... --out <folder> [--own-models <mod dir>] <map.e4m> <nx> <ny>
                                                        copies of a map side by side, to measure large
                                                        maps; --own-models: each with models of its own
  oe-tool material-pack --out <base> <normal or strength> <height> <roughness> <metallic> <ao> <emission> <f0>
  oe-tool material-import [--force] <zip|folder|picture> <mod dir> [name]
                                                        make a material of downloaded pictures: copies them to
                                                        <mod>/Materials/<name>/ and writes <name>.oemat.toml there
                                                        (docs/modding/materials.md)
  oe-tool material-check <mod dir>...                   read every .oemat.toml: warnings and texture sizes
  oe-tool material-ball <mod dir> <material path> <out.png> [size]
                                                        the ball the editor shows a material with
  oe-tool floor-import [--mip-filter linear|srgb] [--no-mips] [--fast] [--threads <n>] --out <folder> <image>
                                                        cut a ground picture (PNG, JPEG, TGA, BMP; square, north up,
                                                        a multiple of 16 pixels) into the 16 x 16 tiles of a native
                                                        floor, BC1 with mip levels (D-127). A legacy map uses it
                                                        when <folder> is named like its .eft with .floor for the
                                                        extension (Maps/map.eft -> Maps/map.floor)
  oe-tool glb-export --base <dir> [--mod <dir>]... --out <file.glb> <model.v3o>
                                                        write a legacy model as a binary glTF (static models;
                                                        textures stay files, named in the glTF)
  oe-tool glb-check <file.glb|file.gltf>...             import each with cgltf and report counts and warnings
  oe-tool e4mod-extract [--list] [--no-subdir] [--out <dir>] <file.e4mod>
                                                        list or extract a legacy .e4mod (E4MP) mod package
                                                        (creates <dir>/<mod name>/ unless --no-subdir)
  oe-tool corpus <dir>...                               read every file through the VFS and the codecs, report
  oe-tool missions <game dir> [<mod dir>]...            run campaign maps for base and each mod separately
  oe-tool scripts <game dir> [<mod dir>]...             load every .script into the script host, call its
                                                        functions against the stub API, report per corpus
  oe-tool script-bench [opts] <game dir> [<mod dir>]... repeatable script performance benchmark (Base, BFERF, KH)
  oe-tool assets [--cache <file>] [--missing] <game dir> [<mod dir>]...
                                                        build the editor's asset database and report it

<path> may use '\' or '/', any letter case, and the "mod:" prefix.
<dir> for the base game is its Data folder; for a mod, the mod's root folder.
)";

struct Options {
    std::string base;
    std::vector<std::string> mods;
    std::vector<std::string> positional;
    std::string out;
    std::string prototype_name;
    std::string prototype_path;
    std::vector<std::string> remove_children;
    bool strip_commands = false;
    std::string mip_filter;  // floor-import: "linear" (default) or "srgb"
    bool no_mips = false;    // floor-import
    bool fast = false;       // floor-import: one refinement step a block
    bool list = false;       // e4mod-extract: list entries without writing
    bool no_subdir = false;  // e4mod-extract: extract directly into --out
    unsigned threads = 0;    // floor-import: 0 is one for each core
    std::string own_models;  // map-tile: the mod folder for each copy's own models
};

bool parse_options(int argc, char** argv, int first, Options& opt) {
    const bool convert = std::string_view(argv[1]) == "prototype-convert";
    for (int i = first; i < argc; ++i) {
        const std::string_view a = argv[i];
        if ((a == "--base" || a == "--mod") && i + 1 < argc) {
            (a == "--base" ? opt.base : opt.mods.emplace_back()) = argv[++i];
        } else if (convert && a == "--strip-commands") {
            opt.strip_commands = true;
        } else if (convert && a == "--remove-child" && i + 1 < argc) {
            opt.remove_children.emplace_back(argv[++i]);
        } else if (convert && a == "--name" && i + 1 < argc) {
            opt.prototype_name = argv[++i];
        } else if (convert && a == "--path" && i + 1 < argc) {
            opt.prototype_path = argv[++i];
        } else if (a == "--out" && i + 1 < argc) {
            opt.out = argv[++i];
        } else if (a == "--mip-filter" && i + 1 < argc) {
            opt.mip_filter = argv[++i];
        } else if (a == "--threads" && i + 1 < argc) {
            opt.threads = static_cast<unsigned>(std::strtoul(argv[++i], nullptr, 10));
        } else if (a == "--no-mips") {
            opt.no_mips = true;
        } else if (a == "--fast") {
            opt.fast = true;
        } else if (a == "--own-models" && i + 1 < argc) {
            opt.own_models = argv[++i];
        } else if (a == "--list") {
            opt.list = true;
        } else if (a == "--no-subdir") {
            opt.no_subdir = true;
        } else if (a.starts_with("--")) {
            std::fprintf(stderr, "unknown option %s\n", argv[i]);
            return false;
        } else {
            opt.positional.emplace_back(a);
        }
    }
    return true;
}

bool build_vfs(const Options& opt, oe::vfs::Vfs& vfs) {
    if (opt.base.empty()) {
        std::fprintf(stderr, "--base <dir> is required\n");
        return false;
    }
    auto add = [&](const std::string& name, const std::string& dir) {
        auto m = oe::vfs::open_mount(dir);
        if (!m) {
            std::fprintf(stderr, "%s\n", m.error().message.c_str());
            return false;
        }
        vfs.add_mount(name, std::move(*m));
        return true;
    };
    if (!add("base", opt.base)) {
        return false;
    }
    for (std::size_t i = 0; i < opt.mods.size(); ++i) {
        if (!add("mod" + std::to_string(i), opt.mods[i])) {
            return false;
        }
    }
    return true;
}

int cmd_ls(const Options& opt) {
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) {
        return 2;
    }
    auto files = vfs.list();
    std::sort(files.begin(), files.end());
    for (const auto& f : files) {
        std::printf("%s\n", f.c_str());
    }
    return 0;
}

int cmd_cat(const Options& opt) {
    if (opt.positional.size() != 1) {
        std::fprintf(stderr, "cat needs exactly one path\n");
        return 2;
    }
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) {
        return 2;
    }
    oe::vfs::ReadInfo info;
    auto data = vfs.read(opt.positional[0], &info);
    if (!data) {
        std::fprintf(stderr, "%s\n", data.error().message.c_str());
        return 1;
    }
    std::fwrite(data->data(), 1, data->size(), stdout);
    std::fprintf(stderr, "[%s] %s%s\n", info.mount_name.c_str(), info.stored_path.c_str(),
                 info.was_container ? " (container unwrapped)" : "");
    return 0;
}

// The lights of a prototype and of the parts attached to it.
bool gather_lights(oe::vfs::Vfs& vfs, const std::string& path, int depth,
                   std::vector<oe::model::Light>& out) {
    auto data = vfs.read(path);
    if (!data) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), data.error().message.c_str());
        return false;
    }
    auto doc = oe::codec::legacy::read_e4p(*data);
    if (!doc) {
        std::fprintf(stderr, "%s: %s\n", path.c_str(), doc.error().message.c_str());
        return false;
    }
    const oe::model::PropertyNode* proto = doc->root.child("Prototype");
    if (!proto) {
        std::fprintf(stderr, "%s: no Prototype node\n", path.c_str());
        return false;
    }
    for (oe::model::Light& light : oe::codec::legacy::read_lights(*proto)) {
        out.push_back(std::move(light));
    }
    for (const auto& list : proto->children) {
        for (const auto& child : list.children) {
            const std::string file = child.name == "Child" ? child.get_string("Filename").value_or("") : "";
            if (!file.empty() && depth < 4) {
                gather_lights(vfs, file, depth + 1, out); // a broken part is left out
            }
        }
    }
    return true;
}

int cmd_prototype_convert(const Options& opt) {
    if (opt.positional.size() != 1) {
        std::fprintf(stderr, "prototype-convert needs exactly one prototype\n");
        return 2;
    }
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) return 2;
    const auto read = [&](const std::string& path) -> std::optional<oe::Bytes> {
        auto bytes = vfs.read(path);
        if (!bytes) return std::nullopt;
        return std::move(*bytes);
    };
    auto source = oe::codec::legacy::open_prototype(read, opt.positional.front());
    if (!source) {
        std::fprintf(stderr, "%s\n", source.error().message.c_str());
        return 1;
    }
    for (const auto& warning : source->warnings) std::fprintf(stderr, "%s\n", warning.c_str());
    source->definition.extends.clear();
    auto& tree = source->definition.tree;
    if (!opt.prototype_path.empty()) tree.path = opt.prototype_path;
    for (auto& prototype : tree.root.children) {
        if (prototype.name != "Prototype") continue;
        if (!opt.prototype_name.empty()) prototype.set("Name", opt.prototype_name);
        for (auto& group : prototype.children) {
            if (group.name == "commands" && opt.strip_commands) {
                group.children.clear();
                group.child_groups.clear();
            }
            if (group.name != "Children" || opt.remove_children.empty()) continue;
            const auto removed = std::erase_if(group.children, [&](const auto& child) {
                const auto name = child.get_string("Name");
                return name && std::ranges::find(opt.remove_children, *name) != opt.remove_children.end();
            });
            if (removed) group.child_groups.clear();
        }
    }
    const auto text = oe::codec::native::write_prototype(source->definition);
    return std::fwrite(text.data(), 1, text.size(), stdout) == text.size() ? 0 : 1;
}

int cmd_lights_convert(const Options& opt) {
    if (opt.positional.size() != 1) {
        std::fprintf(stderr, "lights-convert needs exactly one prototype\n");
        return 2;
    }
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) {
        return 2;
    }
    std::vector<oe::model::Light> lights;
    if (!gather_lights(vfs, opt.positional[0], 0, lights)) {
        return 1;
    }
    const oe::model::LightSetup setup = oe::model::convert_legacy_lights(lights);
    if (setup.empty()) {
        std::fprintf(stderr, "%s: no blue or special lights to convert\n", opt.positional[0].c_str());
        return 1;
    }
    std::fputs(oe::codec::native::write_light_setup(setup).c_str(), stdout);
    return 0;
}

int cmd_floor_import(const Options& opt) {
    if (opt.positional.size() != 1 || opt.out.empty() ||
        (!opt.mip_filter.empty() && opt.mip_filter != "linear" && opt.mip_filter != "srgb")) {
        std::fprintf(stderr, "floor-import needs one picture and --out <folder> (--mip-filter linear|srgb)\n");
        return 2;
    }
    const auto fail = [](const std::string& why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    };
    const auto u8path = [](const std::string& text) {
        return std::filesystem::path(std::u8string(text.begin(), text.end()));
    };
    const auto start = std::chrono::steady_clock::now();
    oe::model::Image picture;
    {
        // The file is let go as soon as it is decoded: the picture is the one big thing in memory.
        std::ifstream in(u8path(opt.positional[0]), std::ios::binary);
        if (!in) {
            return fail(opt.positional[0] + ": cannot be opened");
        }
        const oe::Bytes file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto decoded = oe::codec::image::read_image(file);
        if (!decoded) {
            return fail(opt.positional[0] + ": " + decoded.error().message);
        }
        picture = std::move(*decoded);
    }
    std::fprintf(stderr, "%s: %u x %u, decoded in %.1f s\n", opt.positional[0].c_str(), picture.width,
                 picture.height, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());

    const std::filesystem::path folder = u8path(opt.out);
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    if (ec) {
        return fail(opt.out + ": " + ec.message());
    }
    oe::codec::native::FloorImportOptions options;
    options.threads = opt.threads;
    options.encode.mips = !opt.no_mips;
    options.encode.high_quality = !opt.fast;
    options.encode.filter = opt.mip_filter == "srgb" ? oe::codec::image::MipFilter::Srgb
                                                     : oe::codec::image::MipFilter::LinearLight;
    std::atomic<std::size_t> done{0};
    std::atomic<std::uint64_t> bytes{0};
    const auto sink = [&](const std::string& name, oe::Bytes data) -> oe::Result<void> {
        std::ofstream file(folder / u8path(name), std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        file.close();
        if (!file) {
            return oe::make_error(name + ": cannot be written");
        }
        bytes += data.size();
        if (name != "floor.toml") {
            const std::size_t n = ++done;
            if (n % 16 == 0) {
                std::fprintf(stderr, "  %zu of 256 tiles\n", n);
            }
        }
        return {};
    };
    auto imported = oe::codec::native::import_floor(picture, options, sink);
    if (!imported) {
        return fail(imported.error().message);
    }
    picture = {}; // before reading back
    // What was written must read as a floor again.
    const auto back = oe::codec::native::read_floor([&](const std::string& name) -> std::optional<oe::Bytes> {
        std::ifstream in(folder / u8path(name), std::ios::binary);
        if (!in) {
            return std::nullopt;
        }
        return oe::Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    });
    if (!back) {
        return fail("the floor written does not read back: " + back.error().message);
    }
    std::printf("%s: %zu tiles, %u x %u pixels each, %u mip levels, %.1f MB on disk, %.1f s\n", opt.out.c_str(),
                back->tiles.size(), back->tiles.empty() ? 0u : back->tiles[0].width,
                back->tiles.empty() ? 0u : back->tiles[0].height,
                back->tiles.empty() ? 0u : back->tiles[0].mip_levels, static_cast<double>(bytes.load()) / 1e6,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return 0;
}

int cmd_map_import(const Options& opt) {
    if (opt.positional.size() != 1 || opt.out.empty()) {
        std::fprintf(stderr, "map-import needs one map and --out <folder>\n");
        return 2;
    }
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) {
        return 2;
    }
    const auto fail = [](const std::string& why) {
        std::fprintf(stderr, "%s\n", why.c_str());
        return 1;
    };
    const auto data = vfs.read(opt.positional[0]);
    if (!data) {
        return fail(opt.positional[0] + ": not found");
    }
    const auto start = std::chrono::steady_clock::now();
    auto lap = [last = start]() mutable {
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - last).count();
        last = now;
        return seconds;
    };
    oe::editor::MapDocument document;
    if (auto r = document.read(*data); !r) {
        return fail(r.error().message);
    }
    const auto read_file = [&](const std::string& path) -> std::optional<oe::Bytes> {
        auto bytes = vfs.read(path);
        if (!bytes) {
            return std::nullopt;
        }
        return std::move(*bytes);
    };
    // The native floor beside the .eft if there is one (D-127), else the .eft.
    auto beside = oe::codec::native::read_floor_beside(document.map().floor_texture, read_file);
    if (!beside) {
        return fail(beside.error().message);
    }
    if (*beside) {
        document.set_floor(std::move(**beside));
    } else if (const auto floor = vfs.read(document.map().floor_texture)) {
        auto eft = oe::codec::legacy::read_eft(*floor);
        if (!eft) {
            return fail(document.map().floor_texture + ": " + eft.error().message);
        }
        document.set_floor(std::move(*eft));
    }
    const double read_legacy = lap();
    const auto files = oe::codec::native::write_map(document.native());
    if (!files) {
        return fail(files.error().message);
    }
    const double wrote = lap();
    const std::filesystem::path folder = std::filesystem::path(std::u8string(opt.out.begin(), opt.out.end()));
    const auto saved = oe::editor::save_map_folder(folder, *files);
    if (!saved) {
        return fail(saved.error().message);
    }
    const double to_disk = lap();
    const auto back = oe::editor::read_map_folder(folder);
    if (!back) {
        return fail(back.error().message);
    }
    const auto native = oe::codec::native::read_map(*back);
    if (!native) {
        return fail(native.error().message);
    }
    const double read_back = lap();
    const auto legacy = oe::codec::legacy::write_e4m(native->map);
    const bool same = legacy && *legacy == *data && native->floor == document.floor();
    const auto again = oe::codec::native::write_map(*native);
    std::size_t bytes = 0, largest = 0;
    for (const auto& [name, content] : *files) {
        bytes += content.size();
        largest = std::max(largest, content.size());
    }
    std::printf("%zu objects, %zu entities; %zu files, %.1f MB (largest %.1f MB); %zu written or removed\n",
                native->map.objects.size(), native->map.entities.size(), files->size(),
                static_cast<double>(bytes) / 1e6, static_cast<double>(largest) / 1e6, *saved);
    std::printf("legacy read %.2f s, native text %.2f s, disk %.2f s, native read %.2f s\n", read_legacy,
                wrote, to_disk, read_back);
    std::printf("reads back the same: %s\n", same ? "yes" : "NO");
    std::printf("saves the same bytes again: %s\n", again && *again == *files ? "yes" : "NO");
    return same && again && *again == *files ? 0 : 1;
}

int cmd_corpus(const Options& opt) {
    if (opt.positional.empty()) {
        std::fprintf(stderr, "corpus needs at least one directory\n");
        return 2;
    }
    int exit_code = 0;
    for (const auto& dir : opt.positional) {
        auto mount = oe::vfs::DirectoryMount::open(dir);
        if (!mount) {
            std::fprintf(stderr, "%s\n", mount.error().message.c_str());
            return 2;
        }
        const oe::vfs::IndexStats stats = (*mount)->stats();
        oe::vfs::Vfs vfs;
        vfs.add_mount("corpus", std::move(*mount));

        std::size_t containers = 0, unfinished = 0, short_payload = 0, bytes = 0;
        std::map<std::string, std::size_t> container_ext;
        std::vector<std::string> failures, shorts;
        const auto& checkers = format_checkers();
        std::vector<FormatCheck> checks(checkers.size());
        for (const auto& rel : vfs.list()) {
            oe::vfs::ReadInfo info;
            auto data = vfs.read(rel, &info);
            if (!data) {
                failures.push_back(rel + ": " + data.error().message);
                continue;
            }
            bytes += data->size();
            for (std::size_t k = 0; k < checkers.size(); ++k) {
                const auto& exts = checkers[k].extensions;
                if (std::any_of(exts.begin(), exts.end(),
                                [&](std::string_view e) { return ends_with_folded(rel, e); })) {
                    checkers[k].check(rel, *data, checks[k]);
                    break;
                }
            }
            if (info.was_container) {
                ++containers;
                const auto dot = rel.rfind('.');
                ++container_ext[oe::vfs::fold_case(dot == std::string::npos ? "(none)" : rel.substr(dot))];
                unfinished += info.container.stream_finished ? 0 : 1;
                if (info.container.short_payload) {
                    ++short_payload;
                    shorts.push_back(rel + " (" + std::to_string(info.container.actual_size) + " of " +
                                     std::to_string(info.container.declared_size) + ")");
                }
            }
        }
        std::printf("== %s\n", dir.c_str());
        std::printf("files %zu, read %zu MB, os-metadata skipped %zu, case collisions %zu\n", stats.files,
                    bytes / (1024 * 1024), stats.skipped_os_metadata, stats.case_collisions);
        std::printf("containers %zu (unfinished stream %zu, short payload %zu):", containers, unfinished,
                    short_payload);
        for (const auto& [ext, n] : container_ext) {
            std::printf(" %s=%zu", ext.c_str(), n);
        }
        std::printf("\n");
        for (const auto& s : shorts) {
            std::printf("  short: %s\n", s.c_str());
        }
        for (std::size_t k = 0; k < checkers.size(); ++k) {
            print_check(checkers[k].label, checks[k]);
        }
        std::printf("read failures %zu\n", failures.size());
        for (std::size_t i = 0; i < failures.size() && i < 20; ++i) {
            std::printf("  %s\n", failures[i].c_str());
        }
        const bool format_failures = std::any_of(checks.begin(), checks.end(),
                                                 [](const FormatCheck& c) { return !c.failures.empty(); });
        if (!failures.empty() || format_failures) {
            exit_code = 1;
        }
    }
    return exit_code;
}


// Writes a legacy model as a .glb, to look at in Blender or to start a native model from.
int cmd_glb_export(const Options& opt) {
    if (opt.positional.size() != 1 || opt.out.empty()) {
        std::fputs("usage: oe-tool glb-export --base <dir> [--mod <dir>]... --out <file.glb> <model.v3o>\n", stderr);
        return 2;
    }
    oe::vfs::Vfs vfs;
    if (!build_vfs(opt, vfs)) {
        return 2;
    }
    const auto data = vfs.read(opt.positional[0]);
    if (!data) {
        std::fprintf(stderr, "%s: %s\n", opt.positional[0].c_str(), data.error().message.c_str());
        return 1;
    }
    const auto mesh = oe::codec::legacy::read_v3o(*data);
    if (!mesh) {
        std::fprintf(stderr, "%s: %s\n", opt.positional[0].c_str(), mesh.error().message.c_str());
        return 1;
    }
    std::optional<oe::model::SkeletalAnimationSet> anims;
    if (!mesh->bones.empty() && !mesh->skin.empty()) {
        std::string vmo = opt.positional[0];
        if (const std::size_t dot = vmo.find_last_of('.'); dot != std::string::npos) {
            vmo.resize(dot);
        }
        vmo += ".vmo";
        auto vmo_data = vfs.read(vmo);
        if (!vmo_data && mesh->bones.size() == 20) {
            vmo_data = vfs.read("mod:Models/Persons/adult_anim.vmo");
        }
        if (vmo_data) {
            if (auto parsed = oe::codec::legacy::read_vmo(*vmo_data)) {
                anims = std::move(*parsed);
            }
        }
    }
    const auto glb = oe::codec::gltf::write_glb(*mesh, {}, anims ? &*anims : nullptr);
    if (!glb) {
        std::fprintf(stderr, "%s: %s\n", opt.positional[0].c_str(), glb.error().message.c_str());
        return 1;
    }
    std::ofstream file(std::filesystem::path(std::u8string(opt.out.begin(), opt.out.end())), std::ios::binary);
    file.write(reinterpret_cast<const char*>(glb->data()), static_cast<std::streamsize>(glb->size()));
    if (!file) {
        std::fprintf(stderr, "%s: cannot write\n", opt.out.c_str());
        return 1;
    }
    std::printf("%s: %zu vertices, %zu triangles, %zu materials, %zu bytes\n", opt.out.c_str(),
                mesh->vertices.size(), mesh->triangles.size(), mesh->materials.size(), glb->size());
    return 0;
}

int cmd_glb_check(const Options& opt) {
    int code = 0;
    for (const std::string& name : opt.positional) {
        const std::filesystem::path path(std::u8string(name.begin(), name.end()));
        std::ifstream file(path, std::ios::binary);
        std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const auto folder = path.parent_path();
        const auto in = oe::codec::gltf::read_gltf(data, {}, [&](const std::string& n) -> std::optional<std::vector<std::uint8_t>> {
            std::ifstream f(folder / std::filesystem::path(std::u8string(n.begin(), n.end())), std::ios::binary);
            if (!f) {
                return std::nullopt;
            }
            return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        });
        if (!in) {
            std::printf("%s: %s\n", name.c_str(), in.error().message.c_str());
            code = 1;
            continue;
        }
        std::printf("%s: %zu vertices, %zu triangles, %zu materials, %zu images, %zu attachments\n", name.c_str(),
                    in->mesh.vertices.size(), in->mesh.triangles.size(), in->mesh.materials.size(),
                    in->images.size(), in->attachments.size());
        for (const std::string& w : in->warnings) {
            std::printf("  warning: %s\n", w.c_str());
        }
    }
    return code;
}

int cmd_e4mod_extract(const Options& opt) {
    if (opt.positional.size() != 1 || (!opt.list && opt.out.empty())) {
        std::fputs("usage: oe-tool e4mod-extract [--list] [--no-subdir] [--out <dir>] <file.e4mod>\n", stderr);
        return 2;
    }
    const std::string& archive = opt.positional[0];
    const std::filesystem::path archive_path(std::u8string(archive.begin(), archive.end()));
    if (opt.list) {
        std::ifstream in(archive_path, std::ios::binary);
        if (!in) {
            std::fprintf(stderr, "%s: cannot open\n", archive.c_str());
            return 1;
        }
        auto pkg = oe::codec::legacy::read_e4mod_index(in);
        if (!pkg) {
            std::fprintf(stderr, "%s: %s\n", archive.c_str(), pkg.error().message.c_str());
            return 1;
        }
        std::printf("mod: %s (%zu dirs, %zu files)\n", pkg->mod_name.c_str(), pkg->dirs.size(),
                    pkg->files.size());
        for (const auto& f : pkg->files) {
            std::printf("%10u  %s\n", f.size, f.path.c_str());
        }
        return 0;
    }
    const std::filesystem::path out_dir(std::u8string(opt.out.begin(), opt.out.end()));
    oe::codec::legacy::E4modExtractOptions ex_opt;
    ex_opt.create_mod_subdir = !opt.no_subdir;
    auto stats = oe::codec::legacy::extract_e4mod(archive_path, out_dir, ex_opt);
    if (!stats) {
        std::fprintf(stderr, "%s: %s\n", archive.c_str(), stats.error().message.c_str());
        return 1;
    }
    std::printf("%s: extracted %zu files (%llu bytes, %zu dirs) for \"%s\"\n", archive.c_str(),
                stats->files_written, static_cast<unsigned long long>(stats->bytes_written),
                stats->dirs_created, stats->mod_name.c_str());
    return 0;
}

} // namespace

int cmd_material_pack(const std::vector<std::string>& args, const std::string& out);
int cmd_material(const std::string& command, const std::vector<std::string>& args);

int main(int argc, char** argv) {
    if (argc < 2 || std::string_view(argv[1]) == "help" || std::string_view(argv[1]) == "--help") {
        std::fputs(kUsage, stdout);
        return argc < 2 ? 2 : 0;
    }
    const std::string_view cmd = argv[1];
    if (cmd == "assets") { // its own options
        return cmd_assets(std::vector<std::string>(argv + 2, argv + argc));
    }
    if (cmd == "script-bench") { // its own options
        return cmd_script_bench(std::vector<std::string>(argv + 2, argv + argc));
    }
    if (cmd == "mod-bake" || cmd == "mod-export" || cmd == "mod-unused" || cmd == "mod-toml") {
        return cmd_mod(std::string(cmd), std::vector<std::string>(argv + 2, argv + argc));
    }
    if (cmd == "material-import" || cmd == "material-check" || cmd == "material-ball") { // their own options
        return cmd_material(std::string(cmd), std::vector<std::string>(argv + 2, argv + argc));
    }
    Options opt;
    if (!parse_options(argc, argv, 2, opt)) {
        return 2;
    }
    if (cmd == "ls") {
        return cmd_ls(opt);
    }
    if (cmd == "cat") {
        return cmd_cat(opt);
    }
    if (cmd == "prototype-convert") return cmd_prototype_convert(opt);
    if (cmd == "lights-convert") {
        return cmd_lights_convert(opt);
    }
    if (cmd == "bake") {
        if (opt.positional.size() != 1 || !opt.out.empty()) {
            std::fprintf(stderr, "bake needs one project folder and writes to its .oe-bake/ folder\n");
            return 2;
        }
        const auto folder = [](const std::string& path) {
            return std::filesystem::path(std::u8string(path.begin(), path.end()));
        };
        std::vector<std::filesystem::path> below;
        if (!opt.base.empty()) {
            below.push_back(folder(opt.base));
        }
        for (const auto& mod : opt.mods) {
            below.push_back(folder(mod));
        }
        const auto report = oe::bake::project(folder(opt.positional.front()), below);
        for (const auto& warning : report.warnings) {
            std::fprintf(stderr, "warning: %s\n", warning.c_str());
        }
        for (const auto& error : report.errors) {
            std::fprintf(stderr, "error: %s\n", error.c_str());
        }
        std::printf("%zu written, %zu unchanged, %zu blocks reused, %zu warnings, %zu errors\n",
                    report.written, report.unchanged, report.reused_blocks, report.warnings.size(),
                    report.errors.size());
        return report.errors.empty() ? 0 : 1;
    }
    if (cmd == "map-tile") {
        const auto count = [&](std::size_t i) {
            return opt.positional.size() == 3 ? std::atoi(opt.positional[i].c_str()) : 0;
        };
        if (opt.out.empty() || count(1) < 1 || count(2) < 1 || count(1) > 8 || count(2) > 8) {
            std::fprintf(stderr, "map-tile needs --out <folder>, a map and the copies along x and y (1 to 8)\n");
            return 2;
        }
        oe::vfs::Vfs vfs;
        return build_vfs(opt, vfs) ? oe::tool::map_tile(vfs, opt.positional[0], opt.out,
                                                        static_cast<std::uint32_t>(count(1)),
                                                        static_cast<std::uint32_t>(count(2)), true, opt.own_models)
                                   : 2;
    }
    if (cmd == "map-import") {
        return cmd_map_import(opt);
    }
    if (cmd == "material-pack") return cmd_material_pack(opt.positional, opt.out);
    if (cmd == "floor-import") {
        return cmd_floor_import(opt);
    }
    if (cmd == "glb-export") {
        return cmd_glb_export(opt);
    }
    if (cmd == "glb-check") {
        return cmd_glb_check(opt);
    }
    if (cmd == "e4mod-extract") {
        return cmd_e4mod_extract(opt);
    }
    if (cmd == "corpus") {
        return cmd_corpus(opt);
    }
    if (cmd == "scripts" || cmd == "missions") {
        return cmd_scripts(opt.positional, cmd == "missions");
    }
    std::fprintf(stderr, "unknown command '%s'\n%s", argv[1], kUsage);
    return 2;
}
