#include "oe/codec/dialog.hpp"
#include "oe/codec/legacy/ui.hpp"

#include "oe/codec/legacy/xml.hpp"
#include "oe/core/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <set>

namespace oe::codec::legacy {
namespace {

using Attributes = std::vector<std::pair<std::string, std::string>>;

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = lower(c);
    }
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) {
        s.remove_suffix(1);
    }
    return s;
}

// Sets `key` to `value`; a key that is already there is replaced in place (the
// last value wins, as in the original's XML reader for repeated attributes).
void put(Attributes& attrs, const std::string& key, const std::string& value) {
    for (auto& [k, v] : attrs) {
        if (k == key) {
            v = value;
            return;
        }
    }
    attrs.emplace_back(key, value);
}

Attributes own_attributes(const model::PropertyNode& node) {
    Attributes out;
    for (const auto& p : node.properties) {
        if (p.key.empty()) {
            continue; // element text
        }
        put(out, lower(p.key), model::to_string(p.value));
    }
    return out;
}

const std::string* get(const Attributes& attrs, std::string_view key) {
    for (const auto& [k, v] : attrs) {
        if (k == key) {
            return &v;
        }
    }
    return nullptr;
}

std::optional<int> to_int(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    const std::string t(trim(*s));
    if (t.empty()) {
        return std::nullopt;
    }
    char* end = nullptr;
    const float v = std::strtof(t.c_str(), &end);
    if (end == t.c_str() || !std::isfinite(v) || std::fabs(v) > 1e6f) {
        return std::nullopt;
    }
    return static_cast<int>(std::lround(v));
}

std::optional<float> to_float(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    const std::string t(trim(*s));
    char* end = nullptr;
    const float v = std::strtof(t.c_str(), &end);
    if (t.empty() || end == t.c_str() || !std::isfinite(v)) {
        return std::nullopt;
    }
    return v;
}

std::optional<bool> to_bool(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    const std::string t = lower(trim(*s));
    if (t == "true" || t == "1" || t == "yes") {
        return true;
    }
    if (t == "false" || t == "0" || t == "no") {
        return false;
    }
    return std::nullopt;
}

std::optional<model::UiHAlign> to_halign(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    const std::string t = lower(trim(*s));
    if (t == "left") {
        return model::UiHAlign::Left;
    }
    if (t == "center" || t == "centre") {
        return model::UiHAlign::Center;
    }
    if (t == "right") {
        return model::UiHAlign::Right;
    }
    return std::nullopt;
}

std::optional<model::UiVAlign> to_valign(const std::string* s) {
    if (!s) {
        return std::nullopt;
    }
    const std::string t = lower(trim(*s));
    if (t == "top" || t == "left") { // "left" occurs in the base game's files; read as top
        return model::UiVAlign::Top;
    }
    if (t == "center" || t == "centre") {
        return model::UiVAlign::Center;
    }
    if (t == "bottom" || t == "right") {
        return model::UiVAlign::Bottom;
    }
    return std::nullopt;
}

// Attribute names that map to fields of UiLook or UiElement; everything else
// goes to UiElement::extra.
const std::set<std::string, std::less<>> kKnown = {
    "id",          "x",           "y",           "width",           "height",          "image",
    "imagecolor",  "imagewidth",  "imageheight", "text",            "font",            "textcolor",
    "color",       "blinkcolor",  "textheight",  "texthalign",      "textvalign",      "textmarginleft",
    "textmargintop", "textmarginright", "textmarginbottom", "charspaceh", "charspacev", "singleline",
    "canbepicked", "useclipping", "tooltip",     "call"};

