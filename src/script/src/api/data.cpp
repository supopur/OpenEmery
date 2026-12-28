// OpenEmery OEData namespace (api/openemery/data.json): a typed key-value store for mod
// scripts, per game object, for the whole game and per player
// (docs/modding/openemery-api.md, docs/sim.md "Script data").
//
// Reads look at the store (sim::DataStore) directly; writes are commands, applied at once
// like every script change, so a script reads back what it wrote. A call on a null or
// deleted object, or for a number that is no player, does nothing.
//
// Strings: the getters of strings and keys return a copy held in a ring of kKeptStrings
// buffers, so the pointer stays valid through the next kKeptStrings - 1 such calls, whatever
// the script writes or removes meanwhile. A script that keeps a string longer copies it.
#include "api/bridge.hpp"

#include "host_hooks.hpp"
#include "legacy_api.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace oe::legacy_api {
namespace {

using Severity = oe::script::ScriptMessage::Severity;

constexpr std::size_t kKeptStrings = 64;
// Bad mods make keys without end; after this many messages the store stays silent.
constexpr std::size_t kMaxReported = 1024;

const char* keep(std::string_view text) {
    static std::array<std::string, kKeptStrings> kept;
    static std::size_t next = 0;
    std::string& slot = kept[next++ % kKeptStrings];
    slot.assign(text);
    return slot.c_str();
}

// Writes to the running script's messages, once for each text.
void report_once(Severity severity, const char* what, std::string_view key, std::string_view where = {}) {
    static const sim::Simulation* reported_for = nullptr;
    static std::unordered_set<std::string> reported;
    if (reported_for != bridge::simulation()) {
        reported_for = bridge::simulation();
        reported.clear();
    }
    if (reported.size() >= kMaxReported) {
        return;
    }
    std::string text = "OEData: '";
    text += key.substr(0, sim::kMaxDataKeyLength);
    text += '\'';
    if (!where.empty()) {
        text += " (";
        text += where;
        text += ')';
    }
    text += ": ";
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(severity, std::move(text));
    }
}

// Whose values a call is about; nothing when there is no such owner.
struct Target {
    const sim::DataStore* data = nullptr;
    sim::DataOwner owner;
    explicit operator bool() const { return data != nullptr; }
};

// Nothing for a null or deleted object, a missing key or no simulation.
Target on_object(const GameObject* object, const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key || !bridge::valid_ptr(object)) {
        return {};
    }
    const sim::ObjectId id = bridge::as_object(*object);
    if (!id) {
        return {};
    }
    return {&s->world().data(), sim::DataOwner::of(id)};
}

Target on_game(const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key) {
        return {};
    }
    return {&s->world().data(), sim::DataOwner::global()};
}

Target on_player(int player, const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key) {
        return {};
    }
    if (player < 1 || player > static_cast<int>(sim::kMaxPlayerId)) {
        report_once(Severity::Warning, "there is no such player (they are numbered from 1)", key);
        return {};
    }
    return {&s->world().data(), sim::DataOwner::player(sim::PlayerId{static_cast<std::uint32_t>(player)})};
}

// Says which store a message is about; objects are not told apart, to report a key once.
std::string where(const Target& t) {
    return t.owner.scope == sim::DataScope::Object ? std::string{} : sim::data_owner_text(t.owner);
}

// A read found no value of the wanted type.
void missed(const Target& t, const char* key) {
    if (t.data->has(t.owner, key)) {
        report_once(Severity::Warning, "has a value of another type, the default is returned", key, where(t));
    } else if (oe::script::detail::log_missing_data_keys()) {
        // Not an error: a script reads a key before it first writes it (a timer's handle, a
        // flag), so this is only for those who look (OE_VIEWER_VERBOSE).
        report_once(Severity::Log, "no such key, the default is returned", key, where(t));
    }
}

bool has_value(const Target& t, const char* key) {
    return t && t.data->has(t.owner, key);
}

bool remove_value(const Target& t, const char* key) {
    return has_value(t, key) && bridge::try_execute(sim::cmd::RemoveData{t.owner, key});
}

bool write(const Target& t, const char* key, sim::DataValue value) {
    if (!t) {
        return false;
    }
    if (const sim::DataStatus status = t.data->check_set(t.owner, key, value);
        status != sim::DataStatus::Ok) {
        report_once(Severity::Warning, sim::data_status_text(status), key, where(t));
        return false;
    }
    return bridge::try_execute(sim::cmd::SetData{t.owner, key, std::move(value)});
}

