#include "oe/bake/mod_bake.hpp"

#include "convert.hpp"
#include "oe/bake/usage.hpp"
#include "oe/codec/image/image.hpp"
#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/material.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/editor/file_io.hpp"
#include "pictures.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <exception>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace oe::bake {
namespace {
namespace fs = std::filesystem;
namespace native = codec::native;

constexpr std::uint64_t kMemoryBudget = std::uint64_t{1} << 30; // source bytes converted but unwritten

std::string fold(std::string_view path) { return vfs::fold_case(vfs::normalize(path)); }

fs::path utf8_path(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string utf8_text(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// Whether `path` is `folder` or inside it, links resolved as far as the paths exist.
bool inside(const fs::path& path, const fs::path& folder) {
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(fs::absolute(path), ec);
    const fs::path b = fs::weakly_canonical(fs::absolute(folder), ec);
    auto at = a.begin();
    for (const auto& part : b) {
        if (part.empty()) {
            continue;
        }
        if (at == a.end() || fold(utf8_text(*at)) != fold(utf8_text(part))) {
            return false;
        }
        ++at;
    }
    return true;
}

struct Source {
    vfs::Vfs files;
    const vfs::Mount* mod = nullptr;
    std::vector<ModFile> listed;
};

bool open_source(const ModBakeOptions& options, Source& source, ModBakeReport& report) {
    for (std::size_t i = 0; i < options.below.size(); ++i) {
        auto mount = vfs::open_mount(options.below[i]);
        if (!mount) {
            report.errors.push_back(utf8_text(options.below[i]) + ": " + mount.error().message);
            return false;
        }
        source.files.add_mount(i == 0 ? "base" : "lower" + std::to_string(i), std::move(*mount));
    }
    auto mount = vfs::DirectoryMount::open(options.mod);
    if (!mount) {
        report.errors.push_back(utf8_text(options.mod) + ": " + mount.error().message);
        return false;
    }
    source.files.add_mount("mod", std::move(*mount));
    source.mod = &source.files.mount(source.files.mount_count() - 1);

    // Every file on disk, so the report also lists what the file system view leaves out.
    std::set<std::string> seen;
    std::error_code ec;
    fs::recursive_directory_iterator it(options.mod, ec), end;
    for (; !ec && it != end; it.increment(ec)) {
        std::error_code file_error;
        if (!it->is_regular_file(file_error)) {
            continue;
        }
        const std::string relative = utf8_text(it->path().lexically_relative(options.mod));
        const std::uint64_t size = it->file_size(file_error);
        const std::string key = fold(relative);
        const std::string* stored = source.mod->find(key);
        ++report.files;
        report.bytes_in += file_error ? 0 : size;
        if (stored && seen.insert(key).second) {
            source.listed.push_back({*stored, file_error ? 0 : size});
        } else {
            report.dropped.push_back({relative, file_error ? 0 : size,
                                      "OS metadata, or a second name that differs only in case"});
        }
    }
    if (ec) {
        report.errors.push_back(utf8_text(options.mod) + ": " + ec.message());
        return false;
    }
    std::sort(source.listed.begin(), source.listed.end(),
              [](const ModFile& a, const ModFile& b) { return fold(a.path) < fold(b.path); });
    return true;
}

// Native map folders become one job each; everything else a job a file.
std::vector<detail::Job> plan(const std::vector<const UsageFile*>& kept, const std::set<std::string>& keys,
                              detail::Purpose purpose) {
    std::map<std::string, std::string> folders; // folded folder -> folder, of maps to be baked
    if (purpose == detail::Purpose::Bake) {
        for (const UsageFile* file : kept) {
            const std::string key = fold(file->path);
            if (key.starts_with("maps/") && key.ends_with("/map.toml")) {
                const std::string folder = file->path.substr(0, file->path.size() - 9);
                if (!keys.contains(fold(folder) + ".oemap") && !keys.contains(fold(folder) + "/.oesave")) {
                    folders.emplace(fold(folder), folder);
                }
            }
        }
    }
    std::vector<detail::Job> jobs;
    std::map<std::string, std::size_t> folder_jobs;
    for (const UsageFile* file : kept) {
        const std::string key = fold(file->path);
        bool in_folder = false;
        for (const auto& [prefix, folder] : folders) {
            if (key.size() > prefix.size() && key[prefix.size()] == '/' && key.starts_with(prefix) &&
                native::is_map_file(std::string_view(key).substr(prefix.size() + 1))) {
                const auto [at, added] = folder_jobs.emplace(prefix, jobs.size());
                if (added) {
                    jobs.push_back({folder, {}, 0, false, false});
                }
                jobs[at->second].folder.push_back(file->path);
                jobs[at->second].size += file->size;
                in_folder = true;
                break;
            }
        }
        if (!in_folder) {
            jobs.push_back({file->path, {}, file->size, file->model_texture_only, file->opacity_inferred});
        }
    }
    return jobs;
}

// Converts on workers, hands the results to `write` in job order. Returns false when cancelled or
// `write` fails. `before` and `total` place these jobs in the progress of all of them; `complete`, if
// given, gets the materials whose pictures are not needed any more.
bool run_jobs(const ModBakeOptions& options, const detail::Context& context, const std::vector<detail::Job>& jobs,
              ModBakeReport& report, const std::function<bool(detail::Output&)>& write, std::size_t before,
              std::size_t total, std::set<std::string>* complete = nullptr) {
    const unsigned threads = options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
    const std::size_t window = std::size_t{threads} * 2;
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::optional<detail::Converted>> results(jobs.size());
    std::size_t next = 0, written = 0;
    std::uint64_t pending = 0;
    bool stop = false;
    const auto work = [&] {
        for (;;) {
            std::size_t i = 0;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] {
                    return stop || next >= jobs.size() || next == written ||
                           (next < written + window && pending < kMemoryBudget);
                });
                if (stop || next >= jobs.size()) {
                    return;
                }
                i = next++;
                pending += jobs[i].size;
            }
            detail::Converted result;
            try {
                result = detail::convert(context, jobs[i]);
            } catch (const std::exception& e) {
                result.errors.push_back(jobs[i].path + ": " + e.what());
            }
            {
                const std::lock_guard lock(mutex);
                results[i] = std::move(result);
            }
            changed.notify_all();
        }
    };
    std::vector<std::jthread> pool;
    for (unsigned t = 0; t < threads; ++t) {
        pool.emplace_back(work);
    }
    bool ok = true;
    for (std::size_t i = 0; ok && i < jobs.size(); ++i) {
        detail::Converted result;
        {
            std::unique_lock lock(mutex);
            changed.wait(lock, [&] { return results[i].has_value(); });
            result = std::move(*results[i]);
            results[i].reset();
        }
        report.warnings.insert(report.warnings.end(), result.warnings.begin(), result.warnings.end());
        report.errors.insert(report.errors.end(), result.errors.begin(), result.errors.end());
        if (!result.conversion.empty()) {
            ++report.conversions[result.conversion];
        }
        if (!result.kept_legacy.empty()) {
            ++report.kept_legacy[result.kept_legacy];
        }
        if (const auto& material = result.material) {
            if (material->complete && complete) {
                complete->insert(fold(material->path));
            }
            if (material->baked_bytes != 0) {
                report.materials.push_back({material->path, material->source_side, material->baked_side,
                                            material->source_bytes, material->baked_bytes});
            }
        }
        ok = result.errors.empty();
        for (auto& output : result.outputs) {
            if (ok && write(output)) {
                ++report.written;
            } else {
                ok = false;
            }
        }
        {
            const std::lock_guard lock(mutex);
            written = i + 1;
            pending -= jobs[i].size;
        }
        changed.notify_all();
        if (ok && options.progress && !options.progress("convert", before + i + 1, total)) {
            report.errors.push_back("cancelled");
            ok = false;
        }
    }
    {
        const std::lock_guard lock(mutex);
        stop = true;
    }
    changed.notify_all();
    pool.clear(); // joins before the results go away
    return ok;
}

