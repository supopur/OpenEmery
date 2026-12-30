#include "mod_bake.hpp"

#include "oe/bake/mod_bake.hpp"
#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/editor/project.hpp"
#ifdef OE_TOOL_PICTURES
#include "oe/drivers/map_picture.hpp"
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace {

std::filesystem::path path_of(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

int usage() {
    std::fputs("usage: oe-tool mod-bake   --base <Data dir> [--mod <lower mod>]... <mod dir> <out.oemod>\n"
               "       oe-tool mod-export --base <Data dir> [--mod <lower mod>]... <mod dir> <out dir>\n"
               "       oe-tool mod-unused --base <Data dir> [--mod <lower mod>]... <mod dir>\n"
               "       oe-tool mod-toml   <mod dir>            writes mod.toml from the legacy e4mod.info\n"
               "options: --report <file[.toml]>  --keep-unused  --threads <n>  --legacy-maps  --legacy-prototypes\n"
               "         --no-pictures (mod-bake: the players' game draws the menu pictures)  --renderer <oe-game or oe-viewer>\n",
               stderr);
    return 2;
}

std::string utf8(const std::filesystem::path& path) {
    const auto u = path.u8string();
    return {u.begin(), u.end()};
}

// A legacy mod's name, author, text, icon and game version as mod.toml.
int port_info(const std::filesystem::path& folder) {
    namespace native = oe::codec::native;
    const auto file = folder / path_of(std::string(native::kModInfoFile));
    std::error_code error;
    if (std::filesystem::exists(file, error)) {
        std::fprintf(stderr, "%s is there already\n", utf8(file).c_str());
        return 1;
    }
    const auto data = oe::editor::read_file(oe::editor::file_in_folder(folder, oe::codec::legacy::kLegacyModInfoFile), 1 << 20);
    const auto info = data ? oe::codec::legacy::read_legacy_mod_info(*data)
                           : oe::Result<oe::model::ModInfo>(data.error());
    if (!info) {
        std::fprintf(stderr, "e4mod.info: %s\n", info.error().message.c_str());
        return 1;
    }
    const bool icon = std::filesystem::exists(oe::editor::file_in_folder(folder, "e4mod.dds"), error);
    const std::string text = native::write_mod_info(native::port_mod_info(*info, icon));
    if (auto saved = oe::editor::write_file_atomic(file, oe::Bytes(text.begin(), text.end())); !saved) {
        std::fprintf(stderr, "%s: %s\n", utf8(file).c_str(), saved.error().message.c_str());
        return 1;
    }
    std::fputs(text.c_str(), stdout);
    return 0;
}

} // namespace

int cmd_mod(const std::string& command, const std::vector<std::string>& args) {
    if (command == "mod-toml") {
        return args.size() == 1 && !args[0].starts_with("--") ? port_info(path_of(args[0])) : usage();
    }
    oe::bake::ModBakeOptions options;
    std::string base, report_file, renderer;
    bool pictures = true;
    std::vector<std::filesystem::path> lower;
    std::vector<std::string> positional;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool value = i + 1 < args.size();
        if (arg == "--base" && value) {
            base = args[++i];
        } else if (arg == "--mod" && value) {
            lower.push_back(path_of(args[++i]));
        } else if (arg == "--report" && value) {
            report_file = args[++i];
        } else if (arg == "--threads" && value) {
            options.threads = static_cast<unsigned>(std::strtoul(args[++i].c_str(), nullptr, 10));
        } else if (arg == "--renderer" && value) {
            renderer = args[++i];
        } else if (arg == "--no-pictures") {
            pictures = false;
        } else if (arg == "--keep-unused") {
            options.keep_unused = true;
        } else if (arg == "--legacy-maps") {
            options.native_maps = false;
        } else if (arg == "--legacy-prototypes") {
            options.native_prototypes = false;
        } else if (arg.starts_with("--")) {
            return usage();
        } else {
            positional.push_back(arg);
        }
    }
    const bool dry = command == "mod-unused";
    if (base.empty() || positional.size() != (dry ? 1u : 2u)) {
        return usage();
    }
    options.below.push_back(path_of(base));
    options.below.insert(options.below.end(), lower.begin(), lower.end());
    options.mod = path_of(positional[0]);
    options.dry_run = dry;
    if (!dry) {
        options.out = path_of(positional[1]);
    }
    if (command == "mod-bake" && pictures) {
#ifdef OE_TOOL_PICTURES
        renderer = renderer.empty() ? oe::drivers::find_picture_program() : renderer;
        if (!renderer.empty()) {
            std::vector<std::string> folders;
            for (const auto& folder : options.below) {
                folders.push_back(utf8(folder));
            }
            folders.push_back(utf8(options.mod));
            options.draw_map = [renderer, folders](const auto& picture, const auto& keep_going) {
                return oe::drivers::draw_map_picture(renderer, folders, picture, keep_going);
            };
            options.draw_units = [renderer, folders](const auto& keep_going) {
                return oe::drivers::draw_unit_pictures(renderer, folders, keep_going);
            };
        }
#endif
        if (!options.draw_map) {
            std::fputs("no menu pictures: neither oe-game nor oe-viewer was found (--renderer names one)\n", stderr);
        }
    }
    std::size_t shown = 0;
    options.progress = [&shown](std::string_view stage, std::size_t done, std::size_t total) {
        if (done == total || done >= shown + 500 || done < shown) {
            shown = done;
            std::fprintf(stderr, "%.*s %zu/%zu\n", static_cast<int>(stage.size()), stage.data(), done, total);
        }
        return true;
    };
    const auto report = command == "mod-export" ? oe::bake::export_mod(options) : oe::bake::bake_mod(options);
    const std::string text = oe::bake::report_text(report);
    if (!report_file.empty()) {
        const std::string out = report_file.ends_with(".toml") ? oe::bake::report_toml(report) : text;
        const oe::Bytes bytes(out.begin(), out.end());
        if (auto saved = oe::editor::write_file_atomic(path_of(report_file), bytes); !saved) {
            std::fprintf(stderr, "%s: %s\n", report_file.c_str(), saved.error().message.c_str());
            return 1;
        }
    }
    if (dry) {
        std::fputs(text.c_str(), stdout);
    } else {
        std::printf("%zu files, %zu written, %zu not kept, %zu by pattern, %zu warnings, %zu errors\n", report.files,
                    report.written, report.dropped.size(), report.by_pattern.size(), report.warnings.size(),
                    report.errors.size());
        for (const auto& warning : report.warnings) {
            std::fprintf(stderr, "warning: %s\n", warning.c_str());
        }
        for (const auto& error : report.errors) {
            std::fprintf(stderr, "error: %s\n", error.c_str());
        }
    }
    return report.errors.empty() ? 0 : 1;
}
