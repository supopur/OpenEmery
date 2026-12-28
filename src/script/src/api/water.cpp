#include "api/bridge.hpp"
#include "legacy_api.hpp"
#include "oe/sim/simulation.hpp"
#include <algorithm>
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
bool Configure(GameObject* v, float litres, float foam, float flow, float pressure) {
    const auto vid = id(v);
    auto* s = bridge::simulation();
    const auto* u = vid && s ? s->unit(vid) : nullptr;
    if (!u || tank(v))
        return false;
    auto c = order(Op::Configure, v);
    c.capacity = litres;
    c.foam = foam;
    c.flow = flow;
    c.pressure = pressure;
    if (!bridge::try_execute(c) || !tank(v))
        return false;
    for (const auto& child : u->children) {
        if (child.hose_size < 1 || child.hose_size > 3 || child.water_direction < 0 ||
            child.water_direction > 2)
            continue;
        c.operation = Op::AddPort;
        c.name = child.name;
        c.size = static_cast<sim::HoseSize>(child.hose_size);
        c.direction = static_cast<sim::PortDirection>(child.water_direction);
        c.position = child.position;
        bridge::execute(c); // a port the engine refuses does not undo the tank
    }
    return true;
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
bool SetValve(GameObject* v, int i, bool open) {
    auto c = order(Op::Valve, v);
    c.port = i;
    c.open = open;
    return bridge::try_execute(c);
}
bool Operate(GameObject* person, GameObject* v, int marker, const char* animation) {
    if (!id(v) || marker < 0 || marker >= OEMarkers::Count(v))
        return false;
    auto position = OEMarkers::Position(v, marker);
    auto forward = OEMarkers::Forward(v, marker);
    auto c = order(Op::Operate, v, person);
    c.position = bridge::vec_from_legacy(position);
    c.heading = std::atan2(forward.y, forward.x);
    c.name = animation ? animation : "";
    return bridge::try_execute(c);
}
bool HasOutlet(GameObject* p, GameObject* v, const char* size) {
    auto* s = bridge::simulation();
    return s && s->water_outlet(id(v), id(p), size_of(size)) >= 0;
}
bool Connect(GameObject* p, GameObject* v, const char* size, float length, float flow, int color,
             float seconds) {
    auto c = order(Op::Connect, v, p);
    c.size = size_of(size);
    const auto* sim = bridge::simulation();
    if (!sim)
        return false;
    c.port = sim->water_outlet(c.vehicle, c.person, c.size);
    c.length = length;
    c.flow = flow;
    c.color = static_cast<unsigned>(color);
    c.seconds = seconds;
    return bridge::try_execute(c);
}
bool Connected(GameObject* p) {
    return line(p) != nullptr;
}
bool Disconnect(GameObject* p) {
    auto* h = line(p);
    if (!h)
        return false;
    auto c = order(Op::Disconnect, nullptr, p);
    c.vehicle = h->source;
    c.port = h->connector;
    c.seconds = h->coupling_seconds;
    return bridge::try_execute(c);
}
bool SetNozzle(GameObject* p, float pressure, float spread, bool automatic) {
    auto* h = line(p);
    if (!h || !std::isfinite(pressure) || !std::isfinite(spread))
        return false;
    auto c = order(Op::Nozzle, nullptr, p);
    c.vehicle = h->source;
    c.pressure = pressure;
    c.spread = spread;
    c.automatic = automatic;
    return bridge::try_execute(c);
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
bool Refill(GameObject* v) {
    return bridge::try_execute(order(Op::Refill, v));
}

bool Supply(GameObject* v, float capacity, float foam, float rating, float bar, int type) {
    auto c = order(Op::Supply, v);
    c.capacity = capacity;
    c.foam = foam;
    c.flow = rating;
    c.pressure = bar;
    c.port = type;
    return bridge::try_execute(c);
}
bool RunPump(GameObject* v, GameObject* attendant, bool enabled, float feed) {
    auto c = order(Op::RunPump, v, attendant);
    if (enabled && attendant && !c.person) return false;
    c.open = enabled;
    c.flow = feed;
    return bridge::try_execute(c);
}
bool SetLevels(GameObject* v, float water, float foam) {
    auto c = order(Op::SetLevels, v);
    c.capacity = water;
    c.foam = foam;
    return bridge::try_execute(c);
}
static const sim::SupplyNode* node(GameObject* v) {
    auto* s = bridge::simulation();
    if (!s)
        return nullptr;
    auto& nodes = s->water_network().nodes;
    auto i = nodes.find(id(v));
    return i == nodes.end() ? nullptr : &i->second;
}
bool Feed(GameObject* v, GameObject* receiver, float flow) {
    auto c = order(Op::Feed, v, receiver);
    c.flow = flow;
    const auto* sim = bridge::simulation();
    if (!sim) return false;
    const auto before = sim->water_network().feed_revision;
    bridge::execute(c);
    return before != sim->water_network().feed_revision;
}
bool Stream(GameObject* v, GameObject* outlet, int type, float flow, float mixture, bool classB) {
    auto c = order(Op::Stream, v, outlet);
    c.port = type;
    c.flow = flow;
    c.foam = mixture;
    c.open = classB;
    if (!c.person) // no outlet: a stream of nobody
        return false;
    return bridge::try_execute(c);
}
bool Unlink(GameObject* v, GameObject* other) {
    return bridge::try_execute(order(Op::Unlink, v, other));
}
bool RemoveSupply(GameObject* v) {
    return bridge::try_execute(order(Op::RemoveSupply, v));
}
float Foam(GameObject* v) {
    return tank(v) ? tank(v)->foam : 0;
}
float Intake(GameObject* v) {
    auto* n = node(v);
    return n ? n->intake : 0;
}
bool Charged(GameObject* v) {
    auto* n = node(v);
    return n && n->charged;
}
bool HasTank(GameObject* v) {
    return tank(v) != nullptr;
}
bool HasPort(GameObject* v, const char* name) {
    const auto* t = tank(v);
    return t && name && std::ranges::any_of(t->ports, [&](const sim::WaterPort& p) { return p.name == name; });
}
bool HasSupply(GameObject* v) {
    return node(v) != nullptr;
}
// A feed or a stream runs between the two, either way round (what Unlink removes).
bool IsLinked(GameObject* a, GameObject* b) {
    const auto* s = bridge::simulation();
    const auto first = id(a), second = id(b);
    if (!s || !first || !second)
        return false;
    const auto& net = s->water_network();
    auto runs = [&](sim::ObjectId from, sim::ObjectId to) {
        if (const auto it = net.streams.find(to); it != net.streams.end() && it->second.source == from)
            return true;
        const auto n = net.nodes.find(to);
        return n != net.nodes.end() &&
               std::ranges::any_of(n->second.inputs, [&](const sim::FeedLine& f) { return f.source == from; });
    };
    return runs(first, second) || runs(second, first);
}

} // namespace oe::legacy_api::OEWater