int read_int(const Target& t, const char* key, int def) {
    std::int32_t v = 0;
    if (t && t.data->get_int(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

float read_float(const Target& t, const char* key, float def) {
    float v = 0;
    if (t && t.data->get_float(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

bool read_bool(const Target& t, const char* key, bool def) {
    bool v = false;
    if (t && t.data->get_bool(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

const char* read_string(const Target& t, const char* key, const char* def) {
    if (t) {
        if (const std::string* v = t.data->get_string(t.owner, key)) {
            return keep(*v);
        }
        missed(t, key);
    }
    return keep(def ? def : "");
}

Vector read_vector(const Target& t, const char* key) {
    oe::Vec3 v;
    if (t && !t.data->get_vector(t.owner, key, v)) {
        missed(t, key);
    }
    return bridge::vec_to_legacy(v);
}

// A null object stores "none", which reads back as null.
bool write_object(const Target& t, const char* key, const GameObject* v) {
    const sim::ObjectId id = bridge::valid_ptr(v) ? bridge::as_object(*v) : sim::kNoObject;
    return write(t, key, sim::data_object(id));
}

// Null for none, a missing key or an object that is gone.
GameObject* read_object(const Target& t, const char* key) {
    sim::ObjectId id;
    if (t && !t.data->get_object(t.owner, key, id)) {
        missed(t, key);
    }
    sim::Simulation* s = bridge::simulation();
    return s && id && s->world().exists(id) ? bridge::borrow_game_object(id) : nullptr;
}

int add_to(const Target& t, const char* key, int delta) {
    if (!t) {
        return 0;
    }
    if (const sim::DataStatus status = t.data->check_add(t.owner, key); status != sim::DataStatus::Ok) {
        report_once(Severity::Warning, sim::data_status_text(status), key, where(t));
        return 0;
    }
    bridge::execute(sim::cmd::AddData{t.owner, key, delta});
    std::int32_t v = 0;
    t.data->get_int(t.owner, key, v);
    return v;
}

int count_keys(const Target& t, const char* prefix) {
    return t ? static_cast<int>(t.data->keys(t.owner, prefix).size()) : 0;
}

// The index-th key (sorted) of those count_keys counts; "" past the end.
const char* key_at(const Target& t, const char* prefix, int index) {
    if (t && index >= 0) {
        const auto keys = t.data->keys(t.owner, prefix);
        if (static_cast<std::size_t>(index) < keys.size()) {
            return keep(keys[static_cast<std::size_t>(index)]);
        }
    }
    return keep("");
}

const char* or_empty(const char* prefix) {
    return prefix ? prefix : "";
}

} // namespace

namespace OEData {

// --- On an object ---------------------------------------------------------------------

bool Has(GameObject* o, const char* key) {
    return has_value(on_object(o, key), key);
}
bool Remove(GameObject* o, const char* key) {
    return remove_value(on_object(o, key), key);
}
bool SetInt(GameObject* o, const char* key, int v) {
    return write(on_object(o, key), key, sim::data_int(v));
}
int GetInt(GameObject* o, const char* key, int def) {
    return read_int(on_object(o, key), key, def);
}
bool SetFloat(GameObject* o, const char* key, float v) {
    return write(on_object(o, key), key, sim::data_float(v));
}
float GetFloat(GameObject* o, const char* key, float def) {
    return read_float(on_object(o, key), key, def);
}
bool SetBool(GameObject* o, const char* key, bool v) {
    return write(on_object(o, key), key, sim::data_bool(v));
}
bool GetBool(GameObject* o, const char* key, bool def) {
    return read_bool(on_object(o, key), key, def);
}
bool SetString(GameObject* o, const char* key, const char* v) {
    return write(on_object(o, key), key, sim::data_string(v ? v : ""));
}
const char* GetString(GameObject* o, const char* key, const char* def) {
    return read_string(on_object(o, key), key, def);
}
bool SetVector(GameObject* o, const char* key, const Vector& v) {
    return write(on_object(o, key), key, sim::data_vector(bridge::vec_from_legacy(v)));
}
Vector GetVector(GameObject* o, const char* key) {
    return read_vector(on_object(o, key), key);
}
bool SetObject(GameObject* o, const char* key, GameObject* v) {
    return write_object(on_object(o, key), key, v);
}
GameObject* GetObject(GameObject* o, const char* key) {
    return read_object(on_object(o, key), key);
}
int AddInt(GameObject* o, const char* key, int delta) {
    return add_to(on_object(o, key), key, delta);
}
int GetKeys(GameObject* o, const char* prefix) {
    return count_keys(on_object(o, or_empty(prefix)), or_empty(prefix));
}
const char* GetKey(GameObject* o, const char* prefix, int index) {
    return key_at(on_object(o, or_empty(prefix)), or_empty(prefix), index);
}

// --- For the whole game ---------------------------------------------------------------

bool HasGlobalKey(const char* key) {
    return has_value(on_game(key), key);
}
bool RemoveGlobalKey(const char* key) {
    return remove_value(on_game(key), key);
}
bool SetGlobalInt(const char* key, int v) {
    return write(on_game(key), key, sim::data_int(v));
}
int GetGlobalInt(const char* key, int def) {
    return read_int(on_game(key), key, def);
}
bool SetGlobalFloat(const char* key, float v) {
    return write(on_game(key), key, sim::data_float(v));
}
float GetGlobalFloat(const char* key, float def) {
    return read_float(on_game(key), key, def);
}
bool SetGlobalBool(const char* key, bool v) {
    return write(on_game(key), key, sim::data_bool(v));
}
bool GetGlobalBool(const char* key, bool def) {
    return read_bool(on_game(key), key, def);
}
bool SetGlobalString(const char* key, const char* v) {
    return write(on_game(key), key, sim::data_string(v ? v : ""));
}
const char* GetGlobalString(const char* key, const char* def) {
    return read_string(on_game(key), key, def);
}
bool SetGlobalVector(const char* key, const Vector& v) {
    return write(on_game(key), key, sim::data_vector(bridge::vec_from_legacy(v)));
}
Vector GetGlobalVector(const char* key) {
    return read_vector(on_game(key), key);
}
bool SetGlobalObject(const char* key, GameObject* v) {
    return write_object(on_game(key), key, v);
}
GameObject* GetGlobalObject(const char* key) {
    return read_object(on_game(key), key);
}
int AddGlobalInt(const char* key, int delta) {
    return add_to(on_game(key), key, delta);
}
int GetGlobalKeys(const char* prefix) {
    return count_keys(on_game(or_empty(prefix)), or_empty(prefix));
}
const char* GetGlobalKey(const char* prefix, int index) {
    return key_at(on_game(or_empty(prefix)), or_empty(prefix), index);
}

// --- For one player -------------------------------------------------------------------

// The player the running script acts for: whoever's order or question it is answering, and
// the host for the game's own scripts (timers, missions, actions that run later).
int GetLocalPlayer() {
    const sim::Simulation* s = bridge::simulation();
    if (!s) {
        return 0;
    }
    const sim::PlayerId player = s->script_player() != sim::kNoPlayer ? s->script_player() : sim::kHostPlayer;
    return static_cast<int>(player.value);
}

bool HasPlayerKey(int player, const char* key) {
    return has_value(on_player(player, key), key);
}
bool RemovePlayerKey(int player, const char* key) {
    return remove_value(on_player(player, key), key);
}
bool SetPlayerInt(int player, const char* key, int v) {
    return write(on_player(player, key), key, sim::data_int(v));
}
int GetPlayerInt(int player, const char* key, int def) {
    return read_int(on_player(player, key), key, def);
}
bool SetPlayerFloat(int player, const char* key, float v) {
    return write(on_player(player, key), key, sim::data_float(v));
}
float GetPlayerFloat(int player, const char* key, float def) {
    return read_float(on_player(player, key), key, def);
}
bool SetPlayerBool(int player, const char* key, bool v) {
    return write(on_player(player, key), key, sim::data_bool(v));
}
bool GetPlayerBool(int player, const char* key, bool def) {
    return read_bool(on_player(player, key), key, def);
}
bool SetPlayerString(int player, const char* key, const char* v) {
    return write(on_player(player, key), key, sim::data_string(v ? v : ""));
}
const char* GetPlayerString(int player, const char* key, const char* def) {
    return read_string(on_player(player, key), key, def);
}
bool SetPlayerVector(int player, const char* key, const Vector& v) {
    return write(on_player(player, key), key, sim::data_vector(bridge::vec_from_legacy(v)));
}
Vector GetPlayerVector(int player, const char* key) {
    return read_vector(on_player(player, key), key);
}
bool SetPlayerObject(int player, const char* key, GameObject* v) {
    return write_object(on_player(player, key), key, v);
}
GameObject* GetPlayerObject(int player, const char* key) {
    return read_object(on_player(player, key), key);
}
int AddPlayerInt(int player, const char* key, int delta) {
    return add_to(on_player(player, key), key, delta);
}
int GetPlayerKeys(int player, const char* prefix) {
    return count_keys(on_player(player, or_empty(prefix)), or_empty(prefix));
}
const char* GetPlayerKey(int player, const char* prefix, int index) {
    return key_at(on_player(player, or_empty(prefix)), or_empty(prefix), index);
}

// --- Every scope ----------------------------------------------------------------------

bool SetPrivate(const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key) {
        return false;
    }
    if (s->world().data().is_private(key)) {
        return true;
    }
    bridge::execute(sim::cmd::SetDataPrivate{key});
    if (!s->world().data().is_private(key)) {
        report_once(Severity::Warning, "cannot be made private (bad key, or too many keys)", key);
        return false;
    }
    return true;
}

} // namespace OEData
} // namespace oe::legacy_api
