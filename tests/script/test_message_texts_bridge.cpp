// Texts that scripts show by name (ticker, hint window, mission comments and objectives) are
// looked up in the game's text tables: a known name gives its text, an unknown one shows as it is,
// the mod's entry wins over the base game's, and a file path (a caller's video) is never shown
// as text. docs/sim.md "Script texts".
#include "oe/codec/legacy/ui.hpp"
#include "oe/model/ui.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/sim/simulation.hpp"
#include "oe/vfs/vfs.hpp"

#include <doctest/doctest.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

using namespace oe;
using namespace oe::script;
using namespace oe::sim;

namespace {

const char* kScript = R"(
GameObject *Find(const char *name)
{
    GameObjectList list(name);
    return list.GetObject(0);
}

int Ticker()
{
    ScriptInterface::ShowMessageTickerTextForAll("FHint_25", 1.0f, 0.5f, 0.0f);
    ScriptInterface::ShowMessageTickerTextForAll("BASE_ONLY");
    ScriptInterface::ShowMessageTickerTextForAll("plain words");
    ScriptInterface::ShowMessageTickerTextForSinglePlayer(Find("car"), "FHint_25");
    return 1;
}

int Videos()
{
    // A caller's video: its title is a table entry under the path; one without a title and a
    // media file that is no entry at all show nothing.
    ScriptInterface::ShowMessageTickerTextForAll("mod:Lang/de/Melder/EVENT_FEU1");
    ScriptInterface::ShowMessageTickerTextForAll("mod:Lang/de/Melder/EVENT_NOTITLE");
    ScriptInterface::ShowMessageTickerTextForAll("mod:Lang/de/Melder/EVENT_FEU1.mpg");
    ScriptInterface::ShowMessageTickerTextForAll("mod:Audio/FX/nothing.wav");
    return 1;
}

int Objective()
{
    Mission::AddObjectivePlayComment("Clear", "BASE_ONLY", "FHint_25");
    if (Mission::IsCommentPlaying() || !Mission::HasObjective("CLEAR")) return -1;
    Mission::SetObjectiveAccomplished("clear", true);
    Mission::AddObjective("CLEAR", "replacement", "another");
    if (!Mission::IsObjectiveAccomplished("Clear") || !Mission::IsCommentPlaying()) return -2;
    if (Mission::GetNumObjectivesAccomplished() != 1 || Mission::GetNumObjectivesNotAccomplished()) return -3;
    Mission::SetObjectiveAccomplished("CLEAR", false);
    if (Mission::AllObjectivesAccomplished() || Mission::GetNumObjectivesNotAccomplished() != 1) return -4;
    Mission::RemoveObjective("cLeAr");
    Mission::SetObjectiveAccomplished("CLEAR", true);
    if (Mission::HasObjective("Clear") || !Mission::IsObjectiveAccomplished("clear")) return -5;
    Mission::AddObjective("Quiet");
    Mission::SetObjectiveAccomplished("Quiet", true);
    return 1;
}

int Windows()
{
    Game::ShowHelpTextWindow("FHint_25", 3.0f);
    Game::ShowHelpText("BASE_ONLY");
    Mission::PlayHint("FHint_25");
    Mission::PlayComment("mod:Lang/de/Melder/EVENT_FEU1");
    Mission::PlayComment("mod:Lang/de/Melder/EVENT_NOTITLE");
    Mission::ShowMessageTickerText("FHint_25");
    return 1;
}

)";

// The text tables of a mod over the base game, loaded as the server does.
model::StringTable load_tables(const std::map<std::string, std::string>& base,
                               const std::map<std::string, std::string>& mod) {
    const auto read = [&](const std::string& path) -> std::optional<Bytes> {
        for (const auto* files : {&mod, &base}) {
            const auto it = files->find(path);
            if (it != files->end()) {
                return Bytes(it->second.begin(), it->second.end());
            }
        }
        return std::nullopt;
    };
    return codec::legacy::load_string_tables(read, "us", nullptr);
}

const std::map<std::string, std::string> kBase = {
    {"mod:Specs/metastrings.xml", R"(<meta><file name="lang:hints.xml"/></meta>)"},
    {"mod:Lang/us/hints.xml",
     R"(<strings><string name="FHint_25">Reported</string><string name="BASE_ONLY">Base text</string></strings>)"},
};

// A mod with its own manifest, its own table listed after the base game's, and a caller table.
const std::map<std::string, std::string> kMod = {
    {"mod:Specs/metastrings.xml",
     R"(<meta><file name="lang:hints.xml"/><file name="mod:Strings/hints.xml"/>
        <file name="mod:Lang/de/supervevents.xml"/></meta>)"},
    {"mod:Strings/hints.xml", R"(<strings><string name="FHint_25">Nahlaseno bylo</string></strings>)"},
    {"mod:Lang/de/supervevents.xml",
     R"(<strings><string name="mod:Lang/de/Melder/EVENT_FEU1">Maly pozar</string></strings>)"},
};

