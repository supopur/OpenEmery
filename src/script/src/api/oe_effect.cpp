// OpenEmery OEEffect namespace (api/openemery/effect.json): smoke, steam, dust, sparks, flames and
// lights a script places in the world (docs/modding/openemery-api.md). Looks only. A NULL or
// removed object, an unknown kind or effect, or values the simulation refuses give 0 or false.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <cstdint>
#include <optional>

namespace oe::legacy_api::OEEffect {
namespace {

// The object of a script's pointer; nothing for NULL or a removed one.
sim::ObjectId object_of(const GameObject* object) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || !object || !bridge::valid_ptr(object)) {
        return {};
    }
    return bridge::as_object(*object);
}

int place(sim::cmd::PlaceEffect command) {
    if (!bridge::simulation() || !bridge::try_execute(command)) {
        return 0;
    }
    return static_cast<int>(bridge::simulation()->last_effect());
}

// Particles; Kind's values are model::PlacedKind's, without the light.
int particles(int kind, sim::ObjectId object, const Vector& at, float seconds, float size, float strength) {
    if (kind < SMOKE || kind > FLAMES) {
        return 0;
    }
    sim::cmd::PlaceEffect c;
    c.kind = static_cast<std::uint8_t>(kind);
    c.object = object;
    c.position = bridge::vec_from_legacy(at);
    c.size = size;
    c.strength = strength;
    c.seconds = seconds;
    return place(c);
}

int light(sim::ObjectId object, const Vector& at, float r, float g, float b, float radius, float seconds) {
    sim::cmd::PlaceEffect c;
    c.kind = static_cast<std::uint8_t>(model::PlacedKind::Light);
    c.object = object;
    c.position = bridge::vec_from_legacy(at);
    c.color = {r, g, b};
    c.tinted = true;
    c.size = radius;
    c.seconds = seconds;
    return place(c);
}

const sim::ScriptEffect* find(int effect) {
    const sim::Simulation* s = bridge::simulation();
    return s && effect > 0 ? s->effect(static_cast<std::uint32_t>(effect)) : nullptr;
}

bool change(int effect, std::uint8_t what, oe::Vec3 value) {
    return find(effect) &&
           bridge::try_execute(sim::cmd::ChangeEffect{static_cast<std::uint32_t>(effect), what, value});
}

} // namespace

int Play(int kind, const Vector& position, float seconds, float size, float strength) {
    return particles(kind, {}, position, seconds, size, strength);
}

int Attach(int kind, GameObject* object, const Vector& offset, float seconds, float size, float strength) {
    const sim::ObjectId id = object_of(object);
    return id ? particles(kind, id, offset, seconds, size, strength) : 0;
}

int Light(const Vector& position, float r, float g, float b, float radius, float seconds) {
    return light({}, position, r, g, b, radius, seconds);
}

int AttachLight(GameObject* object, const Vector& offset, float r, float g, float b, float radius,
                float seconds) {
    const sim::ObjectId id = object_of(object);
    return id ? light(id, offset, r, g, b, radius, seconds) : 0;
}

bool SetPosition(int effect, const Vector& position) {
    return change(effect, 0, bridge::vec_from_legacy(position));
}

bool SetStrength(int effect, float strength) {
    return change(effect, 1, {strength, 0, 0});
}

bool SetColor(int effect, float r, float g, float b) {
    return change(effect, 2, {r, g, b});
}

bool Stop(int effect) {
    return find(effect) && bridge::try_execute(sim::cmd::StopEffect{static_cast<std::uint32_t>(effect), {}});
}

void StopAll(GameObject* object) {
    if (const sim::ObjectId id = object_of(object)) {
        bridge::execute(sim::cmd::StopEffect{0, id});
    }
}

bool IsPlaying(int effect) {
    return find(effect) != nullptr;
}

Vector GetPosition(int effect) {
    const sim::ScriptEffect* e = find(effect);
    return e ? bridge::vec_to_legacy(bridge::simulation()->effect_position(*e)) : Vector(0.0f, 0.0f, 0.0f);
}

float GetStrength(int effect) {
    const sim::ScriptEffect* e = find(effect);
    return e ? e->strength : 0.0f;
}

Vector GetColor(int effect) {
    const sim::ScriptEffect* e = find(effect);
    return e ? bridge::vec_to_legacy(e->color) : Vector(0.0f, 0.0f, 0.0f);
}

} // namespace oe::legacy_api::OEEffect