model::UiLook look_from(const Attributes& a) {
    model::UiLook l;
    if (const auto* s = get(a, "image")) {
        l.image = std::string(trim(*s));
        // Some dialogs use a doubled mount separator for button artwork.
        // Normalize only known UI image prefixes, leaving VFS path rules intact.
        const auto sep = l.image->find("::");
        if (sep == 3 || sep == 4) {
            const auto mount = lower(std::string_view(*l.image).substr(0, sep));
            if (mount == "mod" || mount == "base") l.image->erase(sep, 1);
        }
    }
    if (const auto* s = get(a, "imagecolor")) {
        l.image_color = parse_ui_color(*s);
    }
    l.image_width = to_int(get(a, "imagewidth"));
    l.image_height = to_int(get(a, "imageheight"));
    if (const auto* s = get(a, "text")) {
        l.text = *s;
    }
    if (const auto* s = get(a, "font")) {
        l.font = std::string(trim(*s));
    }
    // "color" colours texts (objective states, counters); "textcolor" wins if both are given.
    if (const auto* s = get(a, "color")) {
        l.text_color = parse_ui_color(*s);
    }
    if (const auto* s = get(a, "textcolor")) {
        l.text_color = parse_ui_color(*s);
    }
    if (const auto* s = get(a, "blinkcolor")) {
        l.blink_color = parse_ui_color(*s);
    }
    l.text_scale = to_float(get(a, "textheight"));
    l.halign = to_halign(get(a, "texthalign"));
    l.valign = to_valign(get(a, "textvalign"));
    l.margin_left = to_int(get(a, "textmarginleft"));
    l.margin_top = to_int(get(a, "textmargintop"));
    l.margin_right = to_int(get(a, "textmarginright"));
    l.margin_bottom = to_int(get(a, "textmarginbottom"));
    // Character spacing is written in tenths of a pixel (docs/formats/ui-xml.md).
    if (const auto v = to_float(get(a, "charspaceh"))) {
        l.char_spacing = *v / 10.0f;
    }
    if (const auto v = to_float(get(a, "charspacev"))) {
        l.line_spacing = *v / 10.0f;
    }
    l.single_line = to_bool(get(a, "singleline"));
    return l;
}

std::optional<model::UiState> state_of(std::string_view tag) {
    if (tag == "normal") {
        return model::UiState::Normal;
    }
    if (tag == "highlighted") {
        return model::UiState::Highlighted;
    }
    if (tag == "pressed") {
        return model::UiState::Pressed;
    }
    if (tag == "disabled") {
        return model::UiState::Disabled;
    }
    if (tag == "true") {
        return model::UiState::Checked;
    }
    if (tag == "false") {
        return model::UiState::Unchecked;
    }
    return std::nullopt;
}

model::UiKind kind_of(std::string_view tag) {
    using K = model::UiKind;
    static const std::map<std::string, K, std::less<>> kinds = {
        {"dialog", K::Dialog},         {"page", K::Dialog},           {"box", K::Box},
        {"staticbitmap", K::Bitmap},   {"statictext", K::Text},       {"em3blinktext", K::BlinkText},
        {"button", K::Button},         {"togglebutton", K::ToggleButton}, {"em3scrolltext", K::ScrollText},
        {"textwindow", K::Box},        {"texttemplate", K::Text},     {"slider", K::Slider},
        {"em3vehiclelist", K::ItemList}, {"prev", K::ListPrev},       {"next", K::ListNext},
        {"element", K::ItemTemplate},  {"modelpreview", K::ModelPreview},
        {"em3simplebutton", K::Button}}; // the purchase panel's crew and equipment icons
    const auto it = kinds.find(tag);
    return it == kinds.end() ? K::Style : it->second;
}

class DialogReader {
  public:
    DialogReader(const FileReader& read, std::vector<std::string>& warnings) : read_(read), warnings_(warnings) {}

    // Templates of a style sheet file (its <define> elements, and those of the
    // style sheets it names in turn).
    void load_stylesheet(const std::string& path, int depth) {
        const std::string key = lower(path);
        if (depth > 8 || !loaded_sheets_.insert(key).second) {
            return;
        }
        const std::optional<Bytes> bytes = read_ ? read_(path) : std::nullopt;
        if (!bytes) {
            warnings_.push_back("style sheet not found: " + path);
            return;
        }
        auto doc = read_legacy_xml(*bytes);
        if (!doc) {
            warnings_.push_back(path + ": " + doc.error().message);
            return;
        }
        for (const auto& top : doc->root.children) {
            collect_defines(top, depth);
        }
    }

