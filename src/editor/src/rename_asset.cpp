#include "oe/editor/rename_asset.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/native/map.hpp"
#include "oe/codec/native/markers.hpp"
#include "oe/editor/prototype_document.hpp"
#include "oe/editor/map_files.hpp"
#include "oe/editor/project.hpp"
#include "oe/vfs/path.hpp"

#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace oe::editor {
namespace {

namespace fs = std::filesystem;

fs::path utf8_path(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

std::string utf8_text(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// `path` with `name` in place of its last part's name; the extension as written stays.
std::string with_name(std::string_view path, std::string_view name) {
    const auto slash = path.find_last_of("/\\:");
    const std::size_t start = slash == std::string_view::npos ? 0 : slash + 1;
    auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || dot < start) {
        dot = path.size();
    }
    return std::string(path.substr(0, start)) + std::string(name) + std::string(path.substr(dot));
}

bool good_name(std::string_view name) {
    if (name.empty() || name.size() > 100 || name.front() == '.' || name.front() == ' ' ||
        name.back() == ' ' || name.back() == '.') {
        return false;
    }
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 32 ||
            std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) {
            return false;
        }
    }
    return true;
}

std::vector<fs::path> native_maps(const fs::path& mod_folder) {
    std::vector<fs::path> out;
    std::error_code error;
    using Iterator = fs::recursive_directory_iterator;
    for (Iterator it(file_in_folder(mod_folder, "Maps"), error); !error && it != Iterator();
         it.increment(error)) {
        std::error_code ignored;
        if (it->is_directory(ignored) && fs::is_regular_file(it->path() / codec::native::kMapFile, ignored)) {
            out.push_back(it->path());
            it.disable_recursion_pending();
        }
    }
    return out;
}

} // namespace

std::vector<std::size_t> rename_leaves(const AssetIndex& index, std::size_t asset) {
    std::vector<std::size_t> out;
    for (const std::uint32_t user : index.assets()[asset].used_by) {
        const Asset& a = index.assets()[user];
        if (a.mod && !(a.kind == model::AssetKind::Map && is_native_map(a.path))) {
            out.push_back(user);
        }
    }
    return out;
}

Result<Renamed> rename_asset(const fs::path& mod_folder, const AssetIndex& index, std::size_t asset,
                             std::string_view name) {
    if (asset >= index.size() || !index.assets()[asset].mod) {
        return make_error("only the mod's own files can be renamed");
    }
    const Asset& a = index.assets()[asset];
    if (a.kind == model::AssetKind::Map) {
        return make_error("maps cannot be renamed here");
    }
    if (a.kind == model::AssetKind::Material) { // its two-part ending and the maps' surfaces are not handled
        return make_error("materials cannot be renamed here");
    }
    if (!good_name(name)) {
        return make_error("that is not a file name");
    }
    const fs::path from = file_in_folder(mod_folder, a.path);
    std::error_code error;
    if (from.empty() || !fs::is_regular_file(from, error)) {
        return make_error(a.path + " is not in the mod's folder");
    }
    const std::string new_path = with_name(a.path, name);
    if (new_path == a.path) {
        return Renamed{new_path};
    }
    const fs::path to = from.parent_path() / utf8_path(with_name(utf8_text(from.filename()), name));
    const bool case_only = vfs::fold_case(new_path) == vfs::fold_case(a.path);
    if (!case_only && fs::exists(file_in_folder(mod_folder, new_path), error)) {
        return make_error(new_path + " is there already");
    }
    // A prototype's other files are found by its name: the old light file and the native prototype.
    std::vector<std::pair<fs::path, fs::path>> companions;
    if (a.kind == model::AssetKind::Prototype) {
        const std::pair<std::string, std::string> names[] = {
            {light_sidecar_path(a.path), light_sidecar_path(new_path)},
            {prototype_file_path(a.path), prototype_file_path(new_path)},
            {codec::native::marker_path(a.path), codec::native::marker_path(new_path)},
        };
        for (const auto& [old_name, new_name] : names) {
            const fs::path companion_from = file_in_folder(mod_folder, old_name);
            if (old_name == a.path || companion_from.empty() || !fs::is_regular_file(companion_from, error)) {
                continue;
            }
            const fs::path companion_to = file_in_folder(mod_folder, new_name);
            if (!case_only && fs::exists(companion_to, error)) {
                return make_error(new_name + " is there already");
            }
            companions.emplace_back(companion_from, companion_to);
        }
    }

    // What the native maps will hold, before anything is changed.
    Renamed out{new_path};
    std::vector<std::pair<fs::path, codec::native::FileSet>> changed;
    for (const fs::path& folder : native_maps(mod_folder)) {
        const std::string map_path =
            utf8_text((folder / codec::native::kMapFile).lexically_relative(mod_folder));
        const auto files = read_map_folder(folder);
        auto native =
            files ? codec::native::read_map(*files) : Result<codec::native::NativeMap>(files.error());
        if (!native) {
            return make_error(map_path + ": " + native.error().message);
        }
        const std::size_t replaced = codec::native::change_references(
            native->map, [&](const std::string& reference) -> std::optional<std::string> {
                for (const auto& candidate : codec::legacy::reference_candidates(map_path, reference)) {
                    const std::size_t found = index.find(candidate);
                    if (found != index.size()) {
                        return found == asset ? std::optional(with_name(reference, name)) : std::nullopt;
                    }
                }
                return std::nullopt;
            });
        if (replaced == 0) {
            continue;
        }
        auto written = codec::native::write_map(*native);
        if (!written) {
            return make_error(map_path + ": " + written.error().message);
        }
        out.references += replaced;
        changed.emplace_back(folder, std::move(*written));
    }

    fs::rename(from, to, error);
    if (error) {
        return make_error("cannot rename " + a.path + ": " + error.message());
    }
    for (const auto& [companion_from, companion_to] : companions) {
        fs::rename(companion_from, companion_to, error);
        if (error) {
            return make_error("cannot rename " + utf8_text(companion_from.filename()) + ": " + error.message());
        }
    }
    for (const auto& [folder, files] : changed) {
        if (const auto saved = save_map_folder(folder, files); !saved) {
            return make_error("cannot save " + utf8_text(folder.filename()) + ": " + saved.error().message);
        }
        ++out.maps;
    }
    return out;
}

} // namespace oe::editor
