#include "oe/codec/native/mod_config.hpp"

#include "oe/codec/native/toml.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxWarnings = 64;

using model::ConfigSetting;
using model::ConfigType;
using model::ConfigValue;

// Cut to at most `max` bytes, not inside a UTF-8 sequence.
std::string cut(std::string s, std::size_t max) {
    if (s.size() > max) {
        std::size_t n = max;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) {
            --n;
        }
        s.resize(n);
    }
    return s;
}

struct Warnings {
    std::vector<std::string>& out;
    void operator()(std::string text) {
        if (out.size() < kMaxWarnings) {
            out.push_back(cut(std::move(text), 300));
        }
    }
};

const std::string* text_of(const Table& t, std::string_view key) {
    const Value* v = t.find(key);
    return v ? std::get_if<std::string>(&v->data) : nullptr;
}

std::optional<double> number_of(const Value& v) {
    if (const auto* i = std::get_if<std::int64_t>(&v.data)) {
        return static_cast<double>(*i);
    }
    if (const auto* f = std::get_if<double>(&v.data); f && std::isfinite(*f)) {
        return *f;
    }
    return std::nullopt;
}

std::int32_t to_int(double v, std::int32_t lo, std::int32_t hi) {
    return static_cast<std::int32_t>(std::clamp(std::round(v), static_cast<double>(lo), static_cast<double>(hi)));
}

float to_float(double v, float lo, float hi) {
    return static_cast<float>(std::clamp(v, static_cast<double>(lo), static_cast<double>(hi)));
}

// A value of the file as the setting's: false if its type is wrong. `clamped` if it did not fit.
bool read_value(const Value& from, const ConfigSetting& s, ConfigValue& to, bool& clamped) {
    clamped = false;
    switch (s.type) {
    case ConfigType::Bool:
        if (const auto* b = std::get_if<bool>(&from.data)) {
            to.integer = *b ? 1 : 0;
            return true;
        }
        return false;
    case ConfigType::Int: {
        const auto v = number_of(from);
        if (!v || std::round(*v) != *v) {
            return false;
        }
        to.integer = to_int(*v, s.min_int, s.max_int);
        clamped = static_cast<double>(to.integer) != *v;
        return true;
    }
    case ConfigType::Float: {
        const auto v = number_of(from);
        if (!v) {
            return false;
        }
        to.number = to_float(*v, s.min_float, s.max_float);
        clamped = *v < static_cast<double>(s.min_float) || *v > static_cast<double>(s.max_float);
        return true;
    }
    case ConfigType::Choice: {
        const auto* t = std::get_if<std::string>(&from.data);
        if (!t) {
            return false;
        }
        const auto it = std::find(s.choices.begin(), s.choices.end(), *t);
        if (it == s.choices.end()) {
            return false;
        }
        to.integer = static_cast<std::int32_t>(it - s.choices.begin());
        return true;
    }
    case ConfigType::String:
        if (const auto* t = std::get_if<std::string>(&from.data)) {
            to.text = cut(*t, model::kMaxConfigText);
            clamped = to.text.size() != t->size();
            return true;
        }
        return false;
    }
    return false;
}

Value write_value(const ConfigSetting& s) {
    switch (s.type) {
    case ConfigType::Bool: return Value(s.value.integer != 0);
    case ConfigType::Int: return Value(static_cast<std::int64_t>(s.value.integer));
    case ConfigType::Float: {
        // The shortest decimal of the float, not of the double nearest to it (0.1, not
        // 0.10000000149011612).
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.7g", static_cast<double>(s.value.number));
        return Value(std::strtod(buf, nullptr));
    }
    case ConfigType::Choice:
        return s.value.integer >= 0 && static_cast<std::size_t>(s.value.integer) < s.choices.size()
                   ? Value(s.choices[static_cast<std::size_t>(s.value.integer)])
                   : Value(std::string());
    case ConfigType::String: return Value(s.value.text);
    }
    return Value(false);
}

bool good_key(const std::string& key) {
    return !key.empty() && key.size() <= model::kMaxConfigKey &&
           std::all_of(key.begin(), key.end(), [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                      c == '-' || c == '.';
           });
}

