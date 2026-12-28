// OpenEmery OETraffic namespace (api/openemery/traffic.json): traffic as a whole, road
// closures, routes and junction lights (docs/modding/openemery-api.md, docs/sim.md "Closures
// and signals"). Reads ask the simulation; every change is a command. A bad number, point or
// object gives false, 0, -1 or a zero vector as documented.
#include "api/vehicle_ref.hpp"

#include "legacy_api.hpp"

#include <cmath>
#include <cstddef>
#include <vector>

namespace oe::legacy_api::OETraffic {
namespace {

// The last route FindRoute found; scripts run on the simulation's thread only.
struct FoundRoute {
    const sim::Simulation* sim = nullptr;
    std::vector<oe::Vec3> points;
};

FoundRoute& found() {
    static FoundRoute route;
    return route;
}

const std::vector<oe::Vec3>& route_points() {
    static const std::vector<oe::Vec3> none;
    return found().sim == bridge::simulation() ? found().points : none;
}

bool finite(const oe::Vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// The new closure's number, 0 when the simulation refuses it.
int close_for(const oe::Vec3& from, const oe::Vec3& to, float radius, int who) {
    const sim::Simulation* s = bridge::simulation();
    if (!s || who <= 0 || who > 0xff || !finite(from) || !finite(to)) {
        return 0;
    }
    const std::int32_t id = s->next_road_closure();
    return bridge::try_execute(
               sim::cmd::CloseRoad{id, from, to, radius, static_cast<std::uint8_t>(who)})
               ? id
               : 0;
}

} // namespace

bool SetEnabled(bool enabled) {
    return bridge::simulation() && bridge::try_execute(sim::cmd::SetTrafficEnabled{enabled});
}

bool IsEnabled() {
    const sim::Simulation* s = bridge::simulation();
    return s && s->traffic_enabled();
}

int CloseRoad(const Vector& from, const Vector& to, int who) {
    return close_for(bridge::vec_from_legacy(from), bridge::vec_from_legacy(to), 0.0f, who);
}

int CloseRoadsIn(const Vector& centre, float radius, int who) {
    const oe::Vec3 at = bridge::vec_from_legacy(centre);
    return std::isfinite(radius) && radius > 0.0f ? close_for(at, at, radius, who) : 0;
}

bool OpenRoad(int closure) {
    return bridge::simulation() && bridge::try_execute(sim::cmd::OpenRoad{closure});
}

bool IsRoadClosed(const Vector& point) {
    const sim::Simulation* s = bridge::simulation();
    return s && s->road_closed(bridge::vec_from_legacy(point));
}

int ClosureCount() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->road_closure_count() : 0;
}

int FindRoute(GameObject* vehicle, const Vector& to) {
    found().points.clear();
    found().sim = bridge::simulation();
    const sim::ObjectId id = vehicle_ref(vehicle);
    if (id) {
        found().points = bridge::simulation()->find_vehicle_route(id, bridge::vec_from_legacy(to));
    }
    return static_cast<int>(found().points.size());
}

Vector RoutePoint(int index) {
    const auto& points = route_points();
    return index >= 0 && static_cast<std::size_t>(index) < points.size()
               ? bridge::vec_to_legacy(points[static_cast<std::size_t>(index)])
               : Vector(0.0f, 0.0f, 0.0f);
}

float RouteLength() {
    const auto& points = route_points();
    float length = 0.0f;
    for (std::size_t i = 1; i < points.size(); ++i) {
        length += std::hypot(points[i].x - points[i - 1].x, points[i].y - points[i - 1].y);
    }
    return length;
}

int SignalCount() {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->signal_count() : 0;
}

Vector SignalPosition(int signal) {
    const sim::Simulation* s = bridge::simulation();
    return s ? bridge::vec_to_legacy(s->signal_position(signal)) : Vector(0.0f, 0.0f, 0.0f);
}

int NearestSignal(const Vector& pos, float radius) {
    const sim::Simulation* s = bridge::simulation();
    const oe::Vec3 at = bridge::vec_from_legacy(pos);
    return s && finite(at) && radius >= 0.0f ? s->nearest_signal(at, radius) : -1;
}

bool SetSignalPhase(int signal, int phase, float seconds) {
    return bridge::simulation() && bridge::try_execute(sim::cmd::SetSignalPhase{signal, phase, seconds});
}

bool SetSignalMode(int signal, int mode) {
    return bridge::simulation() && mode >= 0 && mode <= 0xff &&
           bridge::try_execute(sim::cmd::SetSignalMode{signal, static_cast<std::uint8_t>(mode)});
}

int GetSignalMode(int signal) {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->signal_mode(signal) : -1;
}

int GetSignalPhase(int signal) {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->signal_phase(signal) : -1;
}

int GetSignalPhaseCount(int signal) {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->signal_phase_count(signal) : -1;
}

int GetSignalStep(int signal) {
    const sim::Simulation* s = bridge::simulation();
    return s ? s->signal_step(signal) : -1;
}

} // namespace oe::legacy_api::OETraffic