// The mod's mod.toml, empty without one.
model::ModInfo read_info(const Source& source, ModBakeReport& report) {
    const std::string file(native::kModInfoFile);
    if (!source.mod->find(file)) {
        return {};
    }
    const auto data = source.files.read("mod:" + file);
    if (!data) {
        report.warnings.push_back(file + ": " + data.error().message);
        return {};
    }
    std::vector<std::string> warnings;
    auto info = native::read_mod_info({reinterpret_cast<const char*>(data->data()), data->size()}, nullptr,
                                      &warnings);
    for (const auto& warning : warnings) {
        report.warnings.push_back(file + ": " + warning);
    }
    if (!info) {
        report.warnings.push_back(file + ": " + info.error().message);
        return {};
    }
    return std::move(*info);
}

// An export is there to go on with: what a legacy mod says of itself, in our format.
std::optional<std::string> ported_info(const Source& source) {
    const std::string legacy_file(codec::legacy::kLegacyModInfoFile);
    if (source.mod->find(std::string(native::kModInfoFile)) || !source.mod->find(legacy_file)) {
        return std::nullopt;
    }
    const auto data = source.files.read("mod:" + legacy_file);
    const auto info = data ? codec::legacy::read_legacy_mod_info(*data) : Result<model::ModInfo>(data.error());
    if (!info) {
        return std::nullopt;
    }
    return native::write_mod_info(native::port_mod_info(*info, source.mod->find("e4mod.dds") != nullptr));
}

