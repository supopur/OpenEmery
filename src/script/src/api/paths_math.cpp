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

constexpr std::uint32_t kPathKind = 3; // distinct from bridge::kNone/kObject/kFire
constexpr std::size_t kPathBorrowRingSize = 1024;
constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
// Likely: default path speed when MapPath does not carry per-segment speeds from e4m (unknown field).
constexpr float kDefaultPathSpeed = 1.6f; // m/s, as SetSpeed takes it

const sim::Simulation::MapPath* resolve_path(const Path& p)
{
    sim::Simulation* s = bridge::simulation();
    if (!s || p.oe_kind_ != kPathKind || p.oe_id_ == 0)
    {
        return nullptr;
    }
    const std::size_t idx = static_cast<std::size_t>(p.oe_id_ - 1);
    const auto& paths = s->paths();
    return idx < paths.size() ? &paths[idx] : nullptr;
}

Path* borrow_path(std::uint32_t id)
{
    static std::array<Path, kPathBorrowRingSize> ring{};
    static std::size_t cursor = 0;
    Path& slot = ring[cursor++ % ring.size()];
    slot = Path{};
    if (id != 0)
    {
        slot.oe_kind_ = kPathKind;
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
            items.push_back({kPathKind, static_cast<std::uint32_t>(i + 1)});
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
    if (bridge::valid_ptr(a) && a->oe_kind_ == kPathKind)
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

void set_object_path(const GameObject& object, const char* name) {
    if (const sim::ObjectId id = bridge::as_object(object)) {
        bridge::execute(sim::cmd::SetObjectPath{id, name ? name : ""});
    }
}

// Drives the named path; a speed above zero becomes the object's top speed.
void use_path(const GameObject& object, ActionInsertMode mode, const char* name, float speed) {
    const sim::ObjectId id = bridge::as_object(object);
    if (!id || !name) {
        return;
    }
    if (std::isfinite(speed) && speed > 0) {
        bridge::execute(sim::cmd::SetMaxSpeed{id, speed * bridge::kUnitsPerScriptSpeed});
    }
    bridge::execute(sim::cmd::FollowPath{id, name, bridge::insert_mode(mode)});
}

} // namespace

// likely: the speed and direction arguments are not kept; PushActionUsePath takes its own.
void GameObject::SetObjectPath(const char* name, float, bool) {
    set_object_path(*this, name);
}

void GameObject::SetObjectPath(Path* path, float, bool) {
    const auto* p = path ? resolve_path(*path) : nullptr;
    set_object_path(*this, p ? p->name.c_str() : "");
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
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::Mover* m = s && id ? s->world().mover(id) : nullptr;
    const bool following = m && !m->actions.empty() && m->actions.front().type == sim::Action::Type::FollowPath;
    return following ? m->params.max_speed / bridge::kUnitsPerScriptSpeed : 0.0f;
}

bool GameObject::IsForwardOnPath() const {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::Mover* m = s && id ? s->world().mover(id) : nullptr;
    return !m || m->path_direction > 0;
}

Path GameObject::GetObjectPath() const {
    const sim::Simulation* s = bridge::simulation();
    const sim::ObjectId id = bridge::as_object(*this);
    const sim::Mover* m = s && id ? s->world().mover(id) : nullptr;
    return *borrow_path(m && m->object_path >= 0 ? static_cast<std::uint32_t>(m->object_path) + 1 : 0);
}

void GameObject::PushActionUsePath(ActionInsertMode mode, Path* path, bool, float speed, bool) {
    if (const auto* p = path ? resolve_path(*path) : nullptr) {
        use_path(*this, mode, p->name.c_str(), speed);
    }
}

void GameObject::PushActionUsePath(ActionInsertMode mode, const char* name, float speed, bool) {
    use_path(*this, mode, name, speed);
}

} // namespace oe::legacy_api
