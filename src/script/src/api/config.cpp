// OpenEmery OEConfig namespace (api/openemery/config.json): the settings mods declare
// (docs/modding/openemery-api.md, docs/sim.md "Mod settings"). Scripts only read them; players
// change them on the options page before a game starts.
#include "api/bridge.hpp"

#include "config_rows.hpp"
#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"

#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

constexpr std::size_t kMaxReported = 256;

// The setting, or null with one warning for each unknown key.
const model::ConfigSetting* setting(const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key) {
        return nullptr;
    }
    const model::ConfigSetting* found = s->world().config().find(key);
    if (!found) {
        static const sim::Simulation* reported_for = nullptr;
        static std::unordered_set<std::string> reported;
        if (reported_for != s) {
            reported_for = s;
            reported.clear();
        }
        const std::string name = std::string(key).substr(0, model::kMaxConfigKey);
        if (reported.size() < kMaxReported && reported.insert(name).second) {
            oe::script::detail::script_output(Severity::Warning,
                                              "OEConfig: '" + name + "': no mod declares this setting");
        }
    }
    return found;
}

bool numeric(const model::ConfigSetting& s) {
    return s.type != model::ConfigType::String;
}

} // namespace

namespace OEConfig {

bool Has(const char* key) {
    sim::Simulation* s = bridge::simulation();
    return s && key && s->world().config().find(key) != nullptr;
}

bool GetBool(const char* key, bool def) {
    const model::ConfigSetting* s = setting(key);
    if (!s || !numeric(*s)) {
        return def;
    }
    return s->type == model::ConfigType::Float ? s->value.number != 0.0f : s->value.integer != 0;
}

int GetInt(const char* key, int def) {
    const model::ConfigSetting* s = setting(key);
    if (!s || !numeric(*s)) {
        return def;
    }
    if (s->type != model::ConfigType::Float) {
        return s->value.integer;
    }
    return s->value.number >= -2.0e9f && s->value.number <= 2.0e9f ? static_cast<int>(s->value.number) : def;
}

float GetFloat(const char* key, float def) {
    const model::ConfigSetting* s = setting(key);
    if (!s || !numeric(*s)) {
        return def;
    }
    return s->type == model::ConfigType::Float ? s->value.number : static_cast<float>(s->value.integer);
}

const char* GetString(const char* key, const char* def) {
    const model::ConfigSetting* s = setting(key);
    if (s && s->type == model::ConfigType::String) {
        return bridge::intern_name(s->value.text);
    }
    if (s && s->type == model::ConfigType::Choice && s->value.integer >= 0 &&
        static_cast<std::size_t>(s->value.integer) < s->choices.size()) {
        return bridge::intern_name(s->choices[static_cast<std::size_t>(s->value.integer)]);
    }
    // The default is the caller's; interned so that it lives as long as the other results.
    return bridge::intern_name(def ? std::string_view(def) : std::string_view());
}

} // namespace OEConfig
} // namespace oe::legacy_api

namespace oe::script::detail {

ConfigRows::ConfigRows(const vfs::Vfs& vfs) : files(vfs) {
    for (const auto& layer : vfs.read_layers("Config/oetables.toml")) {
        const auto warn = [&](const std::string& reason) {
            script_output(ScriptMessage::Severity::Warning, layer.folder + "/Config/oetables.toml: " + reason);
        };
        if (!layer.data || layer.data->size() > 1024 * 1024) {
            warn("unreadable or larger than 1 MiB");
            continue;
        }
        auto parsed = codec::native::parse_toml(
            {reinterpret_cast<const char*>(layer.data->data()), layer.data->size()});
        if (!parsed) {
            warn(parsed.error().message);
            continue;
        }
        for (auto& [name, value] : parsed->entries) {
            auto* array = std::get_if<codec::native::Array>(&value.data);
            if (!array || name.empty()) {
                warn(name + " must be an array of tables");
                continue;
            }
            auto& rows = tables[name];
            for (auto& entry : *array) {
                auto* row = std::get_if<codec::native::Table>(&entry.data);
                const auto id = row ? row->get_string("id") : "";
                if (id.empty() || id.find('\0') != std::string::npos) {
                    warn(name + " row needs a string id");
                    continue;
                }
                auto [it, added] = rows.index.try_emplace(id, static_cast<int>(rows.data.size()));
                if (added) rows.data.push_back(std::move(*row));
                else rows.data[static_cast<std::size_t>(it->second)] = std::move(*row);
            }
        }
    }
}

const ConfigRows::Rows* ConfigRows::lookup(const char* name) const {
    auto it = tables.find(name ? name : "");
    return it == tables.end() ? nullptr : &it->second;
}

} // namespace oe::script::detail

namespace oe::legacy_api::OEConfig {

int RowCount(const char* table) {
    const auto* rows = script::detail::config_rows().lookup(table);
    return rows ? static_cast<int>(rows->data.size()) : 0;
}

int FindRow(const char* table, const char* id) {
    const auto* rows = script::detail::config_rows().lookup(table);
    if (!rows || !id) return -1;
    auto it = rows->index.find(id);
    return it == rows->index.end() ? -1 : it->second;
}

template <typename T>
static const T* field(const char* table, int row, const char* key) {
    const auto* rows = script::detail::config_rows().lookup(table);
    if (!rows || !key || row < 0 || static_cast<std::size_t>(row) >= rows->data.size()) return nullptr;
    const auto* value = rows->data[static_cast<std::size_t>(row)].find(key);
    return value ? std::get_if<T>(&value->data) : nullptr;
}

int RowInt(const char* table, int row, const char* key, int fallback) {
    const auto* v = field<std::int64_t>(table, row, key);
    return v && std::in_range<int>(*v) ? static_cast<int>(*v) : fallback;
}

float RowFloat(const char* table, int row, const char* key, float fallback) {
    const auto* v = field<double>(table, row, key);
    if (v && std::abs(*v) <= std::numeric_limits<float>::max()) return static_cast<float>(*v);
    const auto* i = field<std::int64_t>(table, row, key);
    return i ? static_cast<float>(*i) : fallback;
}

bool RowBool(const char* table, int row, const char* key, bool fallback) {
    const auto* v = field<bool>(table, row, key);
    return v ? *v : fallback;
}

const char* RowString(const char* table, int row, const char* key, const char* fallback) {
    const auto* v = field<std::string>(table, row, key);
    return v ? v->c_str() : bridge::intern_name(fallback ? fallback : "");
}

} // namespace oe::legacy_api::OEConfig