std::int64_t call_int(LegacyScriptHost& host, ScriptId sid, const char* fn) {
    auto r = host.call_function(sid, fn);
    REQUIRE_MESSAGE(r, fn);
    REQUIRE(std::holds_alternative<std::int64_t>(*r));
    return std::get<std::int64_t>(*r);
}

// A host with a car named "car" and the given tables behind the script's text lookup.
struct Rig {
    Simulation sim{SimSetup{}};
    vfs::Vfs vfs;
    std::unique_ptr<LegacyScriptHost> host;
    ScriptId sid = 0;

    explicit Rig(model::StringTable tables) {
        sim.execute(cmd::Spawn{ObjectKind::Vehicle, "car.e4p", "car", {0, 0, 0}, 0, PlayerId{1}});
        auto created = LegacyScriptHost::create(vfs);
        REQUIRE(created);
        host = std::move(*created);
        auto strings = std::make_shared<model::StringTable>(std::move(tables));
        host->set_game_string([strings](std::string_view key) -> std::optional<std::string> {
            if (const std::string* s = strings->find(key)) {
                return *s;
            }
            return std::nullopt;
        });
        host->set_simulation(&sim);
        auto loaded = host->load_source("message_texts_test.script", kScript);
        REQUIRE_MESSAGE(loaded, loaded.error().message);
        sid = *loaded;
    }
    ~Rig() { host->set_simulation(nullptr); }

    std::vector<std::string> texts(MessageKind kind) const {
        std::vector<std::string> out;
        for (const TextMessage& m : sim.messages()) {
            if (m.kind == kind) {
                out.push_back(m.text);
            }
        }
        return out;
    }
};

} // namespace

TEST_CASE("script texts: the ticker shows the text of a name, an unknown name as it is") {
    Rig rig(load_tables(kBase, kMod));
    CHECK(call_int(*rig.host, rig.sid, "Ticker") == 1);
    REQUIRE(rig.sim.messages().size() == 4);
    CHECK(rig.sim.messages()[0].text == "Nahlaseno bylo"); // the mod's entry, not "Reported"
    CHECK(rig.sim.messages()[0].color.y == doctest::Approx(0.5f));
    CHECK(rig.sim.messages()[1].text == "Base text");       // only the base game has it
    CHECK(rig.sim.messages()[2].text == "plain words");     // no entry: shown as it is
    CHECK(rig.sim.messages()[3].text == "Nahlaseno bylo");  // for one player
    CHECK(rig.sim.messages()[3].object != kNoObject);
}

TEST_CASE("script texts: without the mod the base game's entry is shown") {
    Rig rig(load_tables(kBase, {}));
    CHECK(call_int(*rig.host, rig.sid, "Ticker") == 1);
    REQUIRE(rig.sim.messages().size() == 4);
    CHECK(rig.sim.messages()[0].text == "Reported");
}

TEST_CASE("script texts: a caller's video shows its title, never its path") {
    Rig rig(load_tables(kBase, kMod));
    CHECK(call_int(*rig.host, rig.sid, "Videos") == 1);
    const auto lines = rig.texts(MessageKind::Ticker);
    // The titled video, and the same path with its extension; nothing for the others.
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "Maly pozar");
    CHECK(lines[1] == "Maly pozar");
}

TEST_CASE("script texts: hints, help windows, comments and ticker texts of the mission API") {
    Rig rig(load_tables(kBase, kMod));
    CHECK(call_int(*rig.host, rig.sid, "Windows") == 1);
    const auto windows = rig.texts(MessageKind::HintWindow);
    REQUIRE(windows.size() == 3);
    CHECK(windows[0] == "Nahlaseno bylo");
    CHECK(windows[1] == "Base text");
    CHECK(windows[2] == "Nahlaseno bylo");
    const auto ticker = rig.texts(MessageKind::Ticker);
    REQUIRE(ticker.size() == 2); // the comment without a title shows nothing
    CHECK(ticker[0] == "Maly pozar");
    CHECK(ticker[1] == "Nahlaseno bylo");
}

TEST_CASE("script texts: objective completion and reopening play the original supervisor keys") {
    Rig rig(load_tables(kBase, kMod));
    rig.sim.execute(cmd::SetMissionActive{true});
    CHECK(call_int(*rig.host, rig.sid, "Objective") == 1);
    const auto clips = rig.texts(MessageKind::Supervisor);
    REQUIRE(clips.size() == 2);
    CHECK(clips[0] == "FHint_25");
    CHECK(clips[1] == "BASE_ONLY");
    const auto ticker = rig.texts(MessageKind::Ticker);
    REQUIRE(ticker.size() == 2);
    CHECK(ticker[0] == "Nahlaseno bylo");
    CHECK(ticker[1] == "Base text");
}
