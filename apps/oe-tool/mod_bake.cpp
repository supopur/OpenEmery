#include "mod_bake.hpp"

#include "oe/bake/mod_bake.hpp"
#include "oe/editor/file_io.hpp"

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
               "options: --report <file[.toml]>  --keep-unused  --threads <n>  --legacy-maps  --legacy-prototypes\n",
               stderr);
    return 2;
}

} // namespace

int cmd_mod(const std::string& command, const std::vector<std::string>& args) {
    oe::bake::ModBakeOptions options;
    std::string base, report_file;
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
