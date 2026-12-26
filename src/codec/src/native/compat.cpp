#include "oe/codec/native/compat.hpp"

#include "oe/codec/native/toml.hpp"
#include "oe_builtin_compat.hpp"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <system_error>
#include <utility>
#include <variant>

namespace oe::codec::native {
namespace {

constexpr std::size_t kMaxFileBytes = 256 * 1024;
constexpr std::size_t kMaxText = 512; // a name or a path
constexpr std::size_t kMaxItems = 256; // entries of one table or list
constexpr std::size_t kMaxWarnings = 64;
constexpr std::int64_t kMaxCount = 10000;
constexpr double kMaxLength = 100000; // world units

struct Reader {
    std::vector<std::string>& warnings;

    void warn(std::string text) {
        if (warnings.size() < kMaxWarnings) {
            warnings.push_back(std::move(text));
        }
    }

    // `what` names the value in a warning; it is never text from the file.
    std::optional<std::string> text(const Value& value, std::string_view what) {
        const auto* s = std::get_if<std::string>(&value.data);
        if (!s || s->size() > kMaxText) {
            warn(std::string(what) + " is not a short string");
            return std::nullopt;
        }
        return *s;
    }

    // Leaves `out` as it is unless the table has a good value.
    void string(const Table& table, std::string_view key, std::string& out) {
        if (const Value* v = table.find(key)) {
            if (auto s = text(*v, key)) {
                out = std::move(*s);
            }
        }
    }

    void length(const Table& table, std::string_view key, float& out) {
        const Value* v = table.find(key);
        if (!v) {
            return;
        }
        std::optional<double> number;
        if (const auto* i = std::get_if<std::int64_t>(&v->data)) {
            number = static_cast<double>(*i);
        } else if (const auto* f = std::get_if<double>(&v->data)) {
            number = *f;
        }
        if (!number || !std::isfinite(*number) || *number < 0 || *number > kMaxLength) {
            warn(std::string(key) + " is not a length");
            return;
        }
        out = static_cast<float>(*number);
    }

    std::optional<std::int32_t> count(const Value& value, std::string_view what) {
        const auto* i = std::get_if<std::int64_t>(&value.data);
        if (!i || *i < 0 || *i > kMaxCount) {
            warn(std::string(what) + ": a value is not a count from 0 to 10000");
            return std::nullopt;
        }
        return static_cast<std::int32_t>(*i);
    }

    const Table* table(const Table& from, std::string_view key) {
        const Value* v = from.find(key);
        if (!v) {
            return nullptr;
        }
        const auto* t = std::get_if<Table>(&v->data);
        if (!t || t->entries.size() > kMaxItems) {
            warn(std::string(key) + " is not a table of at most 256 entries");
            return nullptr;
        }
        return t;
    }

    const Array* array(const Value& value, std::string_view what) {
        const auto* a = std::get_if<Array>(&value.data);
        if (!a || a->size() > kMaxItems) {
            warn(std::string(what) + " is not a list of at most 256 entries");
            return nullptr;
        }
        return a;
    }

    void collapse(const Table& table, model::CompatRules& rules) {
        model::CompatCollapse c;
        string(table, "mission", c.mission);
        string(table, "trigger", c.trigger);
        string(table, "trigger_prototype", c.trigger_prototype);
        string(table, "victim", c.victim);
        string(table, "debris", c.debris);
        string(table, "debris_prototype", c.debris_prototype);
        string(table, "at_trigger_prototype", c.at_trigger_prototype);
        if (c.mission.empty() || c.trigger.empty() || c.debris.empty()) {
            warn("a collapse needs mission, trigger and debris");
            return;
        }
        rules.collapses.push_back(std::move(c));
    }
};

} // namespace

Result<std::vector<std::string>> apply_compat(std::string_view text, model::CompatRules& rules) {
    if (text.size() > kMaxFileBytes) {
        return make_error("the file is over 256 KB");
    }
    auto parsed = parse_toml(text);
    if (!parsed) {
        return parsed.error();
    }
    const Table& root = *parsed;
    std::vector<std::string> warnings;
    Reader read{warnings};
    read.string(root, "bridge_segment", rules.bridge_segment);
    read.length(root, "bridge_segment_length", rules.bridge_segment_length);
    read.length(root, "bridge_segment_height", rules.bridge_segment_height);
    read.string(root, "deployed_jumppad", rules.deployed_jumppad);
    read.string(root, "packed_jumppad", rules.packed_jumppad);
    read.string(root, "door_close_sound", rules.door_close_sound);
    if (const Table* t = read.table(root, "default_transports")) {
        for (const auto& [key, value] : t->entries) {
            std::int32_t type = 0;
            const char* end = key.data() + key.size();
            const auto number = std::from_chars(key.data(), end, type);
            if (number.ec != std::errc{} || number.ptr != end || type < 0) {
                read.warn("default_transports: a key is not a vehicle type number");
                continue;
            }
            if (const auto places = read.count(value, "default_transports")) {
                rules.default_transports[type] = *places;
            }
        }
    }
    if (const Table* t = read.table(root, "max_open_events")) {
        for (const auto& [key, value] : t->entries) {
            if (key.empty() || key.size() > kMaxText) {
                read.warn("max_open_events: a key is not an event class name");
                continue;
            }
            if (const auto most = read.count(value, "max_open_events")) {
                rules.max_open_events[key] = *most;
            }
        }
    }
    if (const Table* t = read.table(root, "lists")) {
        for (const auto& [key, value] : t->entries) {
            if (key.empty() || key.size() > kMaxText) {
                read.warn("lists: a key is too long");
                continue;
            }
            if (const Array* items = read.array(value, "a list")) {
                std::vector<std::string> list;
                for (const Value& item : *items) {
                    if (auto entry = read.text(item, "a list entry"); entry && !entry->empty()) {
                        list.push_back(std::move(*entry));
                    }
                }
                rules.lists[key] = std::move(list);
            }
        }
    }
    if (const Table* t = read.table(root, "rotor_animations")) {
        auto& clips = rules.rotor_animations;
        const auto clip = [&](const char* key, std::string& name) {
            if (const auto* v = t->find(key)) {
                if (auto value = read.text(*v, key)) {
                    if (value->empty()) read.warn(std::string("Empty rotor animation ") + key);
                    else name = std::move(*value);
                }
            }
        };
        clip("start", clips.start);
        clip("loop", clips.loop);
        clip("stop", clips.stop);
        clip("idle", clips.idle);
    }
    if (const Table* t = read.table(root, "squad")) {
        read.string(*t, "engine", rules.squad.engine);
        read.string(*t, "ambulance", rules.squad.ambulance);
        read.string(*t, "helicopter", rules.squad.helicopter);
        read.string(*t, "firefighter", rules.squad.firefighter);
        read.string(*t, "paramedic", rules.squad.paramedic);
    }
    if (const Value* v = root.find("collapse")) {
        if (const Array* items = read.array(*v, "collapse")) {
            rules.collapses.clear();
            for (const Value& item : *items) {
                if (const auto* t = std::get_if<Table>(&item.data)) {
                    read.collapse(*t, rules);
                } else {
                    read.warn("a collapse is not a table");
                }
            }
        }
    }
    return warnings;
}

std::string_view built_in_compat_text() {
    return kBuiltInCompat;
}

const model::CompatRules& built_in_compat() {
    static const model::CompatRules rules = [] {
        model::CompatRules out;
        // Cannot fail: the tests read this text without a warning.
        static_cast<void>(apply_compat(kBuiltInCompat, out));
        return out;
    }();
    return rules;
}

} // namespace oe::codec::native
