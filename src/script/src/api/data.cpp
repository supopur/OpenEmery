// OpenEmery OEData namespace (api/openemery/data.json): a typed key-value store per game
// object for mod scripts (docs/modding/openemery-api.md, docs/sim.md "Script data").
//
// Reads look at the store (sim::DataStore) directly; writes are commands, applied at once
// like every script change, so a script reads back what it wrote. A call on a null or
// deleted object does nothing.
//
// Strings: GetString and GetKey return a copy held in a ring of kKeptStrings buffers, so the
// pointer stays valid through the next kKeptStrings - 1 calls of these two, whatever the
// script writes or removes meanwhile. A script that keeps a string longer copies it.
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

// Writes to the running script's messages, once for each `what` and key.
void report_once(Severity severity, const char* what, std::string_view key) {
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
    text += "': ";
    text += what;
    if (reported.insert(text).second) {
        oe::script::detail::script_output(severity, std::move(text));
    }
}

struct Target {
    const sim::DataStore* data = nullptr;
    sim::DataOwner owner;
    explicit operator bool() const { return data != nullptr; }
};

// Nothing for a null or deleted object, a missing key or no simulation.
Target target_of(const GameObject* object, const char* key) {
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

// A read found no value of the wanted type.
void missed(const Target& t, const char* key) {
    if (t.data->has(t.owner, key)) {
        report_once(Severity::Warning, "has a value of another type, the default is returned", key);
    } else {
        report_once(Severity::Log, "no such key, the default is returned", key);
    }
}

void write(const GameObject* object, const char* key, sim::DataValue value) {
    const Target t = target_of(object, key);
    if (!t) {
        return;
    }
    if (const sim::DataStatus status = t.data->check_set(t.owner, key, value);
        status != sim::DataStatus::Ok) {
        report_once(Severity::Warning, sim::data_status_text(status), key);
        return;
    }
    bridge::execute(sim::cmd::SetData{t.owner, key, std::move(value)});
}

} // namespace

namespace OEData {

bool Has(GameObject* o, const char* key) {
    const Target t = target_of(o, key);
    return t && t.data->has(t.owner, key);
}

void Remove(GameObject* o, const char* key) {
    const Target t = target_of(o, key);
    if (t && t.data->has(t.owner, key)) {
        bridge::execute(sim::cmd::RemoveData{t.owner, key});
    }
}

void SetInt(GameObject* o, const char* key, int v) {
    write(o, key, sim::data_int(v));
}

int GetInt(GameObject* o, const char* key, int def) {
    const Target t = target_of(o, key);
    std::int32_t v = 0;
    if (t && t.data->get_int(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

void SetFloat(GameObject* o, const char* key, float v) {
    write(o, key, sim::data_float(v));
}

float GetFloat(GameObject* o, const char* key, float def) {
    const Target t = target_of(o, key);
    float v = 0;
    if (t && t.data->get_float(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

void SetBool(GameObject* o, const char* key, bool v) {
    write(o, key, sim::data_bool(v));
}

bool GetBool(GameObject* o, const char* key, bool def) {
    const Target t = target_of(o, key);
    bool v = false;
    if (t && t.data->get_bool(t.owner, key, v)) {
        return v;
    }
    if (t) {
        missed(t, key);
    }
    return def;
}

void SetString(GameObject* o, const char* key, const char* v) {
    write(o, key, sim::data_string(v ? v : ""));
}

const char* GetString(GameObject* o, const char* key, const char* def) {
    const Target t = target_of(o, key);
    if (t) {
        if (const std::string* v = t.data->get_string(t.owner, key)) {
            return keep(*v);
        }
        missed(t, key);
    }
    return keep(def ? def : "");
}

void SetVector(GameObject* o, const char* key, const Vector& v) {
    write(o, key, sim::data_vector(bridge::vec_from_legacy(v)));
}

Vector GetVector(GameObject* o, const char* key) {
    const Target t = target_of(o, key);
    oe::Vec3 v;
    if (t && !t.data->get_vector(t.owner, key, v)) {
        missed(t, key);
    }
    return bridge::vec_to_legacy(v);
}

// A null object stores "none", which reads back as null.
void SetObject(GameObject* o, const char* key, GameObject* v) {
    const sim::ObjectId id = bridge::valid_ptr(v) ? bridge::as_object(*v) : sim::kNoObject;
    write(o, key, sim::data_object(id));
}

// Null for none, a missing key or an object that is gone.
GameObject* GetObject(GameObject* o, const char* key) {
    const Target t = target_of(o, key);
    sim::ObjectId id;
    if (t && !t.data->get_object(t.owner, key, id)) {
        missed(t, key);
    }
    sim::Simulation* s = bridge::simulation();
    return s && id && s->world().exists(id) ? bridge::borrow_game_object(id) : nullptr;
}

int AddInt(GameObject* o, const char* key, int delta) {
    const Target t = target_of(o, key);
    if (!t) {
        return 0;
    }
    if (const sim::DataStatus status = t.data->check_add(t.owner, key); status != sim::DataStatus::Ok) {
        report_once(Severity::Warning, sim::data_status_text(status), key);
        return 0;
    }
    bridge::execute(sim::cmd::AddData{t.owner, key, delta});
    std::int32_t v = 0;
    t.data->get_int(t.owner, key, v);
    return v;
}

int GetKeys(GameObject* o, const char* prefix) {
    const char* start = prefix ? prefix : "";
    const Target t = target_of(o, start);
    return t ? static_cast<int>(t.data->keys(t.owner, start).size()) : 0;
}

// The index-th key (sorted) of those GetKeys counts; "" past the end.
const char* GetKey(GameObject* o, const char* prefix, int index) {
    const char* start = prefix ? prefix : "";
    const Target t = target_of(o, start);
    if (t && index >= 0) {
        const auto keys = t.data->keys(t.owner, start);
        if (static_cast<std::size_t>(index) < keys.size()) {
            return keep(keys[static_cast<std::size_t>(index)]);
        }
    }
    return keep("");
}

void SetPrivate(const char* key) {
    sim::Simulation* s = bridge::simulation();
    if (!s || !key || s->world().data().is_private(key)) {
        return;
    }
    bridge::execute(sim::cmd::SetDataPrivate{key});
    if (!s->world().data().is_private(key)) {
        report_once(Severity::Warning, "cannot be made private (bad key, or too many keys)", key);
    }
}

} // namespace OEData
} // namespace oe::legacy_api