// The menus' pictures, straight into the pack. False when cancelled; a picture that fails is one the
// players' own game draws.
bool add_pictures(const ModBakeOptions& options, const Source& source, const model::ModInfo& info,
                  vfs::PackWriter& pack, ModBakeReport& report) {
    if (!options.draw_map) {
        return true;
    }
    const auto pictures = detail::missing_pictures(source.files, *source.mod, info);
    bool cancelled = false;
    for (std::size_t i = 0; i < pictures.size(); ++i) {
        const auto keep_going = [&] {
            cancelled = cancelled || (options.progress && !options.progress("pictures", i, pictures.size()));
            return !cancelled;
        };
        if (!keep_going()) {
            break;
        }
        const std::string path = native::map_picture_path(pictures[i]);
        auto jpeg = [&]() -> Result<Bytes> {
            const auto png = options.draw_map(pictures[i], keep_going);
            if (!png) {
                return png.error();
            }
            const auto image = codec::image::read_image(*png);
            return image ? codec::image::write_jpeg(*image) : Result<Bytes>(image.error());
        }();
        if (cancelled) {
            break;
        }
        if (jpeg) {
            if (auto added = pack.add(path, *jpeg, vfs::PackCodec::Store); !added) {
                report.errors.push_back(path + ": " + added.error().message);
                return false;
            }
            ++report.written;
            ++report.conversions["map drawn for the menus"];
        } else {
            report.warnings.push_back("no menu picture of " + pictures[i].map + ": " + jpeg.error().message);
        }
    }
    if (cancelled) {
        report.errors.push_back("cancelled");
    } else if (options.progress && !pictures.empty()) {
        options.progress("pictures", pictures.size(), pictures.size());
    }
    return !cancelled;
}

bool add_unit_pictures(const ModBakeOptions& options, const Source& source, vfs::PackWriter& pack,
                       ModBakeReport& report) {
    if (!options.draw_units) {
        return true;
    }
    bool cancelled = false;
    const auto pictures = options.draw_units([&] {
        cancelled = cancelled || (options.progress && !options.progress("units", 0, 1));
        return !cancelled;
    });
    if (cancelled) {
        report.errors.push_back("cancelled");
        return false;
    }
    if (!pictures) {
        report.warnings.push_back("no pictures of units: " + pictures.error().message);
        return true;
    }
    for (const auto& [name, png] : *pictures) {
        const std::string path = "OpenEmery/Units/" + name;
        if (source.mod->find(path)) {
            continue; // the mod's own
        }
        if (auto added = pack.add(path, png, vfs::PackCodec::Store); !added) {
            report.errors.push_back(path + ": " + added.error().message);
            return false;
        }
        ++report.written;
        ++report.conversions["unit drawn for the interface"];
    }
    if (options.progress) {
        options.progress("units", 1, 1);
    }
    return true;
}