// The mod id as a file name: letters, digits, "_", "-" and " ", at most 64 bytes.
std::string file_name(std::string_view id) {
    std::string out;
    for (const char c : id.substr(0, model::kMaxConfigKey)) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-' || c == ' ';
        out += ok ? c : '_';
    }
    return out.empty() ? std::string("mod") : out;
}

// min, max and step of an int or float setting.
void read_range(const Table& t, ConfigSetting& s, const std::string& where, Warnings& warn) {
    const auto get = [&](std::string_view key) -> std::optional<double> {
        const Value* v = t.find(key);
        if (!v) {
            return std::nullopt;
        }
        const auto n = number_of(*v);
        if (!n) {
            warn(where + ": " + std::string(key) + " must be a number");
        }
        return n;
    };
    const auto lo = get("min"), hi = get("max"), step = get("step");
    if (s.type == ConfigType::Int) {
        s.min_int = lo ? to_int(*lo, -model::kMaxConfigInt, model::kMaxConfigInt) : -model::kMaxConfigInt;
        s.max_int = hi ? to_int(*hi, -model::kMaxConfigInt, model::kMaxConfigInt) : model::kMaxConfigInt;
        if (s.min_int > s.max_int) {
            warn(where + ": min is above max");
            std::swap(s.min_int, s.max_int);
        }
        s.step_int = step ? to_int(*step, 1, model::kMaxConfigInt) : 1;
    } else {
        s.min_float = lo ? to_float(*lo, -1.0e9f, 1.0e9f) : -1.0e9f;
        s.max_float = hi ? to_float(*hi, -1.0e9f, 1.0e9f) : 1.0e9f;
        if (s.min_float > s.max_float) {
            warn(where + ": min is above max");
            std::swap(s.min_float, s.max_float);
        }
        const float span = s.max_float - s.min_float;
        s.step_float = lo && hi && span > 0 ? span / 10.0f : 0.1f;
        if (step && *step > 0) {
            s.step_float = to_float(*step, 0.000001f, 1.0e9f);
        }
    }
}

std::optional<ConfigSetting> read_setting(const Table& t, const std::string& where, Warnings& warn) {
    ConfigSetting s;
    const std::string* key = text_of(t, "key");
    if (!key || !good_key(*key)) {
        warn(where + ": needs a key of letters, digits, \"_\", \"-\" and \".\" (at most 64)");
        return std::nullopt;
    }
    s.key = *key;
    const std::string here = where + " (" + s.key + ")";
    const std::string* type = text_of(t, "type");
    if (!type) {
        warn(here + ": has no type");
        return std::nullopt;
    }
    if (*type == "bool") {
        s.type = ConfigType::Bool;
    } else if (*type == "int") {
        s.type = ConfigType::Int;
    } else if (*type == "float") {
        s.type = ConfigType::Float;
    } else if (*type == "choice") {
        s.type = ConfigType::Choice;
    } else if (*type == "string") {
        s.type = ConfigType::String;
    } else {
        warn(here + ": unknown type \"" + cut(*type, 32) + "\"");
        return std::nullopt;
    }
    const std::string* label = text_of(t, "label");
    s.label = cut(label && !label->empty() ? *label : s.key, model::kMaxConfigKey);
    if (const std::string* tip = text_of(t, "tooltip")) {
        s.tooltip = cut(*tip, model::kMaxConfigTooltip);
    }
    if (s.type == ConfigType::Int || s.type == ConfigType::Float) {
        read_range(t, s, here, warn);
    }
    if (s.type == ConfigType::Choice) {
        const Value* v = t.find("choices");
        const Array* list = v ? std::get_if<Array>(&v->data) : nullptr;
        for (std::size_t i = 0; list && i < list->size(); ++i) {
            const auto* c = std::get_if<std::string>(&(*list)[i].data);
            if (!c || c->empty() || c->size() > model::kMaxConfigKey ||
                s.choices.size() >= model::kMaxConfigChoices ||
                std::find(s.choices.begin(), s.choices.end(), *c) != s.choices.end()) {
                warn(here + ": a choice is left out (empty, double, too long or too many)");
            } else {
                s.choices.push_back(*c);
            }
        }
        if (s.choices.empty()) {
            warn(here + ": a choice setting needs choices");
            return std::nullopt;
        }
    }
    // The default: the file's, else the type's zero clamped into the range.
    if (s.type == ConfigType::Int) {
        s.def.integer = std::clamp(0, s.min_int, s.max_int);
    } else if (s.type == ConfigType::Float) {
        s.def.number = std::clamp(0.0f, s.min_float, s.max_float);
    }
    if (const Value* v = t.find("default")) {
        ConfigValue value = s.def;
        bool clamped = false;
        if (!read_value(*v, s, value, clamped)) {
            warn(here + ": default does not fit the type");
        } else {
            if (clamped) {
                warn(here + ": default is out of range");
            }
            s.def = std::move(value);
        }
    }
    s.value = s.def;
    return s;
}

} // namespace

