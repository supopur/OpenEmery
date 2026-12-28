// OpenEmery OEProfile namespace (api/openemery/profile.json): values a mod keeps between games
// (docs/modding/openemery-api.md, docs/sim.md "Economy and profile"). The simulation holds them;
// the server reads and writes the files.
//
// Which mod: the folder the running script's file came from; a script that is no file of the
// mounted folders uses the key's part before the first dot.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace oe::legacy_api::OEProfile {
namespace {

std::string mod_of(std::string_view key) {
    std::string mod = oe::script::detail::script_mod(oe::script::detail::current_script());
    if (mod.empty()) {
        mod = key.substr(0, key.find('.'));
    }
    return sim::profile_mod_id(mod);
}

bool read(const char* key, sim::DataType type, sim::DataValue& out) {
    const sim::Simulation* s = bridge::simulation();
    return s && key && s->world().data().get(s->profile_owner(mod_of(key)), key, out) && out.type == type;
}

bool write(const char* key, sim::DataValue value) {
    return bridge::simulation() && key &&
           bridge::try_execute(sim::cmd::SetProfileData{mod_of(key), key, std::move(value)});
}

// A string stays valid through the next calls, whatever the script writes meanwhile.
const char* keep(std::string_view text) {
    static std::array<std::string, 64> kept;
    static std::size_t next = 0;
    std::string& slot = kept[next++ % kept.size()];
    slot.assign(text);
    return slot.c_str();
}

} // namespace

bool Has(const char* key) {
    const sim::Simulation* s = bridge::simulation();
    return s && key && s->world().data().has(s->profile_owner(mod_of(key)), key);
}

bool Remove(const char* key) {
    return Has(key) && bridge::try_execute(sim::cmd::RemoveProfileData{mod_of(key), key});
}

bool SetInt(const char* key, int value) {
    return write(key, sim::data_int(value));
}

int GetInt(const char* key, int def) {
    sim::DataValue v;
    return read(key, sim::DataType::Int, v) ? v.integer : def;
}

bool SetFloat(const char* key, float value) {
    return write(key, sim::data_float(value));
}

float GetFloat(const char* key, float def) {
    sim::DataValue v;
    return read(key, sim::DataType::Float, v) ? v.number : def;
}

bool SetBool(const char* key, bool value) {
    return write(key, sim::data_bool(value));
}

bool GetBool(const char* key, bool def) {
    sim::DataValue v;
    return read(key, sim::DataType::Bool, v) ? v.integer != 0 : def;
}

bool SetString(const char* key, const char* value) {
    return value && write(key, sim::data_string(value));
}

const char* GetString(const char* key, const char* def) {
    sim::DataValue v;
    if (read(key, sim::DataType::String, v)) {
        return keep(v.text);
    }
    return keep(def ? def : "");
}

} // namespace oe::legacy_api::OEProfile
