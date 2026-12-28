// OpenEmery's OEEffect namespace from a script against a bound oe::sim::Simulation. Calls every
// function of api/openemery/effect.json.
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
int Effects()
{
    GameObjectList l = Game::GetGameObjects("a");
    GameObject *A = l.GetObject(0);
    Vector at(10.0f, 20.0f, 30.0f);
    int smoke = OEEffect::Play(OEEffect::SMOKE, at);
    int flames = OEEffect::Attach(OEEffect::FLAMES, A, Vector(0.0f, 0.0f, 40.0f), 30.0f, 60.0f, 0.5f);
    int lamp = OEEffect::Light(at, 0.0f, 0.0f, 1.0f, 500.0f);
    int tail = OEEffect::AttachLight(A, Vector(0.0f, 0.0f, 40.0f), 1.0f, 0.0f, 0.0f, 300.0f, 5.0f);
    if (smoke <= 0 || flames <= smoke || lamp <= flames || tail <= lamp) return 1;
    if (!OEEffect::IsPlaying(smoke) || OEEffect::GetStrength(flames) != 0.5f) return 2;
    if (OEEffect::GetColor(lamp).z != 1.0f || OEEffect::GetColor(tail).x != 1.0f) return 3;
    if (OEEffect::GetPosition(flames).z != 40.0f) return 4;
    if (!OEEffect::SetPosition(smoke, Vector(1.0f, 2.0f, 3.0f)) || OEEffect::GetPosition(smoke).x != 1.0f) return 5;
    if (!OEEffect::SetStrength(lamp, 4.0f) || OEEffect::SetStrength(smoke, 4.0f)) return 6;
    if (!OEEffect::SetColor(smoke, 1.0f, 0.5f, 0.0f) || OEEffect::GetColor(smoke).y != 0.5f) return 7;
    if (OEEffect::SetColor(smoke, -1.0f, 0.0f, 0.0f)) return 8;
    if (!OEEffect::Stop(smoke) || OEEffect::Stop(smoke) || OEEffect::IsPlaying(smoke)) return 9;
    OEEffect::StopAll(A);
    if (OEEffect::IsPlaying(flames) || OEEffect::IsPlaying(tail) || !OEEffect::IsPlaying(lamp)) return 10;
    return 0;
}

int Bad()
{
    GameObject *None = NULL;
    Vector v(0.0f, 0.0f, 0.0f);
    if (OEEffect::Play(0, v) || OEEffect::Play(6, v) || OEEffect::Play(OEEffect::DUST, v, 0.0f, -1.0f)) return 1;
    if (OEEffect::Attach(OEEffect::STEAM, None, v) || OEEffect::AttachLight(None, v, 1.0f, 1.0f, 1.0f, 100.0f)) return 2;
    if (OEEffect::Light(v, 1.0f, 1.0f, 1.0f, 0.0f) || OEEffect::Light(v, 2.0f, 0.0f, 0.0f, 100.0f)) return 3;
    if (OEEffect::Stop(0) || OEEffect::Stop(-1) || OEEffect::IsPlaying(12345)) return 4;
    if (OEEffect::SetPosition(12345, v) || OEEffect::SetStrength(12345, 1.0f) || OEEffect::SetColor(12345, 0.0f, 0.0f, 0.0f)) return 5;
    if (OEEffect::GetStrength(12345) != 0.0f || OEEffect::GetPosition(12345).x != 0.0f || OEEffect::GetColor(12345).x != 0.0f) return 6;
    OEEffect::StopAll(None);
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

TEST_CASE("script: a script places, changes and stops effects and lights") {
    Simulation sim(SimSetup{});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "a", {0, 0, 0}, 0, kNoPlayer});
    vfs::Vfs vfs;
    auto host_res = LegacyScriptHost::create(vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto script = host.load_source("Scripts/OpenEmery/effect_test.script", kScript);
    REQUIRE(script);
    CHECK(call_int(host, *script, "Bad") == 0);
    CHECK(call_int(host, *script, "Effects") == 0);
    host.set_simulation(nullptr);
}