bool check_target(const ModBakeOptions& options, detail::Purpose purpose, ModBakeReport& report) {
    std::error_code ec;
    if (options.out.empty()) {
        report.errors.push_back("no output given");
    } else if (inside(options.out, options.mod)) {
        report.errors.push_back("the output must not be inside the mod");
    } else if (purpose == detail::Purpose::Export && fs::exists(options.out, ec) &&
               (!fs::is_directory(options.out, ec) || !fs::is_empty(options.out, ec) || ec)) {
        report.errors.push_back(utf8_text(options.out) + " exists and is not an empty folder");
    } else if (purpose == detail::Purpose::Bake && fs::is_directory(options.out, ec)) {
        report.errors.push_back(utf8_text(options.out) + " is a folder; give the .oemod file's name");
    }
    return report.errors.empty();
}

void run(const ModBakeOptions& options, detail::Purpose purpose, ModBakeReport& report) {
    if (!options.dry_run && !check_target(options, purpose, report)) {
        return;
    }
    Source source;
    if (!open_source(options, source, report)) {
        return;
    }
    const model::ModInfo info = read_info(source, report);
    for (auto& warning : detail::check_mod_info(source.files, info)) {
        report.warnings.push_back(std::move(warning));
    }
    UsageOptions scan;
    scan.threads = options.threads;
    scan.progress = options.progress;
    const Usage usage = scan_usage(source.files, source.listed, scan);
    report.warnings.insert(report.warnings.end(), usage.warnings.begin(), usage.warnings.end());
    if (usage.cancelled) {
        report.errors.push_back("cancelled");
        return;
    }
    std::vector<const UsageFile*> kept;
    detail::TextureFacts facts;
    detail::Context context{source.files, *source.mod, purpose, options.native_maps, options.native_prototypes,
                            {}, usage.wheels, &facts};
    for (const UsageFile& file : usage.files) {
        if (file.junk || (!file.used && !options.keep_unused)) {
            report.dropped.push_back({file.path, file.size, file.why});
            continue;
        }
        kept.push_back(&file);
        context.mod_keys.insert(fold(file.path));
        if (file.used && file.by_pattern) {
            report.by_pattern.push_back({file.path, file.size, file.why});
        }
    }
    const bool baking = purpose == detail::Purpose::Bake;
    const auto is_material = [](const UsageFile* file) { return native::is_material_path(file->path); };
    // A material's pictures, once every material made of them has its textures.
    const auto drop_sources = [&](const std::set<std::string>& complete) {
        std::erase_if(kept, [&](const UsageFile* file) {
            if (file->source_of.empty() ||
                !std::all_of(file->source_of.begin(), file->source_of.end(),
                             [&](const std::string& material) { return complete.contains(material); })) {
                return false;
            }
            report.dropped.push_back({file->path, file->size, "a material's picture: its baked textures hold it"});
            return true;
        });
    };
    const auto summarise = [&] {
        std::sort(report.dropped.begin(), report.dropped.end(),
                  [](const ReportedFile& a, const ReportedFile& b) { return fold(a.path) < fold(b.path); });
        report.kept = kept.size();
        report.bytes_dropped = 0;
        for (const auto& file : report.dropped) {
            report.bytes_dropped += file.size;
        }
    };
    if (options.dry_run) {
        if (baking) { // as if every material converts
            std::set<std::string> materials;
            for (const UsageFile* file : kept) {
                if (is_material(file)) {
                    materials.insert(fold(file->path));
                }
            }
            drop_sources(materials);
        }
        summarise();
        return;
    }
    summarise();

    if (purpose == detail::Purpose::Export) {
        const auto jobs = plan(kept, context.mod_keys, purpose);
        std::error_code ec;
        fs::create_directories(options.out, ec);
        if (ec) {
            report.errors.push_back(utf8_text(options.out) + ": " + ec.message());
            return;
        }
        std::set<std::string> targets;
        const auto write = [&](detail::Output& output) {
            const std::string relative = vfs::normalize(output.path);
            if (relative.empty() || !targets.insert(fold(relative)).second) {
                report.errors.push_back(output.path + ": two files would be written there");
                return false;
            }
            const fs::path target = options.out / utf8_path(relative);
            std::error_code error;
            fs::create_directories(target.parent_path(), error);
            if (auto saved = editor::write_file_atomic(target, output.data); !saved) {
                report.errors.push_back(output.path + ": " + saved.error().message);
                return false;
            }
            report.bytes_out += output.data.size();
            return true;
        };
        if (run_jobs(options, context, jobs, report, write, 0, jobs.size())) {
            if (const auto text = ported_info(source)) {
                detail::Output output;
                output.path = native::kModInfoFile;
                output.data.assign(text->begin(), text->end());
                if (write(output)) {
                    ++report.written;
                    ++report.conversions["e4mod.info to mod.toml"];
                }
            }
        }
        return;
    }

    fs::path temporary = options.out;
    temporary += ".tmp";
    bool ok = false;
    {
        auto pack = vfs::PackWriter::create(temporary);
        if (!pack) {
            report.errors.push_back(pack.error().message);
            return;
        }
        pack->set_meta("name", utf8_text(fs::absolute(options.mod).lexically_normal().filename()));
        pack->set_meta("baked", "1");
        const auto add = [&](detail::Output& output) {
            if (auto added = pack->add(output.path, output.data, output.codec, output.hash); !added) {
                report.errors.push_back(output.path + ": " + added.error().message);
                return false;
            }
            return true;
        };
        // Materials first: which pictures stay is known only when they are made. One thread: conversion
        // takes one material at a time anyway, and their textures must not pile up in memory.
        std::vector<const UsageFile*> materials;
        std::copy_if(kept.begin(), kept.end(), std::back_inserter(materials), is_material);
        std::set<std::string> complete;
        ModBakeOptions one_thread = options;
        one_thread.threads = 1;
        const std::size_t all = kept.size();
        ok = run_jobs(one_thread, context, plan(materials, context.mod_keys, purpose), report, add, 0, all, &complete);
        if (ok) {
            drop_sources(complete);
            summarise();
            std::vector<const UsageFile*> rest;
            std::copy_if(kept.begin(), kept.end(), std::back_inserter(rest),
                         [&](const UsageFile* file) { return !is_material(file); });
            const auto jobs = plan(rest, context.mod_keys, purpose);
            ok = run_jobs(options, context, jobs, report, add, materials.size(), materials.size() + jobs.size());
        }
        ok = ok && add_pictures(options, source, info, *pack, report);
        ok = ok && add_unit_pictures(options, source, *pack, report);
        if (ok) {
            if (auto done = pack->finish(); !done) {
                report.errors.push_back(done.error().message);
                ok = false;
            }
        }
    } // closed before it is renamed (Windows)
    std::error_code ec;
    if (ok) {
        fs::rename(temporary, options.out, ec);
        if (ec) {
            report.errors.push_back(utf8_text(options.out) + ": " + ec.message());
        } else {
            report.bytes_out = fs::file_size(options.out, ec);
        }
    }
    if (!ok || !report.errors.empty()) {
        fs::remove(temporary, ec);
    }
}

