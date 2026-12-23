// Map paths, 3D math helpers, modifier key queries, GFX info strings, and ScriptSerializer no-ops.
#include "api/bridge.hpp"

#include "legacy_api.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <tuple>
#include <vector>

namespace oe::legacy_api {
namespace {

constexpr std::size_t kPathBorrowRingSize = 1024;
constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
// Likely: default path speed when MapPath does not carry per-segment speeds from e4m (unknown field).
constexpr float kDefaultPathSpeed = 1.6f; // m/s, as SetSpeed takes it

const sim::Simulation::MapPath* resolve_path(const Path& p)
{
    const auto idx = bridge::as_path(p);
    return idx ? &bridge::simulation()->paths()[*idx] : nullptr;
}

Path* borrow_path(std::uint32_t id)
{
    static std::array<Path, kPathBorrowRingSize> ring{};
    static std::size_t cursor = 0;
    Path& slot = ring[cursor++ % ring.size()];
    slot = Path{};
    if (id != 0)
    {
        slot.oe_kind_ = bridge::kPath;
        slot.oe_id_ = id;
    }
    return &slot;
}

float dist_sq_3d(oe::Vec3 a, oe::Vec3 b)
{
    const float dx = a.x - b.x;
    const float dy = a.y - b.y;
    const float dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz;
}

float point_segment_dist_sq(oe::Vec3 p, oe::Vec3 a, oe::Vec3 b)
{
    const float vx = b.x - a.x;
    const float vy = b.y - a.y;
    const float vz = b.z - a.z;
    const float len_sq = vx * vx + vy * vy + vz * vz;
    if (len_sq <= 0.0f)
    {
        return dist_sq_3d(p, a);
    }
    const float t = std::clamp(((p.x - a.x) * vx + (p.y - a.y) * vy + (p.z - a.z) * vz) / len_sq, 0.0f, 1.0f);
    const oe::Vec3 proj{a.x + vx * t, a.y + vy * t, a.z + vz * t};
    return dist_sq_3d(p, proj);
}

int nearest_vertex_index(const sim::Simulation::MapPath& path, oe::Vec3 target)
{
    if (path.points.empty())
    {
        return -1;
    }
    std::size_t best = 0;
    float best_d2 = dist_sq_3d(target, path.points[0]);
    for (std::size_t i = 1; i < path.points.size(); ++i)
    {
        const float d2 = dist_sq_3d(target, path.points[i]);
        if (d2 < best_d2)
        {
            best_d2 = d2;
            best = i;
        }
    }
    return static_cast<int>(best);
}

} // namespace

// --- PathList ----------------------------------------------------------------

PathList::PathList() = default;

PathList::PathList(const char* name)
{
    sim::Simulation* s = bridge::simulation();
    if (!s || !name)
    {
        return;
    }
    std::vector<bridge::HandleItem> items;
    const auto& paths = s->paths();
    for (std::size_t i = 0; i < paths.size(); ++i)
    {
        if (bridge::equal_ci(paths[i].name, name))
        {
            items.push_back({bridge::kPath, static_cast<std::uint32_t>(i + 1)});
        }
    }
    std::tie(oe_list_id_, oe_list_gen_) = bridge::alloc_list(std::move(items));
}

PathList::~PathList() = default;

int PathList::GetNumPaths() const
{
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    return items ? static_cast<int>(items->size()) : 0;
}

Path* PathList::GetPath(int index) const
{
    const auto* items = bridge::read_list(oe_list_id_, oe_list_gen_);
    if (!items || index < 0 || static_cast<std::size_t>(index) >= items->size())
    {
        return borrow_path(0);
    }
    return borrow_path((*items)[static_cast<std::size_t>(index)].id);
}

// --- Path --------------------------------------------------------------------

Path::Path() = default;

Path::Path(const Actor* a)
{
    if (bridge::valid_ptr(a) && a->oe_kind_ == bridge::kPath)
    {
        oe_kind_ = a->oe_kind_;
        oe_id_ = a->oe_id_;
    }
}

Path::~Path() = default;

bool Path::IsValid() const
{
    return resolve_path(*this) != nullptr;
}

int Path::GetNumPoints()
{
    const auto* p = resolve_path(*this);
    return p ? static_cast<int>(p->points.size()) : 0;
}

Vector Path::GetPoint(int index)
{
    const auto* p = resolve_path(*this);
    if (!p || index < 0 || static_cast<std::size_t>(index) >= p->points.size())
    {
        return {};
    }
    return bridge::vec_to_legacy(p->points[static_cast<std::size_t>(index)]);
}

int Path::GetPointID(int index)
{
    const auto* p = resolve_path(*this);
    if (!p || index < 0 || static_cast<std::size_t>(index) >= p->points.size())
    {
        return -1;
    }
    // Likely: map paths have no separate per-point IDs in MapPath, so point index is the ID.
    return index;
}

Vector Path::GetStartPosition() const
{
    const auto* p = resolve_path(*this);
    if (!p || p->points.empty())
    {
        return {};
    }
    // Mode 1 is backward (docs/sim.md "Map paths"), where the path starts at the last point.
    return bridge::vec_to_legacy(p->mode == 1 ? p->points.back() : p->points.front());
}

float Path::GetDistance(const Vector& pos) const
{
    const auto* p = resolve_path(*this);
    if (!p || p->points.empty())
    {
        return 0.0f;
    }
    const oe::Vec3 target = bridge::vec_from_legacy(pos);
    if (p->points.size() == 1)
    {
        return std::sqrt(dist_sq_3d(target, p->points[0]));
    }
    // Likely: shortest 3D Euclidean distance from pos to any segment of the path polyline
    // (including the closing segment for loop paths, mode == 2).
    float best_d2 = std::numeric_limits<float>::max();
    for (std::size_t i = 0; i + 1 < p->points.size(); ++i)
    {
        best_d2 = std::min(best_d2, point_segment_dist_sq(target, p->points[i], p->points[i + 1]));
    }
    if (p->mode == 2 && p->points.size() >= 3)
    {
        best_d2 = std::min(best_d2, point_segment_dist_sq(target, p->points.back(), p->points.front()));
    }
    return std::sqrt(best_d2);
}

int Path::GetNearestPointIndex(const Vector& pos)
{
    const auto* p = resolve_path(*this);
    if (!p)
    {
        return -1;
    }
    return nearest_vertex_index(*p, bridge::vec_from_legacy(pos));
}

Vector Path::GetNearestPoint(const Vector& pos)
{
    const auto* p = resolve_path(*this);
    if (!p)
    {
        return {};
    }
    // Likely: returns the path vertex matching GetNearestPointIndex.
    const int idx = nearest_vertex_index(*p, bridge::vec_from_legacy(pos));
    return idx >= 0 ? bridge::vec_to_legacy(p->points[static_cast<std::size_t>(idx)]) : Vector{};
}

float Path::GetPathSpeed()
{
    // Likely: MapPath does not yet decode per-path speed from e4m; return a neutral nonzero default for valid paths.
    return resolve_path(*this) ? kDefaultPathSpeed : 0.0f;
}

void Path::SetOnFinishDeleteObject(bool delete_on_finish)
{
    if (resolve_path(*this))
    {
        bridge::execute(sim::cmd::SetPathOnFinishDeleteObject{oe_id_ - 1, delete_on_finish});
    }
}

// --- Math --------------------------------------------------------------------

void Math::EulerToMatrix(float yaw, float pitch, float roll, float* out)
{
    if (!out)
    {
        return;
    }
    // Likely: degrees, intrinsic Z-Y-X (yaw around +Z, pitch around +Y, roll around +X),
    // row-major 3x3 matching oe::sim::rotation_z and LADirectionalLights.script.
    const float y = yaw * kDegToRad;
    const float p = pitch * kDegToRad;
    const float r = roll * kDegToRad;

    const float cy = std::cos(y);
    const float sy = std::sin(y);
    const float cp = std::cos(p);
    const float sp = std::sin(p);
    const float cr = std::cos(r);
    const float sr = std::sin(r);

    out[0] = cy * cp;
    out[1] = cy * sp * sr - sy * cr;
    out[2] = cy * sp * cr + sy * sr;
    out[3] = sy * cp;
    out[4] = sy * sp * sr + cy * cr;
    out[5] = sy * sp * cr - cy * sr;
    out[6] = -sp;
    out[7] = cp * sr;
    out[8] = cp * cr;
}

void Math::MultiplyMatrices(float* a, const float* b)
{
    if (!a || !b)
    {
        return;
    }
    // Likely: row-major 3x3 in-place product a = a * b.
    float res[9];
    for (int row = 0; row < 3; ++row)
    {
        for (int col = 0; col < 3; ++col)
        {
            res[row * 3 + col] = a[row * 3 + 0] * b[0 * 3 + col] +
                                 a[row * 3 + 1] * b[1 * 3 + col] +
                                 a[row * 3 + 2] * b[2 * 3 + col];
        }
    }
    for (int i = 0; i < 9; ++i)
    {
        a[i] = res[i];
    }
}

void Math::RotateVector(float& x, float& y, float& z, const float* m)
{
    if (!m)
    {
        return;
    }
    // Row-major matrix acting on column vector: p' = M * p.
    const float nx = m[0] * x + m[1] * y + m[2] * z;
    const float ny = m[3] * x + m[4] * y + m[5] * z;
    const float nz = m[6] * x + m[7] * y + m[8] * z;
    x = nx;
    y = ny;
    z = nz;
}

// --- Input -------------------------------------------------------------------

bool Input::LCtrlPressed() { return bridge::left_ctrl().load(std::memory_order_relaxed); }
bool Input::RCtrlPressed() { return bridge::right_ctrl().load(std::memory_order_relaxed); }
bool Input::RShiftPressed() { return bridge::right_shift().load(std::memory_order_relaxed); }

// --- System ------------------------------------------------------------------

const char* System::GetGFXVendorString() { return "OpenEmery"; }
const char* System::GetGFXRendererString() { return "OpenEmery"; }
const char* System::GetGFXExtensionsString()
{
    return "GL_ARB_shading_language_100 GL_ARB_fragment_shader "
           "GL_ARB_depth_texture GL_ARB_vertex_buffer_object";
}

// --- ScriptSerializer --------------------------------------------------------
// Harmless no-ops returning success (1 for int Read/Write, false for ReadBool).

int ScriptSerializer::Write(const char*) { return 1; }
int ScriptSerializer::Write(int) { return 1; }
int ScriptSerializer::Write(unsigned int) { return 1; }
int ScriptSerializer::Write(long) { return 1; }
int ScriptSerializer::Write(float) { return 1; }
int ScriptSerializer::Write(char) { return 1; }
int ScriptSerializer::Write(unsigned char) { return 1; }
int ScriptSerializer::Write(unsigned short) { return 1; }
int ScriptSerializer::Write(bool) { return 1; }
int ScriptSerializer::Write(Actor&) { return 1; }
int ScriptSerializer::Write(GameObject&) { return 1; }
int ScriptSerializer::Write(Person&) { return 1; }
int ScriptSerializer::Write(Vehicle&) { return 1; }
int ScriptSerializer::Write(OpenHouse&) { return 1; }
int ScriptSerializer::Write(FireObject&) { return 1; }
int ScriptSerializer::Write(SpawnPoint&) { return 1; }
int ScriptSerializer::Write(Path&) { return 1; }
int ScriptSerializer::Write(ActorList&) { return 1; }
int ScriptSerializer::Write(GameObjectList&) { return 1; }
int ScriptSerializer::Write(PersonList&) { return 1; }
int ScriptSerializer::Write(VehicleList&) { return 1; }
int ScriptSerializer::Write(FireObjectList&) { return 1; }
int ScriptSerializer::Write(OpenHouseList&) { return 1; }
int ScriptSerializer::Write(PathList&) { return 1; }
int ScriptSerializer::Write(Vector&) { return 1; }

int ScriptSerializer::Read(char*&) { return 1; }
int ScriptSerializer::Read(int&) { return 1; }
int ScriptSerializer::Read(unsigned int&) { return 1; }
int ScriptSerializer::Read(long&) { return 1; }
int ScriptSerializer::Read(float&) { return 1; }
int ScriptSerializer::Read(char&) { return 1; }
int ScriptSerializer::Read(unsigned char&) { return 1; }
int ScriptSerializer::Read(unsigned short&) { return 1; }
int ScriptSerializer::Read(bool&) { return 1; }
bool ScriptSerializer::ReadBool() { return false; }
int ScriptSerializer::Read(Actor&) { return 1; }
int ScriptSerializer::Read(GameObject&) { return 1; }
int ScriptSerializer::Read(Person&) { return 1; }
int ScriptSerializer::Read(Vehicle&) { return 1; }
int ScriptSerializer::Read(OpenHouse&) { return 1; }
int ScriptSerializer::Read(FireObject&) { return 1; }
int ScriptSerializer::Read(SpawnPoint&) { return 1; }
int ScriptSerializer::Read(Path&) { return 1; }
int ScriptSerializer::Read(ActorList&) { return 1; }
int ScriptSerializer::Read(GameObjectList&) { return 1; }
int ScriptSerializer::Read(PersonList&) { return 1; }
int ScriptSerializer::Read(VehicleList&) { return 1; }
int ScriptSerializer::Read(FireObjectList&) { return 1; }
int ScriptSerializer::Read(OpenHouseList&) { return 1; }
int ScriptSerializer::Read(PathList&) { return 1; }
int ScriptSerializer::Read(Vector&) { return 1; }

// --- The map path a script gives an object ------------------------------------------

namespace {

sim::cmd::PathOptions path_options(float speed, bool forward, std::uint32_t id = 0) {
    const float units = speed * bridge::kUnitsPerScriptSpeed;
    return {std::isfinite(units) && units > 0 ? units : 0.0f,
            forward ? sim::cmd::PathDirection::Forward : sim::cmd::PathDirection::Backward, id};
}

void set_object_path(const GameObject& object, const char* name, sim::cmd::PathOptions options = {}) {
    if (const sim::ObjectId id = bridge::as_object(object)) {
        bridge::execute(sim::cmd::SetObjectPath{id, name ? name : "", options});
    }
}

void use_path(const GameObject& object, ActionInsertMode mode, const char* name,
              sim::cmd::PathOptions options) {
    const sim::ObjectId id = bridge::as_object(object);
    if (!id || !name) {
        return;
    }
    bridge::execute(sim::cmd::FollowPath{id, name, bridge::insert_mode(mode), options});
}

const sim::Mover* path_mover(const GameObject& object) {
    const auto id = bridge::as_object(object);
    return id ? bridge::simulation()->world().mover(id) : nullptr;
}

const sim::Action* first_path(const sim::Mover& mover) {
    for (const auto& action : mover.actions) {
        if (action.type == sim::Action::Type::FollowPath) {
            return &action;
        }
    }
    return nullptr;
}

} // namespace

bool GameObject::HasArrived(const char* name, float radius) {
    const auto* s = bridge::simulation();
    const auto* m = s ? path_mover(*this) : nullptr;
    if (!m || !name || !*name || !std::isfinite(radius) || radius < 0) return false;
    const auto pos = s->world().position(m->slot);
    // A mover following some other path has not arrived at this one, however close its end is.
    bool following = false, following_this = false;
    for (const auto& action : m->actions) {
        if (action.type != sim::Action::Type::FollowPath || action.path >= s->paths().size()) continue;
        following = true;
        following_this = following_this || bridge::equal_ci(s->paths()[action.path].name, name);
    }
    if (following && !following_this) return false;
    // Mission 3 checks the endpoint after the action can already have left the queue.
    for (const auto& path : s->paths()) {
        if (path.points.empty() || !bridge::equal_ci(path.name, name)) continue;
        const auto& goal = path.points.back();
        if (std::hypot(pos.x - goal.x, pos.y - goal.y) <= radius) return true;
    }
    return false;
}

void GameObject::SetObjectPath(const char* name, float speed, bool forward) {
    set_object_path(*this, name, path_options(speed, forward));
}

void GameObject::SetObjectPath(Path* path, float speed, bool forward) {
    const auto* p = bridge::valid_ptr(path) ? resolve_path(*path) : nullptr;
    set_object_path(*this, p ? p->name.c_str() : "", path_options(speed, forward, p ? path->oe_id_ : 0));
}

void GameObject::RemoveObjectPath() {
    set_object_path(*this, "");
}

bool Actor::RemoveFromRouter() {
    const sim::ObjectId id = bridge::as_object(*this);
    if (!bridge::simulation() || !id) {
        return false;
    }
    bridge::execute(sim::cmd::RemoveFromRouter{id});
    return true;
}

void GameObject::SetCurrentPathSpeed(float speed, float) {
    const float units = speed * bridge::kUnitsPerScriptSpeed;
    if (const auto id = bridge::as_object(*this); id && std::isfinite(units) && units > 0) {
        bridge::execute(sim::cmd::SetCurrentPathSpeed{id, units});
    }
}

void GameObject::SetPausePath(bool paused) {
    if (const sim::ObjectId id = bridge::as_object(*this); bridge::simulation() && id) {
        bridge::execute(sim::cmd::SetPathPaused{id, paused});
    }
}

void GameObject::RemoveRouterObject() {
    RemoveFromRouter();
}

// **likely** as GameObject::PushActionUsePath takes it: metres per second; 0 off a path.
float GameObject::GetCurrentPathSpeed() const {
    if (const auto* m = path_mover(*this)) {
        if (!m->actions.empty() && m->actions.front().started &&
            m->actions.front().type == sim::Action::Type::FollowPath) {
            if (m->actions.front().assigned_track && m->object_path_speed > 0) {
                return m->object_path_speed / bridge::kUnitsPerScriptSpeed;
            }
            return m->params.max_speed / bridge::kUnitsPerScriptSpeed;
        }
        return m->object_path_speed / bridge::kUnitsPerScriptSpeed;
    }
    return 0.0f;
}

bool GameObject::IsForwardOnPath() const {
    const auto* m = path_mover(*this);
    if (m && !m->actions.empty() && m->actions.front().started &&
        m->actions.front().type == sim::Action::Type::FollowPath) {
        return m->path_direction > 0;
    }
    return !m || m->object_path_forward;
}

Path GameObject::GetObjectPath() const {
    if (const auto* m = path_mover(*this)) {
        if (m->object_path >= 0) {
            return *borrow_path(static_cast<std::uint32_t>(m->object_path) + 1);
        }
        if (const auto* action = first_path(*m)) {
            return *borrow_path(action->path + 1);
        }
    }
    return {};
}

void GameObject::PushActionFlyTo(ActionInsertMode mode, Path* path, int first, int last) {
    if (!bridge::simulation() || !bridge::valid_ptr(path) || !path_mover(*this)) return;
    const int count = path->GetNumPoints();
    if (first == -1) first = 0;
    if (last == -1) last = count - 1;
    if (first < 0 || last < 0 || first >= count || last >= count) return;
    // Point IDs are indices. For front insertion, queue the last waypoint first
    // so the helicopter visits the requested range in its original order.
    const bool reverse = mode == ACTION_INSERT || mode == ACTION_INSERTAFTERFIRST ||
                         mode == ACTION_REPLACEFIRST;
    const int begin = reverse ? last : first;
    const int end = reverse ? first : last;
    for (int i = begin;; i += begin < end ? 1 : -1) {
        PushActionFlyTo(mode, path->GetPoint(i), false, -1.0f);
        if (i == end) break;
        if (mode == ACTION_NEWLIST) mode = ACTION_APPEND;
        if (mode == ACTION_REPLACEFIRST) mode = ACTION_INSERT;
    }
}

void GameObject::PushActionUsePath(ActionInsertMode mode, Path* path, bool forward, float speed, bool) {
    if (const auto* p = bridge::valid_ptr(path) ? resolve_path(*path) : nullptr) {
        use_path(*this, mode, p->name.c_str(), path_options(speed, forward, path->oe_id_));
    }
}

void GameObject::PushActionUsePath(ActionInsertMode mode, const char* name, float speed, bool forward) {
    use_path(*this, mode, name, path_options(speed, forward));
}

} // namespace oe::legacy_api
