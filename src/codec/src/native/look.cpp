#include "oe/codec/native/look.hpp"

#include "oe/codec/native/toml.hpp"
#include "oe_builtin_look.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <utility>
#include <variant>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxTimes = 96; // [[time]] blocks of one file
constexpr std::size_t kMaxWarnings = 64;
constexpr std::size_t kMaxPath = 512;

struct Reader {
    std::vector<std::string>& warnings;

    void warn(std::string text) {
        if (warnings.size() < kMaxWarnings) {
            warnings.push_back(std::move(text));
        }
    }

    static std::optional<double> number(const Value& value) {
        std::optional<double> out;
        if (const auto* i = std::get_if<std::int64_t>(&value.data)) {
            out = static_cast<double>(*i);
        } else if (const auto* f = std::get_if<double>(&value.data)) {
            out = *f;
        }
        if (out && !std::isfinite(*out)) {
            out.reset();
        }
        return out;
    }

    static std::optional<model::LookValue> hex_color(std::string_view text) {
        if (text.size() != 7 || text[0] != '#') {
            return std::nullopt;
        }
        model::LookValue out{};
        for (int c = 0; c < 3; ++c) {
            unsigned byte = 0;
            const char* from = text.data() + 1 + 2 * c;
            const auto r = std::from_chars(from, from + 2, byte, 16);
            if (r.ec != std::errc{} || r.ptr != from + 2) {
                return std::nullopt;
            }
            out[static_cast<std::size_t>(c)] = static_cast<float>(byte) / 255.0f;
        }
        return out;
    }

    // A parameter's value: a number, three numbers or "#rrggbb"; tone.curve also by name.
    std::optional<model::LookValue> value(const Value& v, std::size_t param, const std::string& what) {
        const model::LookParamInfo& info = model::kLookParamInfo[param];
        std::optional<model::LookValue> out;
        if (const auto n = number(v)) {
            const auto f = static_cast<float>(*n);
            out = model::LookValue{f, f, f};
        } else if (const auto* s = std::get_if<std::string>(&v.data)) {
            if (static_cast<model::LookParam>(param) == model::LookParam::Curve) {
                const auto found = std::find(model::kLookCurves.begin(), model::kLookCurves.end(), *s);
                if (found != model::kLookCurves.end()) {
                    const auto f = static_cast<float>(found - model::kLookCurves.begin());
                    out = model::LookValue{f, f, f};
                }
            } else if (info.components == 3) {
                out = hex_color(*s);
            }
        } else if (const auto* a = std::get_if<Array>(&v.data); a && info.components == 3 && a->size() == 3) {
            model::LookValue three{};
            bool good = true;
            for (std::size_t c = 0; c < 3; ++c) {
                const auto part = number((*a)[c]);
                good = good && part.has_value();
                three[c] = static_cast<float>(part.value_or(0));
            }
            if (good) {
                out = three;
            }
        }
        if (!out) {
            warn(what + " has no usable value");
            return std::nullopt;
        }
        const model::LookValue given = *out;
        for (float& x : *out) {
            x = std::clamp(x, info.minimum, info.maximum);
        }
        if (*out != given) {
            warn(what + " is outside its range and was limited");
        }
        return out;
    }

    // "18:30", "6:00" or a number of hours, as seconds after midnight.
    std::optional<double> time(const Value& v) {
        if (const auto hours = number(v)) {
            if (*hours >= 0 && *hours < 24) {
                return *hours * 3600;
            }
            return std::nullopt;
        }
        const auto* s = std::get_if<std::string>(&v.data);
        if (!s) {
            return std::nullopt;
        }
        const std::size_t colon = s->find(':');
        if (colon == std::string::npos || colon == 0 || colon > 2 || s->size() != colon + 3) {
            return std::nullopt;
        }
        int h = 0, m = 0;
        const auto a = std::from_chars(s->data(), s->data() + colon, h);
        const auto b = std::from_chars(s->data() + colon + 1, s->data() + s->size(), m);
        if (a.ec != std::errc{} || a.ptr != s->data() + colon || b.ec != std::errc{} ||
            b.ptr != s->data() + s->size() || h < 0 || h > 23 || m < 0 || m > 59) {
            return std::nullopt;
        }
        return h * 3600.0 + m * 60.0;
    }