ModBakeReport guarded(const ModBakeOptions& options, detail::Purpose purpose) {
    ModBakeReport report;
    try {
        run(options, purpose, report);
    } catch (const std::exception& e) {
        report.errors.push_back(e.what());
    }
    return report;
}

std::string megabytes(std::uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / 1e6);
    return text;
}

} // namespace

ModBakeReport bake_mod(const ModBakeOptions& options) { return guarded(options, detail::Purpose::Bake); }

ModBakeReport export_mod(const ModBakeOptions& options) { return guarded(options, detail::Purpose::Export); }

std::string report_text(const ModBakeReport& report) {
    std::string out;
    out += std::to_string(report.files) + " files, " + megabytes(report.bytes_in) + "\n";
    out += std::to_string(report.kept) + " kept, " + std::to_string(report.dropped.size()) + " not kept (" +
           megabytes(report.bytes_dropped) + ")\n";
    if (report.written != 0) {
        out += std::to_string(report.written) + " written, " + megabytes(report.bytes_out) + "\n";
    }
    const auto counts = [&](const char* title, const std::map<std::string, std::size_t>& list) {
        if (!list.empty()) {
            out += std::string("\n") + title + "\n";
            for (const auto& [what, count] : list) {
                out += "  " + std::to_string(count) + "  " + what + "\n";
            }
        }
    };
    if (!report.materials.empty()) {
        std::uint64_t source = 0, baked = 0;
        std::vector<const ReportedMaterial*> largest;
        for (const auto& material : report.materials) {
            source += material.source_bytes;
            baked += material.baked_bytes;
            largest.push_back(&material);
        }
        std::stable_sort(largest.begin(), largest.end(),
                         [](const auto* a, const auto* b) { return a->baked_bytes > b->baked_bytes; });
        largest.resize(std::min<std::size_t>(largest.size(), 10));
        out += "\nMaterials\n  " + std::to_string(report.materials.size()) + " baked, pictures " +
               megabytes(source) + " -> textures " + megabytes(baked) + "\n";
        for (const auto* material : largest) {
            out += "    " + material->path + "  " + std::to_string(material->source_side) + " px, " +
                   megabytes(material->source_bytes) + " -> " + std::to_string(material->baked_side) + " px, " +
                   megabytes(material->baked_bytes) + "\n";
        }
    }
    counts("Converted", report.conversions);
    counts("Not converted", report.kept_legacy);
    const auto files = [&](const char* title, const std::vector<ReportedFile>& list, bool reason) {
        if (list.empty()) {
            return;
        }
        out += std::string("\n") + title + "\n";
        std::string folder = "?";
        for (const auto& file : list) {
            const auto slash = file.path.find_last_of('/');
            const std::string here = slash == std::string::npos ? "" : file.path.substr(0, slash);
            if (here != folder) {
                folder = here;
                out += "  " + (folder.empty() ? std::string("(top folder)") : folder + "/") + "\n";
            }
            out += "    " + file.path.substr(slash == std::string::npos ? 0 : slash + 1) + "  " +
                   std::to_string(file.size) + " B";
            if (reason) {
                out += "  " + file.reason;
            }
            out += "\n";
        }
    };
    files("Will NOT be kept", report.dropped, true);
    files("Kept only by a pattern", report.by_pattern, true);
    for (const auto& warning : report.warnings) {
        out += "warning: " + warning + "\n";
    }
    for (const auto& error : report.errors) {
        out += "error: " + error + "\n";
    }
    return out;
}

