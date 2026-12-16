#include "oe/editor/project.hpp"

#include "oe/codec/legacy/asset_refs.hpp"
#include "oe/codec/native/toml.hpp"
#include "oe/editor/file_io.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <cstdio>
#include <system_error>

namespace oe::editor {
namespace {

// The folders of a new project (docs/editor-plan.md 3.3).
constexpr const char* kFolders[] = {"Maps",
                                    "Prototypes/Objects",
                                    "Prototypes/Vehicles",
                                    "Prototypes/Persons",
                                    "Prototypes/Houses",
                                    "Prefabs",
                                    "Missions",
                                    "Models",
                                    "Textures",
                                    "Sounds",
                                    "Scripts",
                                    "UI"};
constexpr std::string_view kGitignore = ".oe-editor/\n.oe-bake/\n";

std::string utf8_name(const std::filesystem::path& path) {
    const std::u8string s = path.filename().u8string();
    return std::string(s.begin(), s.end());
}

std::filesystem::path absolute_folder(const std::filesystem::path& folder) {
    std::error_code error;
    std::filesystem::path out = std::filesystem::absolute(folder, error).lexically_normal();
    if (!out.has_filename() && out.has_parent_path()) {
        out = out.parent_path(); // "mods/kh/" is "mods/kh"
    }
    return out;
}

Result<void> write_text(const std::filesystem::path& file, std::string_view text) {
    return write_file_atomic(file, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
}

std::string hex64(std::uint64_t v) {
    char buf[17];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

std::uint64_t fnv1a(std::string_view s) {
    std::uint64_t h = 14695981039346656037ull;
    for (const char c : s) {
        h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    return h;
}

// An entry of the folder by name without case, as the game finds it.
std::filesystem::path find_entry(const std::filesystem::path& folder, std::string_view name) {
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
        if (vfs::fold_case(utf8_name(it->path())) == name) {
            return it->path();
        }
    }
    return {};
}

bool same_folder(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code error;
    return std::filesystem::equivalent(a, b, error) && !error;
}

// The game's install or data folder, or something inside the data folder. Mods/<mod> in the install
// is a mod.
bool is_game_folder(const std::filesystem::path& folder, const std::filesystem::path& base) {
    std::error_code error;
    const auto real = std::filesystem::weakly_canonical(folder, error);
    const auto has_program = [](const std::filesystem::path& in) {
        return !find_entry(in, codec::legacy::kLegacyGameProgram).empty();
    };
    const auto named_data = [](const std::filesystem::path& p) {
        return vfs::fold_case(utf8_name(p)) == "data";
    };
    if (has_program(real) || (named_data(real) && has_program(real.parent_path()))) {
        return true;
    }
    if (base.empty()) {
        return false;
    }
    const auto data = std::filesystem::weakly_canonical(base, error);
    if (named_data(data) && same_folder(real, data.parent_path())) {
        return true;
    }
    for (auto p = real;; p = p.parent_path()) {
        if (same_folder(p, data)) {
            return true;
        }
        if (p == p.parent_path()) {
            return false;
        }
    }
}

} // namespace

std::string legacy_write_refusal(const std::filesystem::path& folder, const std::filesystem::path& base,
                                 const std::vector<std::string>& listed) {
    if (is_game_folder(folder, base)) {
        return "Read only: the game's own folder is never written.";
    }
    for (const std::string& entry : listed) {
        const std::filesystem::path allowed{std::u8string(entry.begin(), entry.end())};
        if (allowed.is_absolute() && same_folder(folder, allowed)) {
            return {};
        }
    }
    return "Read only: this legacy mod is not listed as writable (writable_legacy_mod in preferences.ini).";
}

std::filesystem::path file_in_folder(const std::filesystem::path& folder, std::string_view path) {
    const std::string relative = vfs::parse(path).path; // ".." cannot leave it
    if (relative.empty()) {
        return {};
    }
    std::filesystem::path at = folder;
    for (std::size_t start = 0; start <= relative.size();) {
        const std::size_t end = std::min(relative.find('/', start), relative.size());
        const std::string name = relative.substr(start, end - start);
        const std::filesystem::path there = find_entry(at, vfs::fold_case(name));
        at = there.empty() ? at / std::filesystem::path(std::u8string(name.begin(), name.end())) : there;
        start = end + 1;
    }
    return at;
}

Result<void> check_mod_info(const model::ModInfo& info) {
    const bool id_ok =
        !info.id.empty() && info.id.size() <= 64 && std::all_of(info.id.begin(), info.id.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        });
    if (!id_ok) {
        return make_error("the id must be 1 to 64 letters, digits or '_'");
    }
    int parts = 0;
    bool digits = false;
    for (const char c : info.version + ".") {
        if (c >= '0' && c <= '9') {
            digits = true;
        } else if (c == '.' && digits) {
            ++parts;
            digits = false;
        } else {
            parts = -100;
            break;
        }
    }
    if (parts != 3) {
        return make_error("the version must be like 1.2.3");
    }
    return {};
}

std::string write_mod_toml(const model::ModInfo& info) {
    codec::native::Table t;
    t.set("schema", kModSchema);
    t.set("kind", "mod");
    t.set("id", info.id);
    t.set("name", info.name);
    t.set("version", info.version);
    t.set("author", info.author);
    t.set("info", info.info);
    return codec::native::write_toml(t);
}

Result<model::ModInfo> read_mod_toml(std::string_view text, std::int64_t* schema) {
    auto t = codec::native::parse_toml(text);
    if (!t) {
        return t.error();
    }
    const std::int64_t version = t->get_int("schema");
    if (t->get_string("kind") != "mod" || version < 1) {
        return make_error("not a mod file (kind = \"mod\" and a schema number)");
    }
    model::ModInfo info;
    info.id = t->get_string("id");
    info.name = t->get_string("name", info.id);
    info.version = t->get_string("version");
    info.author = t->get_string("author");
    info.info = t->get_string("info");
    if (schema) {
        *schema = version;
    }
    return info;
}

Result<std::unique_ptr<Project>> Project::create(const std::filesystem::path& folder,
                                                 const model::ModInfo& info) {
    if (auto ok = check_mod_info(info); !ok) {
        return ok.error();
    }
    const std::filesystem::path root = absolute_folder(folder);
    std::error_code error;
    if (std::filesystem::exists(root, error)) {
        if (!std::filesystem::is_directory(root, error)) {
            return make_error("there is a file of that name");
        }
        for (std::filesystem::directory_iterator it(root, error), end; !error && it != end;
             it.increment(error)) {
            if (!utf8_name(it->path()).starts_with('.')) {
                return make_error("the folder is not empty");
            }
        }
    }
    for (const char* sub : kFolders) {
        std::filesystem::create_directories(root / sub, error);
        if (error) {
            return make_error("cannot create the folders: " + error.message());
        }
    }
    if (auto ok = write_text(root / ".gitignore", kGitignore); !ok) {
        return ok.error();
    }
    // Last: a folder with mod.toml is a whole project.
    if (auto ok = write_text(root / kModFile, write_mod_toml(info)); !ok) {
        return ok.error();
    }
    return open(root, {});
}

Result<std::unique_ptr<Project>> Project::open(const std::filesystem::path& folder,
                                               const std::filesystem::path& cache_root) {
    const std::filesystem::path root = absolute_folder(folder);
    std::error_code error;
    if (!std::filesystem::is_directory(root, error)) {
        return make_error("there is no such folder");
    }
    std::unique_ptr<Project> p(new Project);
    p->folder_ = root;
    if (std::filesystem::exists(root / kModFile, error)) {
        const auto data = read_file(root / kModFile, 1 << 20);
        if (!data) {
            return data.error();
        }
        std::int64_t schema = 0;
        auto info = read_mod_toml({reinterpret_cast<const char*>(data->data()), data->size()}, &schema);
        if (!info) {
            return make_error(std::string(kModFile) + ": " + info.error().message);
        }
        p->info_ = std::move(*info);
        if (schema > kModSchema) {
            p->read_only_ = true;
            p->note_ = "read only: mod.toml is of a newer editor";
        }
    } else {
        p->legacy_ = p->read_only_ = true;
        const auto info_file = find_entry(root, codec::legacy::kLegacyModInfoFile);
        bool looks_like_a_mod = !info_file.empty();
        for (const char* known : {"prototypes", "models", "maps", "textures", "audio", "scripts"}) {
            looks_like_a_mod = looks_like_a_mod || !find_entry(root, known).empty();
        }
        if (!looks_like_a_mod) {
            return make_error("neither a mod project (mod.toml) nor a mod folder");
        }
        if (!info_file.empty()) {
            if (const auto data = read_file(info_file, 1 << 20)) {
                if (auto info = codec::legacy::read_legacy_mod_info(*data)) {
                    p->info_ = std::move(*info);
                }
            }
        }
        if (p->info_.name.empty()) {
            p->info_.name = utf8_name(root);
        }
        p->note_ = "read only: a legacy mod folder";
    }
    if (!p->read_only_) {
        p->state_ = root / ".oe-editor";
    } else if (!cache_root.empty()) {
        const std::u8string key = root.generic_u8string();
        p->state_ = cache_root / hex64(fnv1a(std::string(key.begin(), key.end())));
    }
    return p;
}

Result<OpenDocument*> Project::open_document(std::unique_ptr<Document> document,
                                             const std::filesystem::path& relative,
                                             OpenDocument::Options options) {
    if (read_only_) {
        return make_error("the mod is read only");
    }
    const std::filesystem::path name = relative.lexically_normal();
    if (name.empty() || name.is_absolute() || name.has_root_path() || *name.begin() == "..") {
        return make_error("not a path inside the project");
    }
    const std::filesystem::path file = folder_ / name;
    for (const auto& open : documents_) {
        if (open->file() == file) {
            return open.get();
        }
    }
    options.state_folder = state_;
    options.state_name = name;
    auto opened = OpenDocument::open(std::move(document), file, options);
    if (!opened) {
        return opened.error();
    }
    documents_.push_back(std::move(*opened));
    return documents_.back().get();
}

} // namespace oe::editor
