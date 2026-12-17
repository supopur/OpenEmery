// The script side of freeplay callouts (`namespace OECallout`), with the example mod.
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

int call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn, {});
    REQUIRE_MESSAGE(r, r.error().message);
    return static_cast<int>(std::get<std::int64_t>(*r));
}

const Callout* of_type(const Simulation& sim, const std::string& type) {
    for (const auto& [id, c] : sim.callouts().calls()) {
        if (c.type == type) {
            return &c;
        }
    }
    return nullptr;
}

void run(Simulation& sim, double seconds) {
    const double until = sim.time() + seconds;
    while (sim.time() < until) {
        sim.tick();
    }
}

} // namespace

TEST_CASE("script: OECallout runs the example mod's callouts from setup to cleanup") {
    vfs::Vfs vfs;
    auto mount = vfs::DirectoryMount::open(std::filesystem::path(OE_TEST_MODS_DIR) / "oecallout-example");
    REQUIRE(mount);
    vfs.add_mount("mod1", std::move(*mount));
    Simulation sim(SimSetup{});
    std::vector<std::string> problems;
    LegacyScriptHost::Options options;
    options.on_message = [&](const ScriptMessage& m) {
        if (m.text.rfind("OECallout:", 0) == 0) { // CINT also notes namespaces it does not know
            problems.push_back(m.text);
        }
    };
    auto host_res = LegacyScriptHost::create(vfs, std::move(options));
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    REQUIRE(host.start_mission("Scripts/Game/Mission/fp_freeplay.script"));
    REQUIRE(sim.callouts().types().size() == 3);
    for (const std::string& p : problems) {
        MESSAGE(p);
    }
    CHECK(problems.empty());

    const char* source = R"(
int StartFire()   { return OECallout::Start("TrashFire"); }
int StartHurt()   { return OECallout::Start("HurtWalker"); }
int StartThief()  { return OECallout::Start("Thief"); }
void Quiet()      { OECallout::SetEnabled(false); }
int Read()
{
    int mask = 0;
    if (OECallout::GetActiveCount() == 3) mask |= 1;
    if (OECallout::IsActive(1) && OECallout::IsRevealed(1)) mask |= 2;
    if (OECallout::IsActive(2) && !OECallout::IsRevealed(2)) mask |= 4;
    if (strcmp(OECallout::GetType(2), "HurtWalker") == 0) mask |= 8;
    if (OECallout::GetPlace(2).x < 0) mask |= 16;
    if (OECallout::GetOpenObjectives(1) == 1) mask |= 32;
    return mask;
}
int Bad()
{
    OECallout::Reveal(99);
    OECallout::SetTarget(1, NULL);
    OECallout::AddArrest(1, NULL);
    OECallout::Complete(99);
    int ok = 1;
    if (OECallout::Start("Nothing") != 0) ok = 0;
    if (OECallout::Register("NoSuchObject", 1.0f)) ok = 0;
    if (OECallout::Start(NULL) != 0) ok = 0;
    if (OECallout::IsDone(99)) ok = 0;
    return ok;
}
)";
    auto sid = host.load_source("callout_test.script", source);
    REQUIRE_MESSAGE(sid, sid.error().message);
    (void)host.call_function(*sid, "Quiet", {});
    CHECK(call_int(host, *sid, "StartFire") == 1);
    CHECK(call_int(host, *sid, "StartHurt") == 2);
    CHECK(call_int(host, *sid, "StartThief") == 3);
    run(sim, 0.5);
    CHECK(call_int(host, *sid, "Read") == 63);
    CHECK(call_int(host, *sid, "Bad") == 1);
    CHECK(problems.size() >= 4);

    // The walker is found once a unit is near.
    const Vec3 hurt = of_type(sim, "HurtWalker")->place;
    const ObjectId rtw = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "rtw", "rtw", {hurt.x + 1000, hurt.y, 0}, 0, kHostPlayer});
    run(sim, 0.5);
    CHECK(of_type(sim, "HurtWalker")->phase != CalloutPhase::Hidden);

    // The thief is reported after ten seconds; a unit arriving completes the script's task.
    CHECK(of_type(sim, "Thief")->phase == CalloutPhase::Hidden);
    run(sim, 11);
    CHECK(sim.callouts().view()->size() == 3);
    const Callout* thief = of_type(sim, "Thief");
    REQUIRE(thief);
    CHECK(thief->phase == CalloutPhase::Revealed);
    REQUIRE(thief->objectives.size() == 2);
    const Vec3 at = thief->place;
    const ObjectId officer = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Person, "cop", "cop", {at.x + 100, at.y, 0}, 0, kHostPlayer});
    run(sim, 0.5);
    thief = of_type(sim, "Thief");
    CHECK(thief->phase == CalloutPhase::Arrived);
    CHECK(thief->objectives[1].done);
    CHECK(!thief->objectives[0].done);

    const ObjectId target = thief->target;
    sim.execute(cmd::Arrest{officer, target, false, ActionInsert::NewList});
    for (int i = 0; i < 2000 && of_type(sim, "Thief")->active(); ++i) {
        sim.tick();
    }
    thief = of_type(sim, "Thief");
    REQUIRE(thief);
    CHECK(thief->phase == CalloutPhase::Ended);
    CHECK(thief->success);
    CHECK(thief->remove_asked); // OnEnd asked for it

    // The bin's fire cannot burn without the game's data: it counts as done after 30 s. Its call
    // ended and asked for its things to go out of view; the units are still near.
    run(sim, 40);
    const Callout* bin = of_type(sim, "TrashFire");
    REQUIRE(bin);
    CHECK(bin->phase == CalloutPhase::Ended);
    CHECK(bin->remove_asked);
    CHECK(!bin->objects.empty());
    sim.execute(cmd::Remove{rtw});
    sim.execute(cmd::Remove{officer});
    run(sim, 100); // removed, then 30 s listed after the end
    CHECK(!of_type(sim, "TrashFire"));
    host.set_simulation(nullptr);
}
