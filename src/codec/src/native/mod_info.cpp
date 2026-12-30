#include "oe/codec/native/mod_info.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <initializer_list>
#include <optional>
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

// The names of `[interface]`, in the order of the enums in model/interface.hpp.
constexpr std::size_t kServices = 4;
constexpr std::string_view kPartNames[model::kInterfacePartCount]{
    "fire",  "police", "ambulance", "technical",       "speed",   "stats",
    "commands", "unit",   "minimap",   "minimap_buttons", "messages"};
constexpr std::string_view kColorNames[model::kInterfaceColorCount]{
    "panel", "well", "button", "text", "accent", "fire", "police", "ambulance", "technical"};

// 0 or 1: which of the two words the key holds. -1: it is not there, or holds something else.
int one_of(Reader& read, const Table& t, std::string_view where, std::string_view key, std::string_view first,
           std::string_view second) {
    const Value* v = t.find(key);
    if (!v) {
        return -1;
    }
    if (const auto* s = std::get_if<std::string>(&v->data)) {
        if (*s == first) {
            return 0;
        }
        if (*s == second) {
            return 1;
        }
    }
    read.warn(std::string(where) + "." + std::string(key) + " must be \"" + std::string(first) + "\" or \"" +
              std::string(second) + "\"");
    return -1;
}

const Table* subtable(Reader& read, const Table& t, std::string_view key) {
    const Value* v = t.find(key);
    const Table* out = v ? std::get_if<Table>(&v->data) : nullptr;
    if (v && !out) {
        read.warn("interface." + std::string(key) + " must be a table");
    }
    return out;
}

void read_services(Reader& read, const Value& value, model::InterfaceParts& parts) {
    const auto* list = std::get_if<Array>(&value.data);
    if (!list) {
        read.warn("interface.show.services must be a list");
        return;
    }
    std::array<bool, kServices> listed{};
    bool any = false;
    for (const Value& item : *list) {
        const auto* s = std::get_if<std::string>(&item.data);
        const auto* end = kPartNames + kServices;
        const auto* at = s ? std::find(kPartNames, end, *s) : end;
        if (at == end) {
            read.warn("interface.show.services holds fire, police, ambulance and technical only");
        } else {
            listed[static_cast<std::size_t>(at - kPartNames)] = true;
            any = true;
        }
    }
    // Only an empty list hides all four, not one of mistakes.
    if (any || list->empty()) {
        for (std::size_t i = 0; i < kServices; ++i) {
            parts.show(static_cast<model::InterfacePart>(i), listed[i]);
        }
    }
}

void read_show(Reader& read, const Table& t, model::InterfaceParts& parts) {
    for (const auto& [key, value] : t.entries) {
        if (key == "services") {
            read_services(read, value, parts);
        } else if (key == "groups") {
            const auto* n = std::get_if<std::int64_t>(&value.data);
            if (n && *n >= 0 && *n <= model::kMaxUnitGroups) {
                parts.groups = static_cast<std::uint8_t>(*n);
            } else {
                read.warn("interface.show.groups must be 0 to " + std::to_string(model::kMaxUnitGroups));
            }
        } else {
            const auto* end = kPartNames + model::kInterfacePartCount;
            const auto* at = std::find(kPartNames + kServices, end, key);
            if (at == end) {
                read.warn("interface.show." + key + " is not known");
            } else if (const auto* on = std::get_if<bool>(&value.data)) {
                parts.show(static_cast<model::InterfacePart>(at - kPartNames), *on);
            } else {
                read.warn("interface.show." + key + " must be true or false");
            }
        }
    }
}

// "#rrggbb" as 0xRRGGBB.
std::optional<std::uint32_t> parse_color(std::string_view s) {
    if (s.size() != 7 || s[0] != '#') {
        return std::nullopt;
    }
    std::uint32_t out = 0;
    const auto done = std::from_chars(s.data() + 1, s.data() + s.size(), out, 16);
    if (done.ec != std::errc() || done.ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return out;
}

std::string color_text(std::uint32_t color) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::string out = "#000000";
    for (std::size_t i = 0; i < 6; ++i) {
        out[6 - i] = kDigits[(color >> (4 * i)) & 15u];
    }
    return out;
}

