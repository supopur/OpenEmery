// Audio, messages, virtual objects, rotation, player and prototype name functions of the
// legacy API against a bound oe::sim::Simulation.
#include "oe/codec/audio/sound.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;
namespace fs = std::filesystem;

namespace {

void write_file(const fs::path& path, const Bytes& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

// A game folder with one one-second sound and one prototype.
struct Files {
    fs::path root = fs::temp_directory_path() /
                    ("oe_audio_bridge_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    vfs::Vfs vfs;

    Files() {
        model::SoundClip clip;
        clip.sample_rate = 8000;
        clip.channels = 1;
        clip.samples.assign(8000, 1000);
        write_file(root / "Audio" / "one.wav", codec::audio::write_wav(clip));
        model::PropertyDocument doc;
        doc.path = "mod:Prototypes/car.e4p";
        model::PropertyNode proto;
        proto.name = "Prototype";
        proto.set("Name", std::string("AB_Test"));
        proto.set("ModelName", std::string("mod:Models/Test Truck.v3o"));
        doc.root.children.push_back(proto);
        const auto e4p = codec::legacy::write_e4p_binary(doc);
        REQUIRE(e4p);
        write_file(root / "Prototypes" / "car.e4p", *e4p);
        std::ofstream(root / "tool.xml") << R"(<dialog><checkbox name="toggle" caption="Test"/></dialog>)";
        std::ofstream(root / "options.xml") << R"(<dialog id="options"><box id="group">
            <togglebutton id="*first"/><togglebutton id="second"/>
            <statictext id="tip" text="original"/></box></dialog>)";
        auto mount = vfs::DirectoryMount::open(root);
        REQUIRE(mount);
        vfs.add_mount("base", std::move(*mount));
    }
    ~Files() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

const char* kScript = R"(
int gLoop = 0;
int gOnce = 0;

GameObject *Find(const char *name)
{
    GameObjectList l = Game::GetGameObjects(name);
    return l.GetObject(0);
}

int Start()
{
    GameObject *car = Find("car");
    if (StrCompare(car->GetPrototypeName(), "AB_Test") != 0)
        return -1;
    if (Audio::PlaySample3D("mod:Audio/none.wav", car->GetPosition(), true) != 0)
        return -2;
    if (Audio::PlaySample3D("mod:Audio/none.wav", 1.0f, 2.0f, 3.0f) != 0) return -10;
    if (StrCompare(car->GetModelFileName(), "mod:Models/Test Truck.v3o") != 0) return -8;
    car->ChangeModel("mod:Models/Open.v3o");
    if (StrCompare(car->GetModelFileName(), "mod:Models/Open.v3o") != 0) return -9;
    gLoop = Audio::PlaySample3D("mod:Audio/one.wav", car->GetPosition(), true);
    gOnce = Audio::PlaySample("mod:Audio/one.wav");
    if (gLoop == 0 || gOnce == 0 || !Audio::IsPlaying(gLoop) || !Audio::IsPlaying(gOnce))
        return -3;
    car->AttachSound(gLoop);
    Audio::SetVolume(gLoop, 0.5f);
    return 1;
}

// Two seconds later: the one-shot has ended, the loop has not.
int Later()
{
    if (Audio::IsPlaying(gOnce))
        return -1;
    if (!Audio::IsPlaying(gLoop))
        return -2;
    Audio::UpdatePos(gLoop, Vector(7.0f, 8.0f, 9.0f), true);
    return 1;
}

int Release()
{
    Audio::PlaySample3D(gLoop, Vector(1.0f, 2.0f, 3.0f), false);
    return Audio::IsPlaying(gLoop) ? 1 : -1;
}

int Stop()
{
    Find("car")->UnattachSound(gLoop);
    Audio::StopSample(gLoop);
    return Audio::IsPlaying(gLoop) ? -1 : 1;
}

int Messages()
{
    Game::ShowHelpTextWindow("hint", 3.0f);
    ScriptInterface::ShowMessageTickerTextForAll("ticker", 1.0f, 0.0f, 0.0f);
    ScriptInterface::ShowMessageTickerTextForSinglePlayer(Find("car"), "yours");
    if (!Audio::PlayTextureVideo("screen", "intro.mpg", true)) return -2;
    if (!Audio::IsTextureVideoPlaying("SCREEN")) return -3;
    if (!Audio::PlayTextureVideo("panel", "other.mpg", false)) return -6;
    if (!Audio::PlayTextureVideo("mod:/SCREEN", "new.mpg", false)) return -7;
    Audio::PlayVideo("mod:Video/end.mpg");
    return 1;
}

int StopScreen()
{
    if (Audio::StopTextureVideo("other")) return -4;
    if (!Audio::StopTextureVideo("screen") || Audio::IsTextureVideoPlaying("screen")) return -5;
    if (!Audio::IsTextureVideoPlaying("panel")) return -8;
    return 1;
}

int Places()
{
    GameObject *car = Find("car");
    GameObject *far = Find("far");
    if (!car->IsCollidingWithVirtualObject("yard") || far->IsCollidingWithVirtualObject("Yard"))
        return -1;
    GameObjectList found;
    if (!Game::CollectObstaclesOnVirtualObject("Yard", found) || found.GetNumObjects() != 1)
        return -2;

    float a, b, c, d, e, f, g, h, i;
    car->SetRotation(0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    car->UpdatePlacement();
    far->SetRotation(car);
    far->GetRotation(a, b, c, d, e, f, g, h, i);
    if (b < 0.9f || d > -0.9f || a > 0.1f || i < 0.9f)
        return -3;

    car->SetPlayerMP(2);
    if (car->GetPlayerMP() != 2)
        return -4;
    if (car->HasObjectPath("nowhere"))
        return -5;
    return 1;
}
)";

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

} // namespace

TEST_CASE("script: mission dialog toggles change before the callback and reset on reload") {
    Files files;
    Simulation sim(SimSetup{});
    auto created = LegacyScriptHost::create(files.vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("setup.script", R"(
        GameDialog settings;
        object Setup : MissionScript {
            void OnClickedElement(const char *dialog, const char *element) {
                if (StrCompare(dialog, "options") != 0) return;
                if (settings.Togglebutton_GetValue(element)) {
                    settings.StaticText_SetText("tip", "changed");
                    settings.Togglebutton_SetValue("second", false);
                }
            }
        };
        int Load() {
            if (!settings.Load("base:options.xml")) return 0;
            if (settings.Togglebutton_GetValue("*first")) return 0;
            if (settings.Togglebutton_SetValue("tip", true)) return 0;
            if (StrCompare(settings.StaticText_GetText("tip"), "original") != 0) return 0;
            return settings.Togglebutton_SetValue("second", true) ? 1 : 0;
        }
        int Check() {
            if (settings.Togglebutton_GetValue("second")) return 0;
            if (StrCompare(settings.StaticText_GetText("tip"), "changed") != 0) return 0;
            return settings.Togglebutton_GetValue("*first") ? 1 : 2;
        }
        int Hide() {
            settings.Show("group", false);
            return 1;
        }
    )");
    REQUIRE(sid);
    const auto& ui = sim.world().script_ui();
    const auto id = ui.next_id();
    REQUIRE(call_int(host, *sid, "Load") == 1);
    const auto click = [&] {
        sim.submit(CommandMessage{PlayerId{1}, cmd::UiInput{id, model::UiInputKind::Click, 2}});
        sim.tick();
    };
    click();
    CHECK(call_int(host, *sid, "Check") == 1);
    click();
    CHECK(call_int(host, *sid, "Check") == 2);
    REQUIRE(call_int(host, *sid, "Hide") == 1);
    click();
    CHECK(call_int(host, *sid, "Check") == 2);
    REQUIRE(call_int(host, *sid, "Load") == 1);
    REQUIRE(ui.find(id));
    CHECK(ui.size() == 1);
    click();
    CHECK(call_int(host, *sid, "Check") == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: dialog callback aliases are scoped to one map and the listed buttons") {
    Files files;
    SimSetup setup;
    setup.compat.lists["dialog_click_options"] = {"Maps/test", "dispatch", "*first"};
    bool matches = false;
    SUBCASE("same map on a mounted device") {
        setup.map_asset = "mod:Maps/TEST";
        matches = true;
    }
    SUBCASE("another map") { setup.map_asset = "Maps/other"; }
    Simulation sim(std::move(setup));
    auto created = LegacyScriptHost::create(files.vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto id = sim.world().script_ui().next_id();
    const auto sid = host.load_source("menu.script", R"(
        GameDialog settings;
        int answer = 0;
        object Menu : MissionScript {
            void OnClickedElement(const char *dialog, const char *element) {
                if (!settings.Togglebutton_GetValue(element)) return;
                if (StrCompare(dialog, "dispatch") == 0) answer = 2;
                if (StrCompare(dialog, "options") == 0) answer = 1;
            }
        };
        int Load() { return settings.Load("base:options.xml") ? 1 : 0; }
        int TakeAnswer() { int value = answer; answer = 0; return value; }
    )");
    REQUIRE(sid);
    REQUIRE(call_int(host, *sid, "Load") == 1);
    const auto click = [&](int node) {
        sim.submit(CommandMessage{PlayerId{1}, cmd::UiInput{id, model::UiInputKind::Click, node}});
        sim.tick();
        return call_int(host, *sid, "TakeAnswer");
    };
    CHECK(click(2) == (matches ? 2 : 1));
    CHECK(click(3) == 1);
    host.set_simulation(nullptr);
}

TEST_CASE("script: deleting an editor dialog releases its panel before a host reset") {
    Files files;
    Simulation sim(SimSetup{});
    auto created = LegacyScriptHost::create(files.vfs);
    REQUIRE(created);
    auto& host = **created;
    host.set_simulation(&sim);
    const auto sid = host.load_source("editor.script", R"(
        int Exercise() {
            EditorScript tool("Tool", "Tool");
            SDialog *d = tool.LoadDialog("base:tool.xml", "First");
            if (!d || !d->GetControl("toggle")) return 0;
            delete d;
            SDialog *next = tool.LoadDialog("base:tool.xml", "Second");
            if (!next) return 0;
            return 1;
        }
    )");
    REQUIRE(sid);
    const auto& ui = sim.world().script_ui();
    const auto first = ui.next_id();
    REQUIRE(call_int(host, *sid, "Exercise") == 1);
    CHECK_FALSE(ui.find(first));
    CHECK(ui.find(first + 2));
    host.set_simulation(nullptr);
    CHECK_FALSE(ui.find(first + 2));
}

TEST_CASE("script: sounds, messages, virtual objects and placement") {
    Files files;
    model::Map map;
    model::MapEntity area;
    area.kind = model::MapEntityKind::VirtualObject;
    area.name = "Yard";
    area.area.emplace();
    area.area->points = {{-500, -500, 0}, {500, -500, 0}, {500, 500, 0}, {-500, 500, 0}};
    map.entities.push_back(area);
    Simulation sim(map, {});
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/car.e4p", "car", {0, 0, 0}, 0, PlayerId{1}});
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "", "far", {5000, 0, 0}, 0, PlayerId{1}});

    auto host_res = LegacyScriptHost::create(files.vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/audio_test.script", kScript);
    REQUIRE(sid);

    CHECK(call_int(host, *sid, "Start") == 1);
    REQUIRE(sim.sounds().size() == 2);
    CHECK(sim.sounds()[0].object == car);
    CHECK(sim.sounds()[0].volume == doctest::Approx(0.5f));
    CHECK(sim.sounds()[0].length == doctest::Approx(1.0f));
    CHECK_FALSE(sim.sounds()[1].positional);

    for (int i = 0; i < 40; ++i) {
        sim.tick();
    }
    CHECK(call_int(host, *sid, "Later") == 1);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds()[0].position.z == doctest::Approx(9.0f));
    CHECK(call_int(host, *sid, "Release") == 1);
    REQUIRE(sim.sounds().size() == 1);
    CHECK_FALSE(sim.sounds()[0].loop);
    CHECK(sim.sounds()[0].object == car);
    CHECK(call_int(host, *sid, "Stop") == 1);
    CHECK(sim.sounds().empty());

    CHECK(call_int(host, *sid, "Messages") == 1);
    REQUIRE(sim.messages().size() == 4);
    auto& nav = sim.script_presentation().player(kHostPlayer).navigator;
    REQUIRE(nav.screens[0]);
    REQUIRE(nav.screens[1]);
    CHECK(nav.screens[0]->path == "new.mpg");
    CHECK(nav.screens[1]->path == "other.mpg");
    nav.finish_screen(1); // late completion of the replaced movie
    CHECK(nav.screens[0]);
    REQUIRE(call_int(host, *sid, "StopScreen") == 1);
    CHECK_FALSE(nav.screens[0]);
    REQUIRE(nav.screens[1]);
    nav.finish_screen(nav.screens[1]->request);
    CHECK_FALSE(nav.screens[1]);
    CHECK(sim.messages()[3].kind == MessageKind::Video);
    CHECK(sim.messages()[3].text == "mod:Video/end.mpg");
    CHECK(sim.messages()[0].kind == MessageKind::HintWindow);
    CHECK(sim.messages()[0].duration == doctest::Approx(3.0f));
    CHECK(sim.messages()[1].text == "ticker");
    CHECK(sim.messages()[1].color.y == doctest::Approx(0.0f));
    CHECK(sim.messages()[2].object == car);

    CHECK(call_int(host, *sid, "Places") == 1);

    host.set_simulation(nullptr);
}

TEST_CASE("script: Actor::AttachSound attaches sound via Actor handle") {
    Files files;
    Simulation sim(SimSetup{});
    const ObjectId car = sim.world().next_id();
    sim.execute(cmd::Spawn{ObjectKind::Vehicle, "mod:Prototypes/car.e4p", "car", {0, 0, 0}, 0, PlayerId{1}});

    auto host_res = LegacyScriptHost::create(files.vfs);
    REQUIRE(host_res);
    LegacyScriptHost& host = **host_res;
    host.set_simulation(&sim);
    auto sid = host.load_source("Scripts/Game/Command/actor_sound.script", R"(
int Attach()
{
    ActorList l = Game::GetActors("car");
    if (l.GetNumActors() != 1) return -1;
    Actor *a = l.GetActor(0);
    int id = Audio::PlaySample3D("mod:Audio/one.wav", Vector(0.f, 0.f, 0.f), true);
    if (id == 0) return -2;
    a->AttachSound(id);
    return id;
}
void Detach(int id)
{
    ActorList l = Game::GetActors("car");
    Actor *a = l.GetActor(0);
    a->UnattachSound(id);
    Audio::StopSample(id);
}
)");
    REQUIRE(sid);

    const std::int64_t id = call_int(host, *sid, "Attach");
    REQUIRE(id > 0);
    REQUIRE(sim.sounds().size() == 1);
    CHECK(sim.sounds()[0].object == car);

    const Value args[] = {id};
    REQUIRE(host.call_function(*sid, "Detach", args));
    CHECK(sim.sounds().empty());
    host.set_simulation(nullptr);
}
