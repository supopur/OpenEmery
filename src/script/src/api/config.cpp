// OpenEmery OEConfig namespace (api/openemery/config.json): the settings mods declare
// (docs/modding/openemery-api.md, docs/sim.md "Mod settings"). Scripts only read them; players
// change them on the options page before a game starts.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/script/legacy_dispatch.hpp"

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
