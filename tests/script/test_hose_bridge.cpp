// OpenEmery's OEHose namespace from a script against a bound oe::sim::Simulation. Calls every
// function of api/openemery/hose.json.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <variant>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
int Laying()
{
    int h = OEHose::Create(Vector(0.0f, 0.0f, 0.0f), Vector(1000.0f, 0.0f, 0.0f));
    if (h <= 0 || !OEHose::Exists(h) || OEHose::Count() != 1 || OEHose::Get(0) != h) return 1;
    for (int i = 1; i < 10; i++) {
        float side = (i % 2) ? 80.0f : -80.0f;
        if (!OEHose::AddPoint(h, Vector(100.0f * i, side, 0.0f))) return 2;
    }
    if (OEHose::GetPointCount(h) != 9 || OEHose::GetSegmentCount(h) != 10) return 3;
    if (OEHose::GetPoint(h, 0).y != 80.0f) return 4;
    float before = OEHose::GetLength(h);
    if (!OEHose::SetPinned(h, 4, true) || !OEHose::IsPinned(h, 4) || OEHose::IsPinned(h, 3)) return 5;
    if (!OEHose::Smooth(h, 0.5f, 2) || OEHose::GetLength(h) >= before) return 6;
    if (!OEHose::MovePoint(h, 0, Vector(100.0f, 0.0f, 0.0f)) || !OEHose::InsertPoint(h, 0, Vector(50.0f, 0.0f, 0.0f))) return 7;
    if (!OEHose::RemovePoint(h, 0) || OEHose::GetPointCount(h) != 9) return 8;
    if (!OEHose::Resample(h, 40.0f) || OEHose::GetPointCount(h) < 15) return 9;
    if (!OEHose::Avoid(h) || !OEHose::IsManual(h) || OEHose::SetManual(h, false)) return 10;
    if (!OEHose::ClearPoints(h) || !OEHose::RouteTo(h, Vector(900.0f, 0.0f, 0.0f)) || OEHose::GetPointCount(h) < 1) return 11;
    if (!OEHose::MoveEnd(h, 1, Vector(1200.0f, 0.0f, 0.0f)) || OEHose::GetLength(h) < 1190.0f) return 12;
    if (OEHose::GetMaxLength(h) != 0.0f || OEHose::SetMaxLength(h, 500.0f)) return 13;
    if (!OEHose::Remove(h) || OEHose::Exists(h) || OEHose::Count() != 0) return 14;
    return 0;
}

int Settings()
{
    GameObjectList l = Game::GetGameObjects("a");
    GameObject *A = l.GetObject(0);
    GameObjectList m = Game::GetGameObjects("b");
    GameObject *B = m.GetObject(0);
    int h = OEHose::CreateBetween(A, B);
    if (h <= 0 || OEHose::At(A) != h || OEHose::At(A, 1) != 0 || OEHose::Of(A) != 0) return 1;
    if (OEHose::GetSource(h) == NULL || OEHose::GetHolder(h) == NULL) return 2;
    if (!OEHose::Has("collide") || OEHose::Has("nonsense")) return 3;
    if (!OEHose::Set(h, "pressure", 1.0f) || OEHose::GetSetting(h, "pressure") != 1.0f) return 4;
    if (OEHose::Set(h, "nonsense", 1.0f) || OEHose::Set(h, "tube_sides", -4.0f)) return 5;
    if (!OEHose::Reset(h, "pressure") || OEHose::GetSetting(h, "pressure") != 0.0f || !OEHose::Reset(h)) return 6;
    OEHose::AddPoint(h, Vector(300.0f, 0.0f, 0.0f));
    if (OEHose::SegmentAt(h, Vector(500.0f, 10.0f, 0.0f)) != 1) return 7;
    if (!OEHose::SetSegment(h, 1, "roundness", 0.5f) || OEHose::GetSegment(h, 1, "roundness") != 0.5f) return 8;
    if (!OEHose::ResetSegment(h, 1) || OEHose::GetSegment(h, 1, "roundness") != -1.0f) return 9;
    if (!OEHose::Attach(h, 1, B, Vector(0.0f, 0.0f, 20.0f))) return 10;
    OEHose::Set(h, "pressure", 1.0f);
    return 0;
}

int Water()
{
    int h = OEHose::Get(0);
    if (!OEHose::IsCharged(h) || OEHose::GetFill(h) < 0.99f) return 1;
    if (OEHose::GetPressure(h, 0) < 5.0f || OEHose::GetNozzlePressure(h) < 5.0f) return 2;
    if (OEHose::GetFlow(h) != 0.0f) return 3;
    return 0;
}

int Bad()
{
    GameObject *None = NULL;
    Vector v(0.0f, 0.0f, 0.0f);
    if (OEHose::Of(None) || OEHose::At(None) || OEHose::CreateBetween(None, None) || OEHose::Get(-1)) return 1;
    if (OEHose::AddPoint(77, v) || OEHose::Remove(0) || OEHose::Smooth(-1) || OEHose::Attach(77, 0, None, v)) return 2;
    if (OEHose::GetHolder(77) != NULL || OEHose::GetSource(77) != NULL || OEHose::SegmentAt(77, v) != -1) return 3;
    if (OEHose::GetLength(77) != 0.0f || OEHose::GetPoint(77, 0).x != 0.0f || OEHose::GetFill(77) != 0.0f) return 4;
    return 0;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: a script lays, shapes and fills hoses") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "a", {0, 0, 0}, 0, kNoPlayer});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "b", {1000, 0, 0}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/hose_test.script", kScript);
    REQUIRE(script);
    CHECK(call_int(host, *script, "Bad") == 0);
    CHECK(call_int(host, *script, "Laying") == 0);
    CHECK(call_int(host, *script, "Settings") == 0);
    for (int i = 0; i < 200; ++i) sim.tick();
    CHECK(call_int(host, *script, "Water") == 0);
    host.set_simulation(nullptr);
}