    // Calls `set` for every parameter of the groups in `from`; `skip`: keys that are not groups.
    template <class Set>
    void groups(const Table& from, std::initializer_list<std::string_view> skip, const std::string& where,
                Set set) {
        for (const auto& [group, content] : from.entries) {
            if (std::find(skip.begin(), skip.end(), group) != skip.end()) {
                continue;
            }
            const auto* table = std::get_if<Table>(&content.data);
            const bool known = std::any_of(model::kLookParamInfo.begin(), model::kLookParamInfo.end(),
                                           [&](const auto& info) { return info.group == group; });
            if (!table || !known) {
                warn(where + ": unknown entry '" + group.substr(0, 64) + "'");
                continue;
            }
            for (const auto& [name, v] : table->entries) {
                if ((group == "grade" && name == "lut") || (group == "sky" && name == "image")) {
                    continue; // read by the caller
                }
                std::size_t i = 0;
                while (i < model::kLookParams &&
                       (model::kLookParamInfo[i].group != group || model::kLookParamInfo[i].name != name)) {
                    ++i;
                }
                if (i == model::kLookParams) {
                    warn(where + ": unknown setting '" + group + "." + name.substr(0, 64) + "'");
                    continue;
                }
                if (const auto good = value(v, i, where + ": " + group + "." + name)) {
                    set(i, *good);
                }
            }
        }
    }

    // The picture a group's `key` names, if it names one.
    std::optional<std::string> path(const Table& from, std::string_view group, std::string_view key) {
        const Value* in = from.find(group);
        const auto* table = in ? std::get_if<Table>(&in->data) : nullptr;
        const Value* v = table ? table->find(key) : nullptr;
        if (!v) {
            return std::nullopt;
        }
        const auto* s = std::get_if<std::string>(&v->data);
        if (!s || s->size() > kMaxPath) {
            warn(std::string(group) + "." + std::string(key) + " is not a path");
            return std::nullopt;
        }
        return *s;
    }
    std::optional<std::string> lut(const Table& from) { return path(from, "grade", "lut"); }
    std::optional<std::string> sky(const Table& from) { return path(from, "sky", "image"); }
};

} // namespace

Result<LookFile> read_look(std::string_view text) {
    if (text.size() > kMaxFileBytes) {
        return make_error("the file is over 256 KB");
    }
    auto parsed = parse_toml(text);
    if (!parsed) {
        return parsed.error();
    }
    const Table& root = *parsed;
    if (root.get_int("version", 1) != 1) {
        return make_error("is of a newer version than this engine reads");
    }
    LookFile out;
    Reader read{out.warnings};
    if (const std::string style = root.get_string("style", "any"); style == "classic") {
        out.style = LookStyle::Classic;
    } else if (style == "photographic") {
        out.style = LookStyle::Photographic;
    } else if (style != "any") {
        read.warn("style is not any, classic or photographic");
    }
    model::Look& look = out.look;

    // The values for all hours.
    read.groups(root, {"version", "style", "time", "rain", "storm", "snow"}, "look",
                [&](std::size_t i, const model::LookValue& v) { look.base[i].keys = {{0, v}}; });
    if (auto path = read.lut(root)) {
        look.luts = {{0, std::move(*path)}};
    }
    if (auto path = read.sky(root)) {
        look.sky_images = {{0, std::move(*path)}};
    }

    // [[time]]: a parameter named in any block takes its course from the blocks alone.
    if (const Value* times = root.find("time")) {
        const auto* list = std::get_if<Array>(&times->data);
        if (!list || list->size() > kMaxTimes) {
            read.warn("time is not a list of at most 96 [[time]] blocks");
        } else {
            std::array<std::vector<model::LookKey>, model::kLookParams> keys;
            std::vector<model::LookLut> luts, skies;
            for (const Value& item : *list) {
                const auto* block = std::get_if<Table>(&item.data);
                const Value* at = block ? block->find("at") : nullptr;
                const auto seconds = at ? read.time(*at) : std::nullopt;
                if (!seconds) {
                    read.warn("a [[time]] block needs at = \"hh:mm\"");
                    continue;
                }
                read.groups(*block, {"at"}, "time", [&](std::size_t i, const model::LookValue& v) {
                    keys[i].push_back({*seconds, v});
                });
                if (auto path = read.lut(*block)) {
                    luts.push_back({*seconds, std::move(*path)});
                }
                if (auto path = read.sky(*block)) {
                    skies.push_back({*seconds, std::move(*path)});
                }
            }
            const auto by_time = [](const auto& a, const auto& b) { return a.seconds < b.seconds; };
            for (std::size_t i = 0; i < model::kLookParams; ++i) {
                if (!keys[i].empty()) {
                    std::stable_sort(keys[i].begin(), keys[i].end(), by_time);
                    look.base[i].keys = std::move(keys[i]);
                }
            }
            if (!luts.empty()) {
                std::stable_sort(luts.begin(), luts.end(), by_time);
                look.luts = std::move(luts);
            }
            if (!skies.empty()) {
                std::stable_sort(skies.begin(), skies.end(), by_time);
                look.sky_images = std::move(skies);
            }
        }
    }

    for (std::size_t w = 0; w < model::kLookWeathers; ++w) {
        const std::string name(model::kLookWeatherNames[w]);
        const Value* v = root.find(name);
        if (!v) {
            continue;
        }
        if (const auto* table = std::get_if<Table>(&v->data)) {
            read.groups(*table, {}, name,
                        [&](std::size_t i, const model::LookValue& value) { look.weather[w][i] = value; });
            look.weather_sky_images[w] = read.sky(*table);
        } else {
            read.warn(name + " is not a table");
        }
    }
    return out;
}

