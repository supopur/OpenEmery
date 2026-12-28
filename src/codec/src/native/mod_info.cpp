#include "oe/codec/native/mod_info.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxList = 256;
constexpr std::string_view kDynamic = "dynamic";
constexpr std::string_view kLegacyIcon = "e4mod.dds";

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

class Reader {
  public:
    explicit Reader(std::vector<std::string>* warnings) : warnings_(warnings) {}

    void warn(std::string text) {
        if (warnings_ && warnings_->size() < 64) {
            warnings_->push_back(std::move(text));
        }
    }
    const Table* section(const Table& root, std::string_view key) {
        const Value* v = root.find(key);
        const Table* t = v ? std::get_if<Table>(&v->data) : nullptr;
        if (v && !t) {
            warn("[" + std::string(key) + "] must be a table");
        }
        return t;
    }
    std::string text(const Table& t, std::string_view where, std::string_view key) {
        const Value* v = t.find(key);
        if (!v) {
            return {};
        }
        if (const auto* s = std::get_if<std::string>(&v->data)) {
            return *s == kDynamic ? std::string() : *s;
        }
        warn(name(where, key) + " must be a text");
        return {};
    }
    // One text or a list of them.
    std::vector<std::string> texts(const Table& t, std::string_view where, std::string_view key) {
        const Value* v = t.find(key);
        const Array* list = v ? std::get_if<Array>(&v->data) : nullptr;
        if (!list) {
            auto one = text(t, where, key);
            return one.empty() ? std::vector<std::string>{} : std::vector<std::string>{std::move(one)};
        }
        std::vector<std::string> out;
        for (const Value& item : *list) {
            const auto* s = std::get_if<std::string>(&item.data);
            if (!s || s->empty()) {
                warn(name(where, key) + " must hold texts only");
            } else if (out.size() == kMaxList) {
                warn(name(where, key) + " is cut to " + std::to_string(kMaxList));
                break;
            } else {
                out.push_back(*s);
            }
        }
        return out;
    }
    void unknown(const Table& t, std::string_view where, std::initializer_list<std::string_view> known) {
        for (const auto& [key, value] : t.entries) {
            if (std::find(known.begin(), known.end(), key) == known.end()) {
                warn(name(where, key) + " is not known");
            }
        }
    }

  private:
    static std::string name(std::string_view where, std::string_view key) {
        return where.empty() ? std::string(key) : std::string(where) + "." + std::string(key);
    }
    std::vector<std::string>* warnings_;
};

Value list_of(const std::vector<std::string>& texts) {
    Array out;
    for (const auto& text : texts) {
        out.emplace_back(text);
    }
    return Value(std::move(out));
}

} // namespace

Result<model::ModInfo> read_mod_info(std::string_view text, std::int64_t* schema,
                                     std::vector<std::string>* warnings) {
    if (text.size() > kMaxFileBytes) {
        return make_error("larger than 256 KB");
    }
    if (text.starts_with("\xEF\xBB\xBF")) { // Notepad
        text.remove_prefix(3);
    }
    const auto t = parse_toml(text);
    if (!t) {
        return t.error();
    }
    const std::int64_t version = t->get_int("schema");
    if (t->get_string("kind") != "mod" || version < 1) {
        return make_error("not a mod file (kind = \"mod\" and a schema number)");
    }
    Reader read(warnings);
    model::ModInfo info;
    info.id = t->get_string("id");
    info.name = t->get_string("name", info.id);
    info.version = t->get_string("version");
    info.author = t->get_string("author");
    info.info = t->get_string("info");
    info.icon = t->get_string("icon");
    info.em4_version = t->get_string("em4_version");
    if (const Table* menu = read.section(*t, "menu")) {
        info.menu.background = read.text(*menu, "menu", "background");
        info.menu.map = read.text(*menu, "menu", "map");
        read.unknown(*menu, "menu", {"background", "map"});
    }
    if (const Table* loading = read.section(*t, "loading")) {
        info.loading.images = read.texts(*loading, "loading", "images");
        info.loading.vehicles = read.texts(*loading, "loading", "vehicles");
        read.unknown(*loading, "loading", {"images", "vehicles"});
    }
    if (version <= kModInfoSchema) {
        read.unknown(*t, "",
                     {"schema", "kind", "id", "name", "version", "author", "info", "icon", "em4_version",
                      "menu", "loading"});
    }
    if (schema) {
        *schema = version;
    }
    return info;
}

std::string write_mod_info(const model::ModInfo& info) {
    Table t;
    t.set("schema", kModInfoSchema);
    t.set("kind", "mod");
    t.set("id", info.id);
    t.set("name", info.name);
    t.set("version", info.version);
    t.set("author", info.author);
    t.set("info", info.info);
    const auto optional = [](Table& to, const char* key, const std::string& value) {
        if (!value.empty()) {
            to.set(key, value);
        }
    };
    optional(t, "icon", info.icon);
    optional(t, "em4_version", info.em4_version);
    Table menu;
    optional(menu, "background", info.menu.background);
    optional(menu, "map", info.menu.map);
    if (!menu.entries.empty()) {
        t.set("menu", std::move(menu));
    }
    Table loading;
    if (!info.loading.images.empty()) {
        loading.set("images", list_of(info.loading.images));
    }
    if (!info.loading.vehicles.empty()) {
        loading.set("vehicles", list_of(info.loading.vehicles));
    }
    if (!loading.entries.empty()) {
        t.set("loading", std::move(loading));
    }
    return write_toml(t);
}

model::ModInfo merge_mod_info(model::ModInfo toml, const model::ModInfo& legacy) {
    for (const auto field : {&model::ModInfo::name, &model::ModInfo::version, &model::ModInfo::author,
                             &model::ModInfo::info, &model::ModInfo::em4_version}) {
        if ((toml.*field).empty()) {
            toml.*field = legacy.*field;
        }
    }
    return toml;
}

model::ModInfo port_mod_info(model::ModInfo legacy, bool has_icon) {
    if (legacy.id.empty()) {
        bool gap = false;
        for (const char c : lower(legacy.name)) {
            if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
                if (gap && !legacy.id.empty()) {
                    legacy.id += '_';
                }
                legacy.id += c;
                gap = false;
            } else {
                gap = true;
            }
        }
        legacy.id.resize(std::min<std::size_t>(legacy.id.size(), 64));
        if (legacy.id.empty()) {
            legacy.id = "mod";
        }
    }
    if (legacy.icon.empty() && has_icon) {
        legacy.icon = kLegacyIcon;
    }
    return legacy;
}

bool is_video(std::string_view path) {
    const std::string name = lower(path);
    return name.ends_with(".mpg") || name.ends_with(".mpeg");
}

std::string map_picture_path(const model::MapPicture& picture) {
    std::string name = lower(picture.map);
    if (const auto mount = name.find(':'); mount != std::string::npos) {
        name.erase(0, mount + 1);
    }
    for (const std::string_view ending : {".e4m", ".oemap", "/map.toml"}) {
        if (name.ends_with(ending)) {
            name.resize(name.size() - ending.size());
            break;
        }
    }
    std::replace(name.begin(), name.end(), '\\', '.');
    std::replace(name.begin(), name.end(), '/', '.');
    while (name.starts_with('.')) {
        name.erase(0, 1);
    }
    const char* view = picture.view == model::MapView::Night ? "night"
                       : picture.view == model::MapView::Day ? "day"
                                                             : "top";
    return "OpenEmery/Screens/" + name + "." + view + ".jpg";
}

} // namespace oe::codec::native