void read_interface(Reader& read, const Table& t, model::InterfaceOptions& out) {
    if (const int use = one_of(read, t, "interface", "use", "new", "legacy"); use >= 0) {
        out.use = use == 0 ? model::InterfaceKind::New : model::InterfaceKind::Legacy;
    }
    if (const Table* show = subtable(read, t, "show")) {
        read_show(read, *show, out.parts);
    }
    if (const Table* colors = subtable(read, t, "colors")) {
        for (const auto& [key, value] : colors->entries) {
            const auto* end = kColorNames + model::kInterfaceColorCount;
            const auto* at = std::find(kColorNames, end, key);
            if (at == end) {
                read.warn("interface.colors." + key + " is not known");
                continue;
            }
            const auto* s = std::get_if<std::string>(&value.data);
            const auto color = s ? parse_color(*s) : std::nullopt;
            if (color) {
                out.colors[static_cast<std::size_t>(at - kColorNames)] = color;
            } else {
                read.warn("interface.colors." + key + " must be \"#rrggbb\"");
            }
        }
    }
    if (const Table* pictures = subtable(read, t, "pictures")) {
        const auto source = [&](std::string_view key, model::PictureSource& to) {
            const int n = one_of(read, *pictures, "interface.pictures", key, "rendered", "original");
            if (n >= 0) {
                to = n == 0 ? model::PictureSource::Rendered : model::PictureSource::Original;
            }
        };
        source("vehicles", out.vehicles);
        source("people", out.people);
        source("services", out.services);
        read.unknown(*pictures, "interface.pictures", {"vehicles", "people", "services"});
    }
    read.unknown(t, "interface", {"use", "show", "colors", "pictures"});
}

// Only what differs from the defaults.
Table interface_table(const model::InterfaceOptions& options) {
    Table out;
    if (options.use != model::InterfaceKind::Unset) {
        out.set("use", options.use == model::InterfaceKind::New ? "new" : "legacy");
    }
    Table show;
    Array services;
    for (std::size_t i = 0; i < kServices; ++i) {
        if (options.parts.shown(static_cast<model::InterfacePart>(i))) {
            services.emplace_back(std::string(kPartNames[i]));
        }
    }
    if (services.size() != kServices) {
        show.set("services", std::move(services));
    }
    if (options.parts.groups != model::kMaxUnitGroups) {
        show.set("groups", static_cast<std::int64_t>(options.parts.groups));
    }
    for (std::size_t i = kServices; i < model::kInterfacePartCount; ++i) {
        if (!options.parts.shown(static_cast<model::InterfacePart>(i))) {
            show.set(std::string(kPartNames[i]), false);
        }
    }
    if (!show.entries.empty()) {
        out.set("show", std::move(show));
    }
    Table colors;
    for (std::size_t i = 0; i < model::kInterfaceColorCount; ++i) {
        if (options.colors[i]) {
            colors.set(std::string(kColorNames[i]), color_text(*options.colors[i]));
        }
    }
    if (!colors.entries.empty()) {
        out.set("colors", std::move(colors));
    }
    Table pictures;
    const auto source = [&](const char* key, model::PictureSource from) {
        if (from != model::PictureSource::Unset) {
            pictures.set(key, from == model::PictureSource::Rendered ? "rendered" : "original");
        }
    };
    source("vehicles", options.vehicles);
    source("people", options.people);
    source("services", options.services);
    if (!pictures.entries.empty()) {
        out.set("pictures", std::move(pictures));
    }
    return out;
}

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
    if (const Table* interface_section = read.section(*t, "interface")) {
        read_interface(read, *interface_section, info.game_interface);
    }
    if (version <= kModInfoSchema) {
        read.unknown(*t, "",
                     {"schema", "kind", "id", "name", "version", "author", "info", "icon", "em4_version",
                      "menu", "loading", "interface"});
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
    if (Table options = interface_table(info.game_interface); !options.entries.empty()) {
        t.set("interface", std::move(options));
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

bool is_panel_file(std::string_view path) {
    std::string name = lower(path);
    std::replace(name.begin(), name.end(), '\\', '/');
    std::string_view rest = name;
    constexpr std::string_view kRoot = "ui/game/";
    if (!rest.starts_with(kRoot)) {
        return false;
    }
    rest.remove_prefix(kRoot.size());
    for (const std::string_view folder :
         {"navigator/", "infobar/", "radar/", "vehiclebrowser/", "basewindow/", "supervisor/"}) {
        if (rest.size() > folder.size() && rest.starts_with(folder)) {
            return true;
        }
    }
    return false;
}

bool is_video(std::string_view path) {
    const std::string name = lower(path);
    return name.ends_with(".mpg") || name.ends_with(".mpeg");
}

namespace {
// A game path as one file name without its ending.
std::string flat_name(std::string_view path, std::initializer_list<std::string_view> endings) {
    std::string name = lower(path);
    if (const auto mount = name.find(':'); mount != std::string::npos) {
        name.erase(0, mount + 1);
    }
    for (const std::string_view ending : endings) {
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
    return name;
}
} // namespace

std::string map_picture_path(const model::MapPicture& picture) {
    const char* view = picture.view == model::MapView::Night ? "night"
                       : picture.view == model::MapView::Day ? "day"
                                                             : "top";
    return "OpenEmery/Screens/" + flat_name(picture.map, {".e4m", ".oemap", "/map.toml"}) + "." + view + ".jpg";
}

std::string unit_picture_path(std::string_view prototype) {
    std::string name = flat_name(prototype, {".e4p", ".oeproto.toml"});
    if (constexpr std::string_view kFolder = "prototypes."; name.starts_with(kFolder)) {
        name.erase(0, kFolder.size());
    }
    return "OpenEmery/Units/" + name + ".png";
}

} // namespace oe::codec::native
