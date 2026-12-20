#include "api/bridge.hpp"
#include "host_hooks.hpp"
#include "legacy_api.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/sim/simulation.hpp"
#include <cmath>

namespace oe::legacy_api::OEWater {
namespace {
using Op = sim::WaterOperation;
using Order = sim::cmd::WaterOrder;
sim::ObjectId id(GameObject* obj) {
    return obj && bridge::valid_ptr(obj) && obj->IsValid() ? bridge::as_object(*obj) : sim::kNoObject;
}
Order order(Op op, GameObject* vehicle, GameObject* person = nullptr) {
    Order c;
    c.operation = op;
    c.vehicle = id(vehicle);
    c.person = id(person);
    auto* s = bridge::simulation();
    c.player = s && s->script_player() != sim::kNoPlayer ? s->script_player() : sim::kSystemPlayer;
    return c;
}
const sim::WaterTank* tank(GameObject* vehicle) {
    auto* s = bridge::simulation();
    return s ? s->water_tank(id(vehicle)) : nullptr;
}
const sim::WaterPort* port(GameObject* vehicle, int index) {
    auto* t = tank(vehicle);
    return t && index >= 0 && static_cast<size_t>(index) < t->ports.size() ? &t->ports[index] : nullptr;
}
sim::HoseSize size_of(const char* type) {
    const std::string_view name = type ? type : "";
    if (name == "B")
        return sim::HoseSize::B;
    if (name == "C")
        return sim::HoseSize::C;
    if (name == "D")
        return sim::HoseSize::D;
    return sim::HoseSize::None;
}
const sim::Hose* line(GameObject* person) {
    auto* s = bridge::simulation();
    auto* h = s ? s->hose_of(id(person)) : nullptr;
    return h && h->size != sim::HoseSize::None ? h : nullptr;
}
} // namespace
void Configure(GameObject* v, float litres, float foam, float flow, float pressure) {
    if (!id(v) || tank(v))
        return;
    const codec::legacy::FileReader read = [](std::string_view p) {
        return script::detail::read_game_file(p);
    };
    auto doc = codec::legacy::read_prototype_tree(read, v->GetPrototypeFileName());
    auto* root = doc ? doc->root.child("Prototype") : nullptr;
    if (!root)
        return;
    auto c = order(Op::Configure, v);
    c.capacity = litres;
    c.foam = foam;
    c.flow = flow;
    c.pressure = pressure;
    bridge::execute(c);
    if (!tank(v))
        return;
    for (auto& group : root->children)
        for (auto& part : group.children) {
            if (part.name != "Child")
                continue;
            int size = part.get_int("HoseSize").value_or(0);
            int direction = part.get_int("WaterDirection").value_or(-1);
            if (size < 1 || size > 3 || direction < 0 || direction > 2)
                continue;
            c.operation = Op::AddPort;
            c.name = part.get_string("Name").value_or("");
            c.size = static_cast<sim::HoseSize>(size);
            c.direction = static_cast<sim::PortDirection>(direction);
            c.position = {part.get_float("PosX").value_or(0), part.get_float("PosY").value_or(0),
                          part.get_float("PosZ").value_or(0)};
            bridge::execute(c);
        }
}
float Litres(GameObject* v) {
    return tank(v) ? tank(v)->litres : 0;
}
float Capacity(GameObject* v) {
    return tank(v) ? tank(v)->capacity : 0;
}
float Flow(GameObject* v) {
    return tank(v) ? tank(v)->flow : 0;
}
bool Pumping(GameObject* v) {
    return tank(v) && tank(v)->attendant;
}
int PortCount(GameObject* v) {
    return tank(v) ? static_cast<int>(tank(v)->ports.size()) : 0;
}
const char* PortName(GameObject* v, int i) {
    return port(v, i) ? port(v, i)->name.c_str() : "";
}
const char* PortSize(GameObject* v, int i) {
    auto* p = port(v, i);
    if (!p)
        return "";
    return p->size == sim::HoseSize::B ? "B" : p->size == sim::HoseSize::C ? "C" : "D";
}
bool IsOpen(GameObject* v, int i) {
    return port(v, i) && port(v, i)->open;
}
float PortFlow(GameObject* v, int i) {
    return port(v, i) ? port(v, i)->flow : 0;
}
float PortPressure(GameObject* v, int i) {
    return port(v, i) ? port(v, i)->pressure : 0;
}
void SetValve(GameObject* v, int i, bool open) {
    auto c = order(Op::Valve, v);
    c.port = i;
    c.open = open;
    bridge::execute(c);
}
void Operate(GameObject* person, GameObject* v, int marker, const char* animation) {
    if (!id(v) || marker < 0 || marker >= OEMarkers::Count(v))
        return;
    auto position = OEMarkers::Position(v, marker);
    auto forward = OEMarkers::Forward(v, marker);
    auto c = order(Op::Operate, v, person);
    c.position = bridge::vec_from_legacy(position);
    c.heading = std::atan2(forward.y, forward.x);
    c.name = animation ? animation : "";
    bridge::execute(c);
}
bool HasOutlet(GameObject* p, GameObject* v, const char* size) {
    auto* s = bridge::simulation();
    return s && s->water_outlet(id(v), id(p), size_of(size)) >= 0;
}
void Connect(GameObject* p, GameObject* v, const char* size, float length, float flow, int color,
             float seconds) {
    auto c = order(Op::Connect, v, p);
    c.size = size_of(size);
    c.port = bridge::simulation()->water_outlet(c.vehicle, c.person, c.size);
    c.length = length;
    c.flow = flow;
    c.color = static_cast<unsigned>(color);
    c.seconds = seconds;
    bridge::execute(c);
}
bool Connected(GameObject* p) {
    return line(p) != nullptr;
}
void Disconnect(GameObject* p) {
    auto* h = line(p);
    if (!h)
        return;
    auto c = order(Op::Disconnect, nullptr, p);
    c.vehicle = h->source;
    c.port = h->connector;
    c.seconds = h->coupling_seconds;
    bridge::execute(c);
}
void SetNozzle(GameObject* p, float pressure, float spread, bool automatic) {
    auto* h = line(p);
    if (!h)
        return;
    auto c = order(Op::Nozzle, nullptr, p);
    c.vehicle = h->source;
    c.pressure = pressure;
    c.spread = spread;
    c.automatic = automatic;
    bridge::execute(c);
}
float NozzlePressure(GameObject* p) {
    const auto* h = line(p);
    return h ? h->nozzle.bar : 0;
}
float NozzleSpread(GameObject* p) {
    const auto* h = line(p);
    return h ? h->nozzle.spread : 0;
}
bool AutomaticNozzle(GameObject* p) {
    const auto* h = line(p);
    return h && h->nozzle.automatic;
}
void Refill(GameObject* v) {
    bridge::execute(order(Op::Refill, v));
}
} // namespace oe::legacy_api::OEWater