std::string report_toml(const ModBakeReport& report) {
    native::Table root;
    root.set("files", static_cast<std::int64_t>(report.files));
    root.set("kept", static_cast<std::int64_t>(report.kept));
    root.set("written", static_cast<std::int64_t>(report.written));
    root.set("bytes_in", static_cast<std::int64_t>(report.bytes_in));
    root.set("bytes_out", static_cast<std::int64_t>(report.bytes_out));
    root.set("bytes_dropped", static_cast<std::int64_t>(report.bytes_dropped));
    const auto files = [&](const char* key, const std::vector<ReportedFile>& list) {
        native::Array array;
        for (const auto& file : list) {
            native::Table t;
            t.set("path", file.path);
            t.set("size", static_cast<std::int64_t>(file.size));
            t.set("reason", file.reason);
            array.emplace_back(std::move(t));
        }
        root.set(key, native::Value(std::move(array)));
    };
    files("dropped", report.dropped);
    native::Array materials;
    for (const auto& material : report.materials) {
        native::Table t;
        t.set("path", material.path);
        t.set("source_side", static_cast<std::int64_t>(material.source_side));
        t.set("source_bytes", static_cast<std::int64_t>(material.source_bytes));
        t.set("baked_side", static_cast<std::int64_t>(material.baked_side));
        t.set("baked_bytes", static_cast<std::int64_t>(material.baked_bytes));
        materials.emplace_back(std::move(t));
    }
    root.set("materials", native::Value(std::move(materials)));
    files("by_pattern", report.by_pattern);
    const auto counts = [&](const char* key, const std::map<std::string, std::size_t>& list) {
        native::Table t;
        for (const auto& [what, count] : list) {
            t.set(what, static_cast<std::int64_t>(count));
        }
        root.set(key, std::move(t));
    };
    counts("conversions", report.conversions);
    counts("not_converted", report.kept_legacy);
    const auto strings = [&](const char* key, const std::vector<std::string>& list) {
        native::Array array;
        for (const auto& text : list) {
            array.emplace_back(text);
        }
        root.set(key, native::Value(std::move(array)));
    };
    strings("warnings", report.warnings);
    strings("errors", report.errors);
    return native::write_toml(root);
}

} // namespace oe::bake