    // <define> and <stylesheet> elements anywhere below `node`, in document order.
    void collect_defines(const model::PropertyNode& node, int depth) {
        const std::string tag = lower(node.name);
        if (tag == "define") {
            Attributes a = own_attributes(node);
            if (const std::string* id = get(a, "id")) {
                defines_[std::string(trim(*id))] = a;
            }
            return;
        }
        if (tag == "stylesheet") {
            if (const auto* file = node.find("file")) {
                load_stylesheet(model::to_string(file->value), depth + 1);
            }
        }
        for (const auto& c : node.children) {
            collect_defines(c, depth);
        }
    }

    // The attributes of `own` after applying its `call` templates: the templates
    // first, in order, then the element's own attributes over them.
    Attributes resolve(const Attributes& own, int depth = 0) {
        Attributes out;
        if (const std::string* call = get(own, "call"); call && depth < 16) {
            std::string_view rest = *call;
            while (!rest.empty()) {
                const std::size_t semi = rest.find(';');
                const std::string name(trim(rest.substr(0, semi)));
                rest = semi == std::string_view::npos ? std::string_view{} : rest.substr(semi + 1);
                if (name.empty()) {
                    continue;
                }
                const auto it = defines_.find(name);
                if (it == defines_.end()) {
                    if (missing_.insert(name).second) {
                        warnings_.push_back("unknown template: " + name);
                    }
                    continue;
                }
                for (const auto& [k, v] : resolve(it->second, depth + 1)) {
                    if (k != "id") {
                        put(out, k, v);
                    }
                }
            }
        }
        for (const auto& [k, v] : own) {
            if (k != "call") {
                put(out, k, v);
            }
        }
        return out;
    }

    model::UiElement element(const model::PropertyNode& node, int depth) {
        model::UiElement e;
        e.type = lower(node.name);
        e.kind = kind_of(e.type);
        const Attributes a = resolve(own_attributes(node));
        if (const auto* s = get(a, "id")) {
            e.id = std::string(trim(*s));
        }
        e.x = to_int(get(a, "x"));
        e.y = to_int(get(a, "y"));
        e.width = to_int(get(a, "width"));
        e.height = to_int(get(a, "height"));
        e.look = look_from(a);
        e.pickable = to_bool(get(a, "canbepicked")).value_or(true);
        e.clip_children = to_bool(get(a, "useclipping")).value_or(true);
        if (const auto* s = get(a, "tooltip")) {
            e.tooltip = std::string(trim(*s));
        }
        for (const auto& [k, v] : a) {
            if (!kKnown.contains(k)) {
                e.extra.emplace_back(k, v);
            }
        }
        if (depth > 32) {
            warnings_.push_back("elements nested too deeply: " + e.id);
            return e;
        }
        for (const auto& c : node.children) {
            const std::string tag = lower(c.name);
            if (tag == "define" || tag == "stylesheet") {
                continue;
            }
            if (const auto state = state_of(tag)) {
                e.states[static_cast<std::size_t>(*state)] = look_from(resolve(own_attributes(c)));
                continue;
            }
            e.children.push_back(element(c, depth + 1));
        }
        return e;
    }

  private:
    const FileReader& read_;
    std::vector<std::string>& warnings_;
    std::map<std::string, Attributes, std::less<>> defines_;
    std::set<std::string> loaded_sheets_, missing_;
};