Result<ModConfig> read_mod_config(std::string_view text, std::string_view folder) {
    if (text.size() > kMaxFileBytes) {
        return make_error("the file is larger than 256 KiB");
    }
    const Result<Table> root = parse_toml(text);
    if (!root) {
        return root.error();
    }
    ModConfig out;
    Warnings warn{out.warnings};
    const std::string* id = text_of(*root, "id");
    const std::string mod = file_name(id && !id->empty() ? std::string_view(*id) : folder);
    const std::string* title_text = text_of(*root, "title");
    const std::string title = cut(title_text && !title_text->empty() ? *title_text : mod, model::kMaxConfigKey);
    const Value* v = root->find("setting");
    const Array* list = v ? std::get_if<Array>(&v->data) : nullptr;
    if (v && !list) {
        warn("setting must be a list of tables, as [[setting]]");
    }
    for (std::size_t i = 0; list && i < list->size(); ++i) {
        const std::string where = "setting " + std::to_string(i + 1);
        const auto* t = std::get_if<Table>(&(*list)[i].data);
        if (!t) {
            warn(where + ": is not a table");
            continue;
        }
        if (out.settings.size() >= model::kMaxConfigSettings) {
            warn("more than 512 settings: the rest is left out");
            break;
        }
        if (auto s = read_setting(*t, where, warn)) {
            const auto same = [&](const ConfigSetting& o) { return o.key == s->key; };
            if (std::any_of(out.settings.begin(), out.settings.end(), same)) {
                warn(where + ": the key " + s->key + " is declared twice");
                continue;
            }
            s->mod = mod;
            s->title = title;
            out.settings.push_back(std::move(*s));
        }
    }
    return out;
}

Result<std::vector<std::string>> apply_config_values(std::string_view text,
                                                     const std::vector<ConfigSetting*>& settings) {
    if (text.size() > kMaxFileBytes) {
        return make_error("the file is larger than 256 KiB");
    }
    const Result<Table> root = parse_toml(text);
    if (!root) {
        return root.error();
    }
    std::vector<std::string> warnings;
    Warnings warn{warnings};
    const Value* v = root->find("values");
    const auto* values = v ? std::get_if<Table>(&v->data) : nullptr;
    if (!values) {
        warn("no [values]");
        return warnings;
    }
    for (ConfigSetting* s : settings) {
        const Value* saved = values->find(s->key);
        if (!saved) {
            continue;
        }
        ConfigValue value = s->def;
        bool clamped = false;
        if (!read_value(*saved, *s, value, clamped)) {
            warn(s->key + ": the saved value does not fit, the default is used");
            continue;
        }
        if (clamped) {
            warn(s->key + ": the saved value is out of range, clamped");
        }
        s->value = std::move(value);
    }
    return warnings;
}

std::string write_config_values(std::string_view old_text, const std::vector<const ConfigSetting*>& settings) {
    Table values;
    if (old_text.size() <= kMaxFileBytes) {
        if (const Result<Table> old = parse_toml(old_text)) {
            const Value* v = old->find("values");
            if (const auto* t = v ? std::get_if<Table>(&v->data) : nullptr) {
                for (const auto& [key, value] : t->entries) {
                    const auto same = [&](const ConfigSetting* s) { return s->key == key; };
                    if (std::none_of(settings.begin(), settings.end(), same)) {
                        values.entries.emplace_back(key, value);
                    }
                }
            }
        }
    }
    for (const ConfigSetting* s : settings) {
        if (s->value != s->def) {
            values.entries.emplace_back(s->key, write_value(*s));
        }
    }
    Table root;
    root.set("values", Value(std::move(values)));
    return write_toml(root);
}

} // namespace oe::codec::native