std::string_view built_in_look_text() {
    return kBuiltInLook;
}

std::string_view built_in_sky_text() {
    return kBuiltInSky;
}

std::string_view look_preset_text(std::string_view name) {
    for (const BuiltInPreset& p : kBuiltInPresets) {
        if (p.name == name)
            return p.text;
    }
    return {};
}

void apply_look_layer(const model::Look& over, model::Look& look) {
    for (std::size_t i = 0; i < model::kLookParams; ++i) {
        if (!over.base[i].keys.empty()) {
            look.base[i] = over.base[i];
        }
        for (std::size_t w = 0; w < model::kLookWeathers; ++w) {
            if (over.weather[w][i]) {
                look.weather[w][i] = over.weather[w][i];
            }
        }
    }
    if (!over.luts.empty()) {
        look.luts = over.luts;
    }
    if (!over.sky_images.empty()) {
        look.sky_images = over.sky_images;
    }
    for (std::size_t w = 0; w < model::kLookWeathers; ++w) {
        if (over.weather_sky_images[w]) {
            look.weather_sky_images[w] = over.weather_sky_images[w];
        }
    }
}

std::string write_look(const model::LookValues& values, std::string_view lut, std::string_view sky_image) {
    Table root;
    root.set("version", 1);
    const model::LookValues initial;
    const auto put = [&](std::string_view group, std::string_view name, Value value) {
        Table table;
        if (const Value* have = root.find(group)) {
            table = std::get<Table>(have->data);
        }
        table.set(std::string(name), std::move(value));
        root.set(std::string(group), std::move(table));
    };
    // Rounded, so that the file says 0.1 and not the float nearest to it.
    const auto round = [](float x) { return std::round(static_cast<double>(x) * 10000.0) / 10000.0; };
    for (std::size_t i = 0; i < model::kLookParams; ++i) {
        if (values.v[i] == initial.v[i]) {
            continue;
        }
        const model::LookParamInfo& info = model::kLookParamInfo[i];
        if (static_cast<model::LookParam>(i) == model::LookParam::Curve) {
            const auto n = static_cast<std::size_t>(std::clamp(values.v[i][0], 0.0f, 4.0f));
            put(info.group, info.name, std::string(model::kLookCurves[n]));
        } else if (info.components == 1) {
            put(info.group, info.name, round(values.v[i][0]));
        } else {
            put(info.group, info.name,
                Array{round(values.v[i][0]), round(values.v[i][1]), round(values.v[i][2])});
        }
    }
    if (!lut.empty()) {
        put("grade", "lut", std::string(lut));
    }
    if (!sky_image.empty()) {
        put("sky", "image", std::string(sky_image));
    }
    return write_toml(root);
}

} // namespace oe::codec::native