int hex_digit(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

std::optional<std::uint8_t> hex_byte(std::string_view s) {
    if (s.size() != 2 || hex_digit(s[0]) < 0 || hex_digit(s[1]) < 0) {
        return std::nullopt;
    }
    return static_cast<std::uint8_t>(hex_digit(s[0]) * 16 + hex_digit(s[1]));
}

bool starts_with_ci(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && lower(s.substr(0, prefix.size())) == prefix;
}

std::optional<model::Service> service_of(std::string_view folder) {
    const std::string f = lower(folder);
    if (f == "fire department") {
        return model::Service::Fire;
    }
    if (f == "police") {
        return model::Service::Police;
    }
    if (f == "ambulance") {
        return model::Service::Ambulance;
    }
    if (f == "tec") {
        return model::Service::Technical;
    }
    return std::nullopt;
}

const model::PropertyNode* child_ci(const model::PropertyNode& n, std::string_view name) {
    for (const auto& c : n.children) {
        if (lower(c.name) == name) {
            return &c;
        }
    }
    return nullptr;
}

std::optional<std::string> attr_ci(const model::PropertyNode& n, std::string_view key) {
    for (const auto& p : n.properties) {
        if (lower(p.key) == key) {
            return model::to_string(p.value);
        }
    }
    return std::nullopt;
}

std::optional<int> value_int(const model::PropertyNode& parent, std::string_view name) {
    if (const auto* c = child_ci(parent, name)) {
        if (const auto v = attr_ci(*c, "value")) {
            return to_int(&*v);
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<model::UiColor> parse_ui_color(std::string_view text) {
    text = trim(text);
    std::string_view rgb = text, alpha;
    if (const std::size_t colon = text.find(':'); colon != std::string_view::npos) {
        rgb = trim(text.substr(0, colon));
        alpha = trim(text.substr(colon + 1));
    }
    if (rgb.size() != 6) {
        return std::nullopt;
    }
    const auto r = hex_byte(rgb.substr(0, 2)), g = hex_byte(rgb.substr(2, 2)), b = hex_byte(rgb.substr(4, 2));
    if (!r || !g || !b) {
        return std::nullopt;
    }
    model::UiColor c{*r, *g, *b, 255};
    if (!alpha.empty()) {
        const auto a = hex_byte(alpha);
        if (!a) {
            return std::nullopt;
        }
        c.a = *a;
    }
    return c;
}

Result<model::UiDialog> read_ui_dialog(ByteView data, const FileReader& read) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* top = nullptr;
    for (const auto& c : doc->root.children) {
        const std::string tag = lower(c.name);
        if (tag == "dialog" || tag == "page") {
            top = &c;
            break;
        }
    }
    if (!top) {
        return make_error("no <dialog> or <page> element");
    }
    model::UiDialog out;
    DialogReader reader(read, out.warnings);
    reader.collect_defines(*top, 0);
    out.root = reader.element(*top, 0);
    out.root.kind = model::UiKind::Dialog;
    return out;
}

Result<std::vector<std::string>> read_string_manifest(ByteView data) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    std::vector<std::string> files;
    for (const auto& top : doc->root.children) {
        for (const auto& f : top.children) {
            if (lower(f.name) == "file") {
                if (const auto name = attr_ci(f, "name")) {
                    files.emplace_back(trim(*name));
                }
            }
        }
    }
    return files;
}

Result<std::size_t> read_string_table(ByteView data, model::StringTable& table) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    std::size_t n = 0;
    for (const auto& top : doc->root.children) {
        for (const auto& s : top.children) {
            if (lower(s.name) != "string") {
                continue;
            }
            const auto name = attr_ci(s, "name");
            if (!name) {
                continue;
            }
            std::string text;
            for (const auto& p : s.properties) {
                if (p.key.empty()) {
                    text = model::to_string(p.value);
                }
            }
            table.entries[std::string(trim(*name))] = std::move(text);
            ++n;
        }
    }
    return n;
}

model::StringTable load_string_tables(const FileReader& read, const std::string& language,
                                      std::vector<std::string>* warnings) {
    model::StringTable table;
    const auto manifest_bytes = read("mod:Specs/metastrings.xml");
    if (!manifest_bytes) {
        if (warnings) {
            warnings->push_back("Specs/metastrings.xml not found");
        }
        return table;
    }
    auto manifest = read_string_manifest(*manifest_bytes);
    if (!manifest) {
        if (warnings) {
            warnings->push_back("Specs/metastrings.xml: " + manifest.error().message);
        }
        return table;
    }
    std::set<std::string> done;
    for (const auto& file : *manifest) {
        std::string path = file;
        if (starts_with_ci(path, "lang:")) {
            path = "mod:Lang/" + language + "/" + path.substr(5);
        }
        if (!done.insert(lower(path)).second) {
            continue; // listed twice
        }
        const auto bytes = read(path);
        if (!bytes) {
            if (warnings) {
                warnings->push_back("text table not found: " + file);
            }
            continue;
        }
        if (auto r = read_string_table(*bytes, table); !r && warnings) {
            warnings->push_back(file + ": " + r.error().message);
        }
    }
    return table;
}

Result<model::UnitEntry> read_unit(ByteView data, const std::string& folder, model::Service service,
                                   bool vehicle, int mission_index) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    const model::PropertyNode* unit = nullptr;
    for (const auto& c : doc->root.children) {
        if (lower(c.name) == "unit") {
            unit = &c;
        }
    }
    if (!unit) {
        return make_error("no <unit> element");
    }
    model::UnitEntry e;
    e.folder = folder;
    e.service = service;
    e.vehicle = vehicle;
    e.id = std::string(trim(attr_ci(*unit, "id").value_or("")));
    const auto* campaign = mission_index > 0 ? child_ci(*unit, "campaign") : nullptr;
    const auto* section = campaign ? campaign : child_ci(*unit, "freeplay");
    if (!section) return e;
    const auto wanted = std::to_string(mission_index);
    for (const auto& entry : section->children) {
        if (lower(entry.name) != "missions") continue;
        if (campaign) {
            // Match whole indices, so a list containing only 11 never enables mission 1.
            const auto list = attr_ci(entry, "value").value_or("");
            auto values = trim(list);
            bool matches = false;
            while (!values.empty()) {
                const auto end = values.find_first_of(" \t\n\r");
                if (values.substr(0, end) == wanted) {
                    matches = true;
                    break;
                }
                if (end == std::string_view::npos) break;
                values = trim(values.substr(end + 1));
            }
            if (!matches) continue;
        }
        const auto* m = &entry;
        if (const auto* p = child_ci(*m, "prototype")) {
            e.prototype = std::string(trim(attr_ci(*p, "name").value_or("")));
        } else if (const auto* ps = child_ci(*m, "prototypes")) {
            if (const auto* first = child_ci(*ps, "prototype")) {
                e.prototype = std::string(trim(attr_ci(*first, "name").value_or("")));
            }
        }
        e.price = value_int(*m, "price").value_or(0);
        e.count = value_int(*m, "count").value_or(0);
        e.space = value_int(*m, "space").value_or(0);
        e.load_space = std::max(0, value_int(*m, "loadspace").value_or(0));
        e.speed = std::max(0, value_int(*m, "speed").value_or(0));
        e.hidden = value_int(*m, "hidden").value_or(0) != 0;
        e.target_only = value_int(*m, "sendmode").value_or(0) == 2;
        if (const auto* equipment = child_ci(*m, "equipment")) {
            for (const auto& u : equipment->children) {
                if (lower(u.name) == "unit") {
                    std::string id(trim(attr_ci(u, "id").value_or("")));
                    if (!id.empty()) {
                        e.equipment.push_back(std::move(id));
                    }
                }
            }
        }
        if (const auto* personnel = child_ci(*m, "personnel")) {
            for (const auto& u : personnel->children) {
                if (lower(u.name) != "unit") {
                    continue;
                }
                std::string id(trim(attr_ci(u, "id").value_or("")));
                if (id.empty()) {
                    continue;
                }
                if (const auto n = value_int(u, "defaultcount")) {
                    e.crew.push_back({std::move(id), std::max(0, *n)});
                } else {
                    e.optional_crew.push_back(std::move(id));
                }
            }
        }
        break;
    }
    return e;
}

Result<void> read_portraits(ByteView data, model::UnitCatalog& catalog) {
    auto doc = read_legacy_xml(data);
    if (!doc) {
        return doc.error();
    }
    for (const auto& top : doc->root.children) {
        for (const auto& p : top.children) {
            if (lower(p.name) != "portrait") {
                continue;
            }
            const auto proto = attr_ci(p, "prototype");
            if (!proto) {
                continue;
            }
            model::UnitPortrait portrait;
            portrait.unit = std::string(trim(attr_ci(p, "unit").value_or("")));
            portrait.variant = std::string(trim(attr_ci(p, "big").value_or("")));
            portrait.text = std::string(trim(attr_ci(p, "text").value_or("")));
            catalog.portraits[model::unit_prototype_key(*proto)] = std::move(portrait);
        }
    }
    return {};
}

model::UnitCatalog load_unit_catalog(const std::vector<std::string>& files, const FileReader& read,
                                     std::vector<std::string>* warnings, int mission_index) {
    struct Found {
        std::string sort_key; // service, kind, folder name (lower case)
        std::string folder;   // as stored
        model::Service service;
        bool vehicle;
    };
    std::vector<Found> found;
    // Pictures by folder (lower case): file names (lower case) -> stored path.
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> pictures;
    std::vector<std::string> equipment_folders; // Units/Equipment/<folder>
    for (const auto& f : files) {
        std::string norm = f;
        std::replace(norm.begin(), norm.end(), '\\', '/');
        const std::string low = lower(norm);
        if (!low.starts_with("units/")) {
            continue;
        }
        // units/<vehicles|personnel>/<service>/<folder>/<file>
        std::vector<std::string_view> parts;
        std::string_view rest = norm;
        while (!rest.empty()) {
            const std::size_t slash = rest.find('/');
            parts.push_back(rest.substr(0, slash));
            rest = slash == std::string_view::npos ? std::string_view{} : rest.substr(slash + 1);
        }
        if (parts.size() == 4 && lower(parts[1]) == "equipment") { // units/equipment/<folder>/<file>
            const std::string folder = std::string(parts[0]) + "/" + std::string(parts[1]) + "/" + std::string(parts[2]);
            const std::string file = lower(parts[3]);
            pictures[lower(folder)].emplace_back(file, norm);
            if (file == "unit.xml") {
                equipment_folders.push_back(folder);
            }
            continue;
        }
        if (parts.size() != 5) {
            continue;
        }
        const std::string folder = std::string(parts[0]) + "/" + std::string(parts[1]) + "/" +
                                   std::string(parts[2]) + "/" + std::string(parts[3]);
        const std::string file = lower(parts[4]);
        pictures[lower(folder)].emplace_back(file, norm);
        if (file != "unit.xml") {
            continue;
        }
        const std::string kind = lower(parts[1]);
        const auto service = service_of(parts[2]);
        if ((kind != "vehicles" && kind != "personnel") || !service) {
            continue;
        }
        const bool vehicle = kind == "vehicles";
        found.push_back({std::to_string(static_cast<int>(*service)) + (vehicle ? "a" : "b") + lower(parts[3]),
                         folder, *service, vehicle});
    }
    std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.sort_key < b.sort_key; });

    model::UnitCatalog catalog;
    for (const auto& f : found) {
        const auto bytes = read("mod:" + f.folder + "/unit.xml");
        if (!bytes) {
            continue;
        }
        auto unit = read_unit(*bytes, f.folder, f.service, f.vehicle, mission_index);
        if (!unit) {
            if (warnings) {
                warnings->push_back(f.folder + "/unit.xml: " + unit.error().message);
            }
            continue;
        }
        if (mission_index > 0 && unit->prototype.empty()) continue;
        const auto& pics = pictures[lower(f.folder)];
        auto picture = [&](const std::string& name) -> std::string {
            for (const auto& [file, path] : pics) {
                if (file == name) {
                    return "mod:" + path;
                }
            }
            return {};
        };
        static constexpr const char* kButtonStates[4] = {"on", "ov", "cl", "dis"};
        if (f.vehicle) {
            for (int i = 0; i < 4; ++i) {
                unit->button_images[static_cast<std::size_t>(i)] =
                    picture(std::string("browser_") + kButtonStates[i] + ".dds");
            }
            for (int i = 0; i < 3; ++i) {
                unit->icon_images[static_cast<std::size_t>(i)] =
                    picture(std::string("icon_") + kButtonStates[i] + ".dds");
            }
            unit->portrait = picture("big.dds");
        } else {
            // Persons have variants: big_<variant>.dds, browser_<variant>_<state>.dds.
            for (const auto& [file, path] : pics) {
                if (file.starts_with("big_") && file.ends_with(".dds")) {
                    unit->portraits.emplace_back(file.substr(4, file.size() - 8), "mod:" + path);
                }
            }
            std::sort(unit->portraits.begin(), unit->portraits.end());
            const std::string variant = unit->portraits.empty() ? "" : unit->portraits.front().first + "_";
            for (int i = 0; i < 4; ++i) {
                unit->button_images[static_cast<std::size_t>(i)] =
                    picture("browser_" + variant + kButtonStates[i] + ".dds");
            }
            for (int i = 0; i < 3; ++i) {
                unit->icon_images[static_cast<std::size_t>(i)] =
                    picture("icon_" + variant + kButtonStates[i] + ".dds");
            }
            if (!unit->portraits.empty()) {
                unit->portrait = unit->portraits.front().second;
            }
            for (const auto& [name, big] : unit->portraits) {
                std::array<std::string, 3> seat;
                for (std::size_t i = 0; i < seat.size(); ++i) {
                    const std::string file = name + "_" + kButtonStates[i] + ".dds";
                    seat[i] = picture("portr_" + file);
                    if (seat[i].empty()) {
                        seat[i] = picture("icon_" + file);
                    }
                }
                unit->seat_images.emplace_back(name, std::move(seat));
            }
        }
        catalog.units.push_back(std::move(*unit));
    }
    // Equipment, in folder order (the number prefix: F010, F020, ..., P010).
    std::sort(equipment_folders.begin(), equipment_folders.end(),
              [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    for (const auto& folder : equipment_folders) {
        const auto bytes = read("mod:" + folder + "/unit.xml");
        if (!bytes) {
            continue;
        }
        auto doc = read_legacy_xml(*bytes);
        if (!doc) {
            if (warnings) {
                warnings->push_back(folder + "/unit.xml: " + doc.error().message);
            }
            continue;
        }
        for (const auto& c : doc->root.children) {
            if (lower(c.name) != "unit") {
                continue;
            }
            model::EquipmentEntry e;
            e.id = std::string(trim(attr_ci(c, "id").value_or("")));
            e.folder = folder;
            if (e.id.empty()) {
                continue;
            }
            const auto& pics = pictures[lower(folder)];
            static constexpr const char* kIcons[3] = {"icon.dds", "icon_active.dds", "icon_down.dds"};
            for (std::size_t i = 0; i < 3; ++i) {
                for (const auto& [file, path] : pics) {
                    if (file == kIcons[i]) {
                        e.icon_images[i] = "mod:" + path;
                    }
                }
            }
            catalog.equipment.push_back(std::move(e));
        }
    }
    if (const auto bytes = read("mod:Specs/portraits.xml")) {
        if (auto r = read_portraits(*bytes, catalog); !r && warnings) {
            warnings->push_back("Specs/portraits.xml: " + r.error().message);
        }
    }
    return catalog;
}

std::string read_credits(ByteView data) {
    const std::string source = text::decode_legacy_text(data);
    std::string out;
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source.compare(i, 3, "\xc2\xa7(") == 0 && i + 4 < source.size() && source[i + 4] == ')' &&
            source[i + 3] >= '0' && source[i + 3] <= '9') {
            i += 4;
        } else if (source[i] != '\r') {
            out.push_back(source[i]);
        }
    }
    return out;
}

} // namespace oe::codec::legacy

namespace oe::codec {

Result<DialogLayout> load_dialog(const std::string& path, const DialogFileReader& read) {
    auto bytes = read(path);
    if (!bytes) return make_error("Cannot load dialog " + path);
    auto parsed = legacy::read_ui_dialog(*bytes, read);
    if (!parsed) return parsed.error();
    DialogLayout out{std::move(*parsed), {}};
    for (const auto& element : out.dialog.root.children) {
        const auto* name = element.attribute("name");
        if (!name || name->empty()) continue;
        const auto* caption = element.attribute("caption");
        using Kind = DialogControl::Kind;
        const auto kind = element.type == "checkbox" ? Kind::Checkbox
                          : element.type == "button" ? Kind::Button : Kind::Label;
        out.controls.push_back({*name, caption ? *caption : "", kind});
    }
    return out;
}

} // namespace oe::codec
