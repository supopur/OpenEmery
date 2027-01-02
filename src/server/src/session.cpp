#include "session.hpp"
#include "oe/sim/rotor.hpp"
#include "oe/sim/rules.hpp"
#include "oe/crash/script_errors.hpp"
#include "oe/script/script_report.hpp"

#include "oe/codec/audio/sound.hpp"
#include "oe/codec/legacy/collision.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/campaign.hpp"
#include "oe/codec/legacy/e4m.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/fire.hpp"
#include "oe/codec/legacy/freeplay.hpp"
#include "oe/codec/legacy/terrain_types.hpp"
#include "oe/codec/legacy/ui.hpp"
#include "oe/codec/legacy/units.hpp"
#include "oe/codec/legacy/vehicle_sizes.hpp"
#include "oe/codec/legacy/soundtracks.hpp"
#include "oe/codec/legacy/xml.hpp"
#include "oe/codec/native/rules.hpp"
#include "oe/codec/native/scene.hpp"
#include "oe/core/parallel.hpp"
#include "oe/core/text.hpp"
#include "oe/model/vehicle_type.hpp"
#include "oe/server/compat.hpp"
#include "oe/codec/native/mod_info.hpp"
#include "oe/server/map_source.hpp"
#include "oe/server/mod_config.hpp"
#include "oe/sim/vec.hpp"
#include "oe/vfs/path.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <random>
#include <string_view>
#include <unordered_map>

namespace oe::server {

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return s;
}

void Session::acknowledge(sim::ObjectId unit, const std::string& command) {
    const auto* prototype = simulation->unit(unit);
    if (!prototype || prototype->command_voice.empty()) return;
    const auto& voice = prototype->command_voice;
    const auto key = lower_ascii(command);
    // The US game supplies one female speaker, even for drivers with Sound=1.
    const std::string fallback = voice.starts_with("woman/") ? "woman/0" : "man/0";
    for (const auto* bank : {&voice, &fallback}) {
        const auto speaker = replies.find(*bank);
        if (speaker == replies.end()) continue;
        const auto reply = speaker->second.find(key);
        if (reply == speaker->second.end()) continue;
        const auto& choices = reply->second;
        simulation->execute(choices[simulation->next_sound_id() % choices.size()]);
        return;
    }
}

std::string Session::dispatch_siren(sim::ObjectId vehicle) const {
    auto authored = simulation->siren_sound(vehicle);
    if (!authored.empty() || sirens.empty()) return authored;
    const auto* unit = simulation->unit(vehicle);
    if (!unit) return {};
    const auto stock = codec::legacy::campaign_siren(unit->type);
    if (!stock.empty()) {
        const auto file = std::find(sirens.begin(), sirens.end(), stock);
        return file == sirens.end() ? std::string{} : *file;
    }
    // Preserve the fallback for wheeled land units without a known assignment.
    using model::MoverClass;
    if (unit->wheels <= 0 || unit->flying() || unit->mover_class == MoverClass::HeliLanding ||
        unit->mover_class == MoverClass::Boat || unit->mover_class == MoverClass::Ship) return {};
    return sirens[static_cast<std::uint32_t>(unit->type) % sirens.size()];
}

namespace {

namespace vt = model::vehicle_type;

// An entry point that takes every kind of vehicle.
bool any_vehicle(const Entry& e) {
    return e.vehicle_type == 0 || e.vehicle_type == static_cast<std::uint32_t>(vt::kAllSquadVehicles);
}

// The mods' joint scenes (docs/sim.md "Joint scenes"), lowest first; none without a file.
std::vector<model::SceneDef> load_scenes(const vfs::Vfs& vfs, std::vector<std::string>& notes) {
    const std::string name(codec::native::kSceneFile);
    const auto warn = [&](const std::string& text) {
        std::fprintf(stderr, "warning: %s\n", text.c_str());
        notes.push_back("warning: " + text);
    };
    const std::vector<vfs::LayerFile> files = vfs.read_layers(name);
    std::vector<codec::native::SceneLayer> layers;
    for (const vfs::LayerFile& file : files) {
        const std::string where = file.folder + "/" + name;
        if (!file.data) {
            warn(where + ": " + file.data.error().message);
            continue;
        }
        layers.push_back({where, {reinterpret_cast<const char*>(file.data->data()), file.data->size()}});
    }
    codec::native::SceneFile read = codec::native::read_scenes(layers);
    for (const std::string& warning : read.warnings) {
        warn(warning);
    }
    return std::move(read.scenes);
}

// The mods' rules (docs/modding/rules.md), written into the setup before the game starts; a later
// layer wins. An unknown name or a bad value only warns.
void load_rules(const vfs::Vfs& vfs, sim::SimSetup& setup, std::vector<std::string>& notes) {
    const std::string name(codec::native::kRulesFile);
    const auto warn = [&](const std::string& text) {
        std::fprintf(stderr, "warning: %s\n", text.c_str());
        notes.push_back("warning: " + text);
    };
    const std::vector<vfs::LayerFile> files = vfs.read_layers(name);
    std::vector<codec::native::RulesLayer> layers;
    for (const vfs::LayerFile& file : files) {
        const std::string where = file.folder + "/" + name;
        if (!file.data) {
            warn(where + ": " + file.data.error().message);
            continue;
        }
        layers.push_back({where, {reinterpret_cast<const char*>(file.data->data()), file.data->size()}});
    }
    const codec::native::RulesFile read = codec::native::read_rules(layers);
    for (const std::string& warning : read.warnings) {
        warn(warning);
    }
    for (const codec::native::RuleSetting& s : read.settings) {
        const auto rule = sim::find_rule(s.name);
        if (!rule) {
            warn(s.where + ": no rule named '" + s.name + "'");
            continue;
        }
        const auto value = static_cast<float>(s.value);
        if ((s.boolean && sim::rule_table()[*rule].type != sim::RuleType::Bool) ||
            !sim::valid_rule_value(*rule, value)) {
            warn(s.where + ": bad value for '" + s.name + "' (docs/modding/rules.md)");
            continue;
        }
        sim::write_rule(setup, *rule, value);
    }
}

const std::vector<std::string>& compat_list(const model::CompatRules& rules, const char* key) {
    static const std::vector<std::string> kNone;
    const auto it = rules.lists.find(key);
    return it == rules.lists.end() ? kNone : it->second;
}

// Transport places a prototype and the seat table leave open (compat.toml).
void apply_default_transports(model::UnitPrototype& unit,
                              const std::map<std::int32_t, std::int32_t>& places) {
    if (unit.person || unit.transports >= 0) return;
    if (const auto it = places.find(unit.type); it != places.end()) unit.transports = it->second;
}

float sample_duration(const vfs::Vfs& vfs, const std::string& path) {
    const auto bytes = vfs.read(path);
    if (!bytes) return 0.f;
    const auto info = codec::audio::probe_sound(*bytes);
    if (!info || !info->sample_rate) return 0.f;
    return static_cast<float>(info->frames) / static_cast<float>(info->sample_rate);
}

sim::RotorSamples rotor_samples(const vfs::Vfs& vfs, const model::CompatRules& rules, bool technical) {
    const auto duration = [&](sim::RotorClip clip) {
        return sample_duration(vfs, sim::rotor_path(rules, technical, clip));
    };
    return {duration(sim::RotorClip::Start), duration(sim::RotorClip::Loop), duration(sim::RotorClip::Stop)};
}

// Cache durations once. The server sends only a path and timing, as for script sounds.
void load_campaign_audio(const vfs::Vfs& vfs, Session& session) {
    for (const std::string& path : compat_list(session.compat, "campaign_sirens")) {
        if (vfs.exists(path)) session.sirens.push_back(path);
    }
    const auto bytes = vfs.read("Specs/audiocommands.xml");
    if (!bytes) return;
    const auto samples = codec::legacy::read_command_samples(*bytes);
    if (!samples) return;
    for (const std::string& bank : compat_list(session.compat, "campaign_voice_banks")) {
        auto& replies = session.replies[bank];
        std::unordered_map<std::string, float> lengths;
        for (const auto& [name, file] : *samples) {
            const auto path = script::voice_file(vfs, "Audio/FX/voices/" + bank + "/" + file);
            if (path.empty()) continue;
            auto [it, added] = lengths.try_emplace(path, 0.0f);
            if (added) {
                if (const auto data = vfs.read(path)) {
                    const auto info = codec::audio::probe_sound(*data);
                    if (info && info->sample_rate)
                        it->second = static_cast<float>(info->frames) / static_cast<float>(info->sample_rate);
                }
            }
            if (it->second > 0)
                replies[lower_ascii(name)].push_back({path, {}, false, false, it->second, {}});
        }
    }
}

// BFERF and KH make their crews from the Squad<n> entries of Strings/Command_childs.xml
// (docs/legacy/alarm.md): candidates for the --squad crew besides the catalogue.
std::vector<std::string> mod_crew(const vfs::Vfs& vfs) {
    std::vector<std::string> out;
    if (auto bytes = vfs.read("mod:Strings/Command_childs.xml")) {
        model::StringTable table;
        if (codec::legacy::read_string_table(*bytes, table)) {
            for (int n = 1; n < 200; ++n) {
                if (const std::string* p = table.find("Squad" + std::to_string(n)); p && !p->empty()) {
                    out.push_back(*p);
                }
            }
        }
    }
    return out;
}

// The squad's units: the first of the catalogue (in list order) that the mod itself
// provides and that fit, else those of compat.toml (the base game's).
Squad choose_squad(const vfs::Vfs& vfs, const sim::SimSetup& setup, const model::UnitCatalog& catalog,
                   const std::vector<std::string>& crew, const model::CompatSquad& fallback) {
    Squad squad{fallback.engine, fallback.ambulance, fallback.helicopter, fallback.firefighter,
                fallback.paramedic};
    auto own = [&](const std::string& prototype) {
        // An exported mod has the native file in place of the `.e4p`.
        for (const std::string& file : codec::legacy::prototype_file_names(prototype)) {
            vfs::ReadInfo info;
            if (vfs.read_raw(file, &info)) {
                return info.mount_name != "base";
            }
        }
        return false;
    };
    auto unit = [&](const std::string& prototype) -> const model::UnitPrototype* {
        const auto it = setup.units.find(lower_ascii(prototype));
        return it != setup.units.end() ? &it->second : nullptr;
    };
    auto pick = [&](std::string& out, model::Service service, bool vehicle, auto&& fits) {
        if (!vehicle) { // the mod's own crew list first: its alarm scripts make these
            for (const auto& p : crew) {
                const model::UnitPrototype* u = unit(p);
                if (u && fits(*u) && own(p)) {
                    out = p;
                    return;
                }
            }
        }
        for (const auto& c : catalog.units) {
            if (c.prototype.empty() || c.service != service || c.vehicle != vehicle) {
                continue;
            }
            const model::UnitPrototype* u = unit(c.prototype);
            if (u && fits(*u) && own(c.prototype)) {
                out = c.prototype;
                return;
            }
        }
    };
    pick(squad.engine, model::Service::Fire, true, [](const model::UnitPrototype& u) {
        return !u.flying() && (u.carries & model::kEquipFireHose) && u.passengers > 0;
    });
    pick(squad.ambulance, model::Service::Ambulance, true,
         [](const model::UnitPrototype& u) { return !u.flying() && u.type == vt::kAmbulanceRtw; });
    pick(squad.helicopter, model::Service::Ambulance, true,
         [](const model::UnitPrototype& u) { return u.flying() && u.type == vt::kAmbulanceRhc; });
    if (squad.helicopter == fallback.helicopter) { // mods' rescue helicopters are often typed otherwise
        pick(squad.helicopter, model::Service::Ambulance, true,
             [](const model::UnitPrototype& u) { return u.flying() && u.passengers > 0; });
    }
    pick(squad.firefighter, model::Service::Fire, false, [](const model::UnitPrototype& u) {
        return u.person && u.person->squad_type == 1 && !u.person->paramedic_team;
    });
    // The paramedic: an ambulance squad member (squad type 3) that treats. The base
    // paramedic_single treats with "Heal"; BFERF's and KH's medics treat with the
    // emergency case they fetch (GetEmcase), so that counts too.
    pick(squad.paramedic, model::Service::Ambulance, false, [](const model::UnitPrototype& u) {
        const bool treats = std::any_of(u.commands.begin(), u.commands.end(), [](const std::string& c) {
            const std::string l = lower_ascii(c);
            return l.find("heal") != std::string::npos || l.find("treat") != std::string::npos ||
                   l == "getemcase";
        });
        return u.person && u.person->squad_type == 3 && !u.person->paramedic_team && !u.person->rescue_dog &&
               treats;
    });
    return squad;
}

// Called units arrive at an entry point and leave at an exit (docs/formats/e4m.md,
// "Entry points"). Each entry has a medium (0 land, 1 water, 2 air) and an optional
// VehicleType (or VT_ALL_SQUAD_VEHICLES for any); exits have `exit` set (offset 4) or distance <= 0.
// When multiple entries match the same tier, pick the one farthest from the playable
// area's centre.
void choose_entries(const model::Map& map, Vec3 centre, sim::SimSetup& setup, Session& session) {
    const auto dist = [](Vec3 a, Vec3 b) { return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z); };
    const auto points = codec::legacy::map_entry_points(map);
    session.entries.clear();
    for (const auto& p : points) {
        if (p.exit || p.distance < 1) {
            continue;
        }
        const float length = std::hypot(p.direction.x, p.direction.y);
        if (length <= 0.5f) {
            continue;
        }
        using sim::operator+;
        using sim::operator*;
        const Vec3 direction{p.direction.x / length, p.direction.y / length, 0};
        session.entries.push_back(
            {p.position, direction, p.position + direction * p.distance, p.medium, p.vehicle_type});
    }
    const auto pick_farthest = [&](auto pred) -> std::optional<Entry> {
        const Entry* best = nullptr;
        for (const Entry& e : session.entries) {
            if (pred(e) && (!best || dist(e.position, centre) > dist(best->position, centre))) {
                best = &e;
            }
        }
        return best ? std::optional<Entry>(*best) : std::nullopt;
    };
    session.entry = pick_farthest([](const Entry& e) {
        return e.medium == 0 && any_vehicle(e);
    });
    if (!session.entry) {
        session.entry = pick_farthest([](const Entry& e) { return e.medium == 0; });
    }
    if (!session.entry) {
        session.entry = pick_farthest([](const Entry& e) { return e.medium != 1; });
    }
    if (!session.entry) {
        session.entry = pick_farthest([](const Entry&) { return true; });
    }
    const Vec3 ref = session.entry ? session.entry->position : centre;
    const auto pick_exit = [&](auto pred) -> const model::MapEntryPoint* {
        const model::MapEntryPoint* best = nullptr;
        for (const auto& p : points) {
            if (pred(p) && (!best || dist(p.position, ref) < dist(best->position, ref))) {
                best = &p;
            }
        }
        return best;
    };
    const auto departure = [&](std::uint32_t medium) -> std::optional<Vec3> {
        if (const auto* p = pick_exit([&](const auto& e) { return e.exit && e.medium == medium; }))
            return p->position;
        if (const auto e = pick_farthest([&](const Entry& entry) { return entry.medium == medium; }))
            return e->position;
        return std::nullopt;
    };
    setup.water_base = departure(1);
    setup.air_base = departure(2);
    const model::MapEntryPoint* exit = pick_exit([](const auto& p) { return p.exit && p.medium == 0; });
    if (!exit) {
        exit = pick_exit([](const auto& p) { return p.distance <= 0 && p.medium == 0; });
    }
    if (!exit) {
        exit = pick_exit([](const auto& p) { return p.exit || p.distance <= 0; });
    }
    if (exit && !setup.base) {
        setup.base = exit->position;
    }
}

// Materials, the fire parts of prototypes and the map's FireObjects.
void prepare_fire(const vfs::Vfs& vfs, const model::Map& map, Session& session, sim::SimSetup& setup) {
    if (auto base_xml = vfs.read("base:Specs/materials.xml")) {
        if (auto m = codec::legacy::read_fire_materials(*base_xml)) {
            session.base_materials = std::move(m->materials);
        }
    }
    if (auto xml = vfs.read("Specs/materials.xml")) {
        if (auto m = codec::legacy::read_fire_materials(*xml)) {
            session.materials = std::move(m->materials);
        } else {
            session.notes.push_back("Specs/materials.xml: " + m.error().message);
        }
    }
    const codec::legacy::FileReader read = [&vfs](const std::string& p) -> std::optional<Bytes> {
        auto data = vfs.read(p);
        return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
    };
    setup.fire.materials = session.materials ? &*session.materials : nullptr;
    setup.fire.base_materials = session.base_materials ? &*session.base_materials : nullptr;
    setup.fire.prototypes = codec::legacy::fire_prototypes(read, map);
    setup.initial_fires = codec::legacy::initial_fires(map, setup.fire.prototypes);
    setup.fire.map_fires = codec::legacy::map_fire_objects(map);
    session.notes.push_back(
        "fire: " + std::to_string(session.materials ? session.materials->materials.size() : 0) +
        " materials, " + std::to_string(setup.fire.prototypes.size()) + " prototypes, " +
        std::to_string(setup.fire.map_fires.size()) + " map fires");
}

// Every command script of the game and the mod (Scripts/Game/Command/, a mod's file
// replacing the game's of the same path), as the original loads them at the start.
// `game_string` answers Game::GetGameString. It is set before the first script loads: the
// constructors run while their file loads, and KH's alarm buttons take their group from a game
// string there (FOXA_<vehicle>: SetGroupID(12345 + "<vehicle>_int")). Without the texts every
// button of a station fell into one group, and the bar showed one button per station.
void load_command_scripts(const vfs::Vfs& vfs, const ServerOptions& options, Session& session,
                          std::function<std::optional<std::string>(std::string_view)> game_string) {
    script::LegacyScriptHost::Options host_options;
    host_options.map_exists = [&vfs](std::string_view path) { return map_exists(vfs, path); };
    // CINT reports some complaints about the API dictionary while it starts; those are
    // not about the command scripts, so only messages after the start are shown.
    auto started = std::make_shared<bool>(false);
    // Mods ship scripts the original had already preprocessed (BFERF: most of them): one
    // count in the summary, each only with OE_VIEWER_VERBOSE.
    auto preprocessed = std::make_shared<std::size_t>(0);
    const bool verbose = std::getenv("OE_VIEWER_VERBOSE") != nullptr;
    host_options.log_missing_data_keys = verbose;
    host_options.slow_call_log = options.log;
    host_options.engine = true;
    host_options.native_log = options.log;
    host_options.on_message = [started, preprocessed, verbose, log = options.log,
                               last = session.script_log](const script::ScriptMessage& m) {
        if (!*started) {
            return;
        }
        if (m.severity == script::ScriptMessage::Severity::Log) {
            last->text = m.text;
            ++last->seq;
        }
        if (m.text.starts_with("the file holds a script the original engine had already preprocessed")) {
            ++*preprocessed;
            if (!verbose) {
                return;
            }
        }
        static constexpr const char* kSeverity[] = {"error", "warning", "log"};
        log("script " + std::string(kSeverity[static_cast<int>(m.severity)]) + ": " + m.file + ":" +
            std::to_string(m.line) + ": " + m.text);
    };
    crash::begin_script_errors();
    host_options.on_error = [started](const script::ScriptMessage& m, const std::string& running,
                                      const std::function<std::string()>& source) {
        if (*started) {
            std::string text = m.text;
            if (text.starts_with("Error: ")) {
                text.erase(0, 7);
            }
            crash::script_error({m.file, m.line, std::move(text), running, {}},
                                [&] { return crash::code_around(source(), m.line); });
        }
    };
    auto host = script::LegacyScriptHost::create(vfs, std::move(host_options));
    if (!host) {
        session.notes.push_back("command scripts: " + host.error().message);
        return;
    }
    session.scripts = std::move(*host);
    session.scripts->set_game_string(std::move(game_string));
    *started = true;
    if (!options.script_calls.empty()) {
        script::start_call_log(options.script_calls, options.script_calls_all);
    }
    if (!options.script_report.empty()) {
        script::start_report(options.script_report);
    }
    const auto t0 = std::chrono::steady_clock::now();
    std::size_t files = 0, failed = 0;
    constexpr std::string_view kCommandDir = "scripts/game/command/";
    for (const auto& path : vfs.list()) {
        const std::string folded = lower_ascii(path);
        if (!folded.starts_with(kCommandDir) || !folded.ends_with(".script")) {
            continue;
        }
        const std::string_view rel = std::string_view(folded).substr(kCommandDir.size());
        if (rel.starts_with("disabled/") || rel.starts_with("old/")) {
            continue;
        }
        ++files;
        if (!session.scripts->load(path)) {
            ++failed;
        }
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    char line[200];
    std::snprintf(line, sizeof line,
                  "command scripts: %zu files (%zu preprocessed by the original), %zu commands, %zu failed, "
                  "loaded in %.0f ms",
                  files, *preprocessed, session.scripts->commands().size(), failed, ms);
    session.notes.push_back(line);
}

// The mods' startup scripts: every file directly in Scripts/OpenEmery/ (docs/modding/openemery-api.md
// "Startup scripts"), in the order the mounted files list them. The original engine never looks there.
void load_startup_scripts(const vfs::Vfs& vfs, Session& session) {
    constexpr std::string_view kFolder = "scripts/openemery/";
    for (const auto& path : vfs.list()) {
        const std::string folded = lower_ascii(path);
        if (!folded.starts_with(kFolder) || !folded.ends_with(".script") ||
            folded.find('/', kFolder.size()) != std::string::npos) {
            continue;
        }
        if (const auto id = session.scripts->load(path)) {
            session.startup_scripts.push_back(*id);
        } else {
            session.notes.push_back("startup script " + path + ": " + id.error().message);
        }
    }
    session.run_startup_scripts();
}

// ServerOptions::random_seed: what this game's random choices start from.
std::uint32_t game_seed(const ServerOptions& options, const sim::SimSetup& setup) {
    if (options.random_seed != 0) {
        return options.random_seed;
    }
    if (const char* text = std::getenv("OE_SEED")) {
        if (const auto value = static_cast<std::uint32_t>(std::strtoul(text, nullptr, 10))) {
            return value;
        }
    }
    if (setup.freeplay_params && setup.freeplay_params->seed != 0) {
        return setup.freeplay_params->seed;
    }
    const std::uint32_t fresh = std::random_device{}();
    return fresh != 0 ? fresh : 1u;
}

int callout_service(std::string_view cat) {
    if (cat == "ems" || cat == "rescue" || cat == "medical") return 1;
    if (cat == "police" || cat == "demo") return 2;
    return 0;
}

// KH's call manager (and mods built on it) declares each callout as
// `AddCallToList(id, service, ...); // name` with FOXCMInsertCall, or
// `RegisterCall("name", ..., "cat", ...)` / `OECallout::Register("name", ..., "cat", ...)`.
std::vector<net::Callout> read_callouts(const vfs::Vfs& vfs, const script::LegacyScriptHost& scripts,
                                        const sim::CalloutTable& callouts) {
    std::vector<net::Callout> out;
    const auto bytes = vfs.read("Scripts/Game/Command/FOXCallManager.script");
    if (bytes && scripts.find_command("FOXCMInsertCall")) {
        const std::string text = oe::text::decode_legacy_text(*bytes);
        for (std::size_t start = 0; start < text.size();) {
            std::size_t end = text.find('\n', start);
            end = end == std::string::npos ? text.size() : end;
            std::string line = text.substr(start, end - start);
            start = end + 1;
            const std::size_t call = line.find("AddCallToList(");
            if (call == std::string::npos || call > line.find("//")) {
                continue;
            }
            net::Callout callout;
            if (std::sscanf(line.c_str() + call, "AddCallToList( %d , %d", &callout.id, &callout.service) != 2) {
                continue; // (the function's own declaration)
            }
            if (const std::size_t comment = line.find("//", call); comment != std::string::npos) {
                callout.name = line.substr(comment + 2);
                callout.name.erase(0, callout.name.find_first_not_of(" \t"));
                callout.name.erase(callout.name.find_last_not_of(" \t\r") + 1);
            }
            out.push_back(std::move(callout));
        }
        if (!out.empty()) {
            return out;
        }
    }
    for (const auto& t : callouts.types()) {
        out.push_back({static_cast<std::int32_t>(out.size() + 1), callout_service(t.category), t.name});
    }
    if (!out.empty() || !bytes) {
        return out;
    }
    const std::string text = oe::text::decode_legacy_text(*bytes);
    for (std::size_t start = 0; start < text.size();) {
        std::size_t end = text.find('\n', start);
        end = end == std::string::npos ? text.size() : end;
        std::string_view line(text.data() + start, end - start);
        start = end + 1;
        const std::size_t comment = line.find("//");
        if (comment != std::string_view::npos) line = line.substr(0, comment);
        auto call = line.find("RegisterCall(");
        if (call == std::string_view::npos) call = line.find("OECallout::Register(");
        if (call == std::string_view::npos) continue;
        const auto q1 = line.find('"', call);
        const auto q2 = q1 == std::string_view::npos ? q1 : line.find('"', q1 + 1);
        const auto q3 = q2 == std::string_view::npos ? q2 : line.find('"', q2 + 1);
        const auto q4 = q3 == std::string_view::npos ? q3 : line.find('"', q3 + 1);
        if (q4 == std::string_view::npos) continue;
        const std::string name(line.substr(q1 + 1, q2 - q1 - 1));
        const std::string_view cat = line.substr(q3 + 1, q4 - q3 - 1);
        out.push_back({static_cast<std::int32_t>(out.size() + 1), callout_service(cat), name});
    }
    return out;
}

// A mod may share its regular files between both maps. Only prefer the Deluxe
// spelling within a layer: the base game's _d settings must not mask the mod's.
const char* deluxe_file(const vfs::Vfs& vfs, std::initializer_list<const char*> paths) {
    for (std::size_t n = vfs.mount_count(); n > 0; --n) {
        for (const char* path : paths) {
            if (vfs.mount(n - 1).find(vfs::fold_case(path))) return path;
        }
    }
    return *paths.begin();
}

// Prefer the mod's multiplayer entry point. Mods with just the regular free play
// script can still populate stations and check Game::IsMultiplayer in OnLoad.
void start_free_play(const vfs::Vfs& vfs, Session& session, bool challenge, bool deluxe) {
    const char* path = "Scripts/Game/Mission/fp_freeplay.script";
    if (deluxe) {
        constexpr auto kDeluxe = "Scripts/Game/Mission/fp_dfreeplay.script";
        path = challenge ? deluxe_file(vfs, {"Scripts/Game/Mission/fp_challenge.script", kDeluxe, path})
                         : deluxe_file(vfs, {kDeluxe, path});
    }
    if (session.simulation->is_multiplayer()) {
        constexpr auto kChallenge = "Scripts/Game/Mission/mp_challenge.script";
        constexpr auto kMultiplayer = "Scripts/Game/Mission/mp_freeplay.script";
        if (challenge && vfs.exists(kChallenge)) {
            path = kChallenge;
        } else if (vfs.exists(kMultiplayer)) {
            path = kMultiplayer;
        }
    }
    if (!vfs.exists(path)) {
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (const auto started = session.scripts->start_mission(path); !started) {
        session.notes.push_back("free play script: " + started.error().message);
        return;
    }
    session.free_play = true;
    session.callouts = read_callouts(vfs, *session.scripts, session.simulation->callouts());
    if (!session.callouts.empty()) {
        session.notes.push_back(std::to_string(session.callouts.size()) +
                                " callouts in the debug HUD (F12, Sim/Callouts)");
    }
    char line[80];
    std::snprintf(line, sizeof line, "free play script: OnLoad ran in %.0f ms",
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    session.notes.push_back(line);
}

// A collapse the original runs itself at a mission's start (compat.toml, [[collapse]]). The
// simplified physics scene lacks the surfaces that deflect the falling pieces, so they start with
// their outward motion; Jolt and the mission handle contacts, forces and ignition.
void start_collapse(sim::Simulation& sim, const model::CompatCollapse& scene) {
    constexpr float kGravity = 981; // world units per second squared
    const auto& world = sim.world();
    const auto has_part = [&world](std::uint32_t slot, const std::string& part) {
        return lower_ascii(world.prototype(slot)).find(part) != std::string::npos;
    };
    const auto trigger = world.find_by_name(scene.trigger);
    if (!trigger || !has_part(world.slot(trigger), scene.trigger_prototype)) return;
    const auto victim = scene.victim.empty() ? sim::kNoObject : world.find_by_name(scene.victim);
    using P = sim::PhysicsValue;
    const auto body = [&](sim::ObjectId id, P field, float value, Vec3 vec = {}) {
        sim.execute(sim::cmd::SetPhysics{id, field, value, vec});
    };
    if (victim) {
        body(victim, P::Enabled, 1);
        body(victim, P::NoResponse, 1);
    }
    for (std::uint32_t slot = 0; slot < world.size(); ++slot) {
        if (world.name(slot) != scene.debris || !has_part(slot, scene.debris_prototype)) continue;
        const auto id = world.id(slot);
        const bool at_trigger =
            !scene.at_trigger_prototype.empty() && has_part(slot, scene.at_trigger_prototype);
        const auto target = world.position(world.slot(at_trigger || !victim ? trigger : victim));
        const auto start = world.position(slot);
        const float fall = std::sqrt(2.f * std::max(1.f, start.z - target.z) / kGravity);
        // Register changing transforms for interpolation on clients.
        sim.execute(sim::cmd::SetPosition{id, start});
        body(id, P::Simulating, 1);
        body(id, P::Frozen, 1);
        body(id, P::ContactCallback, 1);
        body(id, P::Velocity, 0, {(target.x - start.x) / fall, (target.y - start.y) / fall, 0});
    }
    sim.execute(sim::cmd::SetPosition{trigger, world.position(world.slot(trigger))});
    body(trigger, P::Simulating, 1);
    sim.execute(sim::cmd::Ignite{trigger, {}, 0});
}

// The campaign's mission for the map, if it has one.
std::optional<model::CampaignMission> campaign_mission(const vfs::Vfs& vfs, const std::string& map,
                                                       std::vector<std::string>& notes) {
    const auto campaign = codec::load_campaign([&](std::string_view path) { return vfs.read(path); });
    if (!campaign) {
        notes.push_back(campaign.error().message);
        return std::nullopt;
    }
    if (!*campaign) return std::nullopt;
    const model::CampaignMission* mission = (*campaign)->find_by_map(map);
    return mission ? std::optional<model::CampaignMission>(*mission) : std::nullopt;
}

// Free play settings of the mod: parameters, event definitions, and starting budget.
std::optional<model::FreeplayParams> load_freeplay_params(const vfs::Vfs& vfs, std::string_view map_file,
                                                          bool challenge, bool deluxe,
                                                          std::vector<std::string>& notes) {
    const char* path = "Specs/fp_params_endless.xml";
    if (deluxe) {
        constexpr auto kEndless = "Specs/fp_params_endless_d.xml";
        path = challenge ? deluxe_file(vfs, {"Specs/fp_params_challenge_d.xml",
                                             "Specs/fp_params_challenge.xml", kEndless, path})
                         : deluxe_file(vfs, {kEndless, path});
    } else if (challenge) {
        path = map_file.starts_with("mp_") ? "Specs/fp_params_challenge_mp.xml" : "Specs/fp_params_challenge.xml";
    } else if (map_file.starts_with("mp_freeplay")) {
        path = "Specs/fp_params_endless_mp.xml";
    } else if (map_file.find("_d.") != std::string_view::npos) {
        path = "Specs/fp_params_endless_d.xml";
    }
    auto bytes = vfs.read(path);
    if (!bytes && std::string_view(path) != "Specs/fp_params_endless.xml") {
        path = "Specs/fp_params_endless.xml";
        bytes = vfs.read(path);
    }
    if (!bytes) {
        return std::nullopt;
    }
    auto parsed = codec::legacy::read_freeplay_params(*bytes);
    if (!parsed) {
        notes.push_back(std::string(path) + ": " + parsed.error().message);
        return std::nullopt;
    }
    // The rescue reward and the events' scores are only in the master file
    // (docs/legacy/freeplay.md, "Money"); the mode's own values win.
    if (auto master_bytes = vfs.read("Specs/freeplayparameters.xml")) {
        if (auto master = codec::legacy::read_freeplay_params(*master_bytes)) {
            if (!parsed->injured_saved_reward) {
                parsed->injured_saved_reward = master->injured_saved_reward;
            }
            parsed->event_scores.merge(master->event_scores);
        } else {
            notes.push_back("Specs/freeplayparameters.xml: " + master.error().message);
        }
    }
    return *parsed;
}

// The vehicles owned when free play starts (Specs/freeplaybase*.xml, the mode's file as for the
// parameters: _mp for multiplayer, _d for Deluxe maps). None: the mod has no file.
std::optional<std::vector<model::FreeplayBaseVehicle>> load_freeplay_base(const vfs::Vfs& vfs,
                                                                          std::string_view map_file,
                                                                          bool deluxe,
                                                                          std::vector<std::string>& notes) {
    const char* path = "Specs/freeplaybase.xml";
    if (deluxe) {
        path = deluxe_file(vfs, {"Specs/freeplaybase_d.xml", path});
    } else if (map_file.starts_with("mp_")) {
        path = "Specs/freeplaybase_mp.xml";
    } else if (map_file.find("_d.") != std::string_view::npos) {
        path = "Specs/freeplaybase_d.xml";
    }
    auto bytes = vfs.read(path);
    if (!bytes && std::string_view(path) != "Specs/freeplaybase.xml") {
        path = "Specs/freeplaybase.xml";
        bytes = vfs.read(path);
    }
    if (!bytes) {
        return std::nullopt;
    }
    auto parsed = codec::legacy::read_freeplay_base(*bytes);
    if (!parsed) {
        notes.push_back(std::string(path) + ": " + parsed.error().message);
        return std::nullopt;
    }
    return std::move(*parsed);
}

} // namespace

std::optional<Entry> Session::entry_for(const std::string& prototype) const {
    if (entries.empty()) {
        return entry;
    }
    std::uint32_t target_medium = 0;
    std::int32_t target_type = 0;
    if (const auto it = unit_roles.find(lower_ascii(prototype)); it != unit_roles.end()) {
        const auto mc = it->second.movement;
        target_type = it->second.type;
        if (mc == model::MoverClass::Boat || mc == model::MoverClass::Ship) {
            target_medium = 1;
        } else if (mc == model::MoverClass::Airplane || mc == model::MoverClass::HeliLanding) {
            target_medium = 2;
        }
    }
    const auto dist = [this](Vec3 a) {
        return std::hypot(a.x - centre.x, a.y - centre.y, a.z - centre.z);
    };
    const auto pick = [&](auto pred) -> std::optional<Entry> {
        const Entry* best = nullptr;
        for (const Entry& e : entries) {
            if (pred(e) && (!best || dist(e.position) > dist(best->position))) {
                best = &e;
            }
        }
        return best ? std::optional<Entry>(*best) : std::nullopt;
    };
    if (target_type > 0) {
        if (auto match = pick([&](const Entry& e) {
                return e.medium == target_medium &&
                       e.vehicle_type == static_cast<std::uint32_t>(target_type);
            })) {
            return match;
        }
    }
    if (auto match = pick([&](const Entry& e) {
            return e.medium == target_medium && any_vehicle(e);
        })) {
        return match;
    }
    if (auto match = pick([&](const Entry& e) { return e.medium == target_medium; })) {
        return match;
    }
    if (target_medium == 0) {
        if (auto match = pick([](const Entry& e) {
                return e.medium != 1 && any_vehicle(e);
            })) {
            return match;
        }
        if (auto match = pick([](const Entry& e) { return e.medium != 1; })) {
            return match;
        }
    }
    return entry;
}

Result<std::unique_ptr<Session>> Session::create(const vfs::Vfs& vfs, const ServerOptions& options) {
    auto map = read_map(vfs, options.map);
    if (!map) {
        return map.error();
    }
    auto session = std::make_unique<Session>();
    const codec::legacy::FileReader read = [&vfs](const std::string& p) -> std::optional<Bytes> {
        auto data = vfs.read(p);
        return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
    };
    model::CompatRules& compat = session->compat;
    compat = load_compat(vfs, [&](const std::string& text) {
        session->notes.push_back(text);
        options.log("server: " + text);
    });
    // Not given (a mod's own segment): the length of its model.
    if (compat.bridge_segment_length <= 0 && !compat.bridge_segment.empty()) {
        const auto box = codec::legacy::prototype_model_bounds(read, compat.bridge_segment);
        if (box && box->max.x - box->min.x > 1) compat.bridge_segment_length = box->max.x - box->min.x;
    }
    if (auto xml = vfs.read("Specs/terrain.xml")) {
        if (auto types = codec::legacy::read_terrain_types(*xml)) {
            session->terrain_types = std::move(*types);
        } else {
            session->notes.push_back("Specs/terrain.xml: " + types.error().message);
        }
    }
    sim::SimSetup setup;
    setup.compat = compat;
    if (const auto text = vfs.read("mod:mod.toml")) { // what a script's OEUI::ShowPart starts from
        if (const auto info = codec::native::read_mod_info({reinterpret_cast<const char*>(text->data()), text->size()})) {
            setup.interface_parts = info->game_interface.parts;
        }
    }
    const auto load_rotor = [&](bool technical) {
        const std::string key = technical ? "technical_rotor_samples" : "rotor_samples";
        if (const auto it = compat.lists.find(key); it != compat.lists.end() && it->second.size() != 3)
            session->notes.push_back("[lists]." + key + " needs start, loop and stop sounds. Using defaults.");
        const auto samples = rotor_samples(vfs, compat, technical);
        const auto check = [&](sim::RotorClip clip, float length) {
            if (!(length > 0))
                session->notes.push_back("Cannot load rotor sound " + sim::rotor_path(compat, technical, clip));
        };
        check(sim::RotorClip::Start, samples.start);
        check(sim::RotorClip::Loop, samples.loop);
        check(sim::RotorClip::Stop, samples.stop);
        return samples;
    };
    setup.rotor = load_rotor(false);
    setup.technical_rotor = load_rotor(true);
    const auto effect_sound = [&](const std::string& key, std::string& path) {
        const auto it = compat.lists.find(key);
        if (it != compat.lists.end()) {
            if (it->second.empty()) return 0.f;
            if (it->second.size() == 1)
                path = it->second.front();
            else
                session->notes.push_back("[lists]." + key + " needs one sound. Using the default.");
        }
        const float seconds = sample_duration(vfs, path);
        if (!(seconds > 0) && it != compat.lists.end())
            session->notes.push_back("Cannot load [lists]." + key + " sound " + path);
        return seconds;
    };
    setup.crossing_bell_seconds = effect_sound("crossing_bell", setup.crossing_bell);
    setup.scout_laptop_seconds = effect_sound("scout_laptop", setup.scout_laptop);
    constexpr auto buoy = "mod:Prototypes/Objects/Misc/buoy01.e4p";
    if (vfs.exists(buoy)) setup.dive_marker = buoy;
    setup.dive_seconds = effect_sound("dive_sound", setup.dive_sound);
    setup.splash_seconds = effect_sound("splash_sound", setup.splash_sound);
    setup.gate_seconds = effect_sound("gate_motor", setup.gate_motor);
    auto profiles = codec::legacy::equipment_profiles(read, compat.deployed_jumppad, compat.packed_jumppad);
    setup.jump_pad = std::move(profiles.jump_pad);
    setup.person_actions = profiles.actions;
    setup.terrain_types = session->terrain_types ? &*session->terrain_types : nullptr;
    setup.multiplayer = options.multiplayer;
    setup.traffic = options.traffic;
    setup.async_planning = true;
    setup.policy = options.policy;
    setup.control = options.control;
    setup.map_asset = options.map;
    auto logical_map = options.map;
    if (lower_ascii(logical_map).ends_with("/map.toml")) {
        logical_map.replace(logical_map.size() - 9, 9, ".oemap");
    }
    const auto slash = logical_map.find_last_of("/\\:");
    const std::string map_file =
        lower_ascii(slash == std::string::npos ? logical_map : logical_map.substr(slash + 1));
    setup.cameras = codec::legacy::map_cameras(*map);
    // Mods such as FUBMP ship multiplayer.e4m as the multiplayer free play entry.
    // Keep its actual path for loading, minimap, scripts and compatibility checks.
    const bool multiplayer_map =
        options.multiplayer && (map_file == "multiplayer.e4m" || map_file == "multiplayer.oemap");
    const std::string_view mode =
        multiplayer_map ? std::string_view{"mp_freeplay"} : std::string_view{map_file};
    const bool deluxe = is_deluxe_freeplay(options.map);
    const bool freeplay_map = deluxe || mode.starts_with("freeplay");
    setup.challenge = options.challenge || map_file.find("challenge") != std::string::npos;
    setup.freeplay = setup.challenge || freeplay_map || mode.starts_with("mp_freeplay");
    {
        auto footprints = codec::legacy::vehicle_footprints(read, *map);
        setup.vehicle_sizes = std::move(footprints.sizes);
        setup.vehicle_centers = std::move(footprints.centers);
    }
    // Shapes and interiors of every prototype the map places, read on all cores and put in place in
    // map order.
    struct Shapes {
        std::string key;
        const std::string* prototype;
        bool interior = false;
        std::vector<model::CollisionShape> collision;
        std::vector<sim::NavMesh::WalkMesh> parts;
        std::size_t invalid = 0;
    };
    std::vector<Shapes> shapes;
    std::unordered_map<std::string, std::size_t> shapes_of;
    for (const auto& object : map->objects) {
        std::string key = lower_ascii(object.prototype);
        if (key.empty()) {
            continue;
        }
        const auto [it, fresh] = shapes_of.try_emplace(key, shapes.size());
        if (fresh) {
            shapes.push_back({std::move(key), &object.prototype, false, {}, {}, 0});
        }
        shapes[it->second].interior |= object.kind == model::MapObjectKind::OpenHouse;
    }
    parallel_for(shapes.size(), [&](std::size_t i) {
        Shapes& s = shapes[i];
        const auto doc = codec::legacy::read_prototype_tree(read, *s.prototype);
        if (!doc) {
            return;
        }
        s.collision = codec::legacy::collision_shapes(*doc);
        if (s.interior) {
            for (const auto& part : codec::legacy::open_house_meshes(read, *doc)) {
                sim::NavMesh::WalkMesh wm;
                wm.vertices.reserve(part.mesh.vertices.size());
                for (const auto& v : part.mesh.vertices) {
                    wm.vertices.push_back(v.position);
                }
                wm.indices.reserve(part.mesh.triangles.size() * 3);
                for (const auto& t : part.mesh.triangles) {
                    wm.indices.push_back(t.vertices[0]);
                    wm.indices.push_back(t.vertices[1]);
                    wm.indices.push_back(t.vertices[2]);
                }
                wm.walkable = part.walkable;
                if (!wm.valid()) {
                    ++s.invalid;
                    continue;
                }
                s.parts.push_back(std::move(wm));
            }
        }
    }, 8);
    for (Shapes& s : shapes) {
        for (std::size_t i = 0; i < s.invalid; ++i) {
            session->notes.push_back("Ignoring invalid interior walk mesh in " + *s.prototype);
        }
        setup.collision.emplace(s.key, std::move(s.collision));
        if (!s.parts.empty()) {
            setup.interior_meshes.emplace(std::move(s.key), std::move(s.parts));
        }
    }
    setup.person_traits = codec::legacy::person_traits; // people a map places injured start so
    // Unit data (doors, seats, flying): the prototypes, with seats from Specs/vehicles.xml.
    std::unordered_map<std::string, std::pair<int, int>> seats;
    std::unordered_map<std::string, int> vehicle_speeds;
    if (auto xml = vfs.read("Specs/vehicles.xml")) {
        if (auto parsed = codec::legacy::read_vehicle_seats(*xml)) {
            seats = std::move(*parsed);
        } else {
            session->notes.push_back("Specs/vehicles.xml: " + parsed.error().message);
        }
        if (auto speeds = codec::legacy::read_vehicle_speeds(*xml)) {
            vehicle_speeds = std::move(*speeds);
        }
    }
    const std::optional<model::CampaignMission> mission =
        options.campaign && options.scripts ? campaign_mission(vfs, options.map, session->notes)
                                            : std::nullopt;
    session->catalog = codec::legacy::load_unit_catalog(vfs.list(), read, nullptr, mission ? mission->index : 0);
    const std::vector<std::string> crew = mod_crew(vfs);
    std::vector<std::string> more;
    for (const auto& u : session->catalog.units) {
        if (!u.prototype.empty()) {
            more.push_back(u.prototype);
            // Mods can define capacities only in the unit catalogue. Preserve explicit
            // vehicle specifications and the prototype overrides applied by unit_prototypes.
            if (u.vehicle && (u.space > 0 || u.load_space > 0)) {
                seats.try_emplace(lower_ascii(u.prototype), std::max(0, u.space), u.load_space);
            }
        }
    }
    more.insert(more.end(), crew.begin(), crew.end());
    const std::array squad_persons{compat.squad.firefighter, compat.squad.paramedic};
    for (const std::string& path : squad_persons) {
        if (!path.empty()) more.push_back(path);
    }
    if (!compat.deployed_jumppad.empty()) more.push_back(compat.deployed_jumppad);
    setup.units = codec::legacy::unit_prototypes(read, *map, seats, more, compat.rotor_animations);
    if (auto pad = setup.units.find(lower_ascii(compat.deployed_jumppad)); pad != setup.units.end())
        pad->second.jumppad = true;
    if (setup.freeplay) {
        const auto variants = [&](const std::string& key, const std::vector<std::string>& defaults,
                                  sim::SimSetup::SoundVariants& sounds) {
            const auto it = compat.lists.find(key);
            sounds.clear(); // only what loads: replaces the built-in defaults
            for (const auto& path : it == compat.lists.end() ? defaults : it->second) {
                if (const float seconds = sample_duration(vfs, path); seconds > 0)
                    sounds.emplace_back(path, seconds);
                else
                    session->notes.push_back("Cannot load [lists]." + key + " sound " + path);
            }
        };
        variants("demonstration_chants", {"mod:Audio/FX/misc/crowd01.wav", "mod:Audio/FX/misc/crowd02.wav"},
                 setup.demonstration_chants);
        variants("gas_explosions", {"mod:Audio/FX/destruction/explosion05.wav",
                                    "mod:Audio/FX/destruction/explosion06.wav"}, setup.gas_explosions);
        variants("bomb_explosions", {"mod:Audio/FX/destruction/explosion03.wav",
                                     "mod:Audio/FX/destruction/explosion04.wav"}, setup.bomb_explosions);
        for (const auto* key : {"house_robbers", "car_thieves"}) {
            const auto list = compat.lists.find(key);
            if (list == compat.lists.end() || list->second.empty()) {
                session->notes.push_back(std::string("No free play actors configured for [lists].") + key);
                continue;
            }
            const auto eligible = [&](const auto& item) {
                return item.second.person && std::ranges::any_of(list->second, [&](const auto& label) {
                    return sim::same_command_name(item.second.label, label);
                });
            };
            if (std::ranges::none_of(setup.units, eligible))
                session->notes.push_back(std::string("Free play has no matching loaded person for [lists].") +
                                         key + " in OpenEmery/compat.toml");
        }
        auto& drivers = setup.compat.lists["amok_drivers"];
        if (drivers.empty()) session->notes.push_back("No free play actors configured for [lists].amok_drivers");
        std::erase_if(drivers, [&](const auto& path) {
            const auto files = codec::legacy::prototype_file_names(path);
            if (!path.empty() && std::ranges::any_of(files, [&](const auto& file) { return vfs.exists(file); }))
                return false;
            session->notes.push_back("Missing free play driver in OpenEmery/compat.toml: " + path);
            return true;
        });
    }
    for (const auto& u : session->catalog.units) {
        if (!u.vehicle || u.prototype.empty() || u.speed <= 0) continue;
        if (auto it = setup.units.find(lower_ascii(u.prototype)); it != setup.units.end() && it->second.speed <= 0) {
            it->second.speed = static_cast<float>(u.speed);
        }
    }
    for (const auto& [proto, speed] : vehicle_speeds) {
        if (speed <= 0) continue;
        if (auto it = setup.units.find(proto); it != setup.units.end() && it->second.speed <= 0) {
            it->second.speed = static_cast<float>(speed);
        }
    }
    for (auto& [path, unit] : setup.units) {
        apply_default_transports(unit, compat.default_transports);
    }
    for (const auto& [path, unit] : setup.units) {
        // Mods sell stationary dispatch antennas as vehicles. They have buttons
        // but no wheels, collision or driving command.
        const bool panel = !unit.collision && unit.wheels == 0 && !unit.commands.empty() &&
            std::none_of(unit.commands.begin(), unit.commands.end(), [](const auto& command) {
                return sim::same_command_name(command, "MoveTo");
            });
        session->unit_roles.emplace(path, Session::UnitRole{unit.mover_class, unit.type, panel});
    }
    session->squad = choose_squad(vfs, setup, session->catalog, crew, compat.squad);
    setup.freeplay_params = load_freeplay_params(vfs, mode, setup.challenge, deluxe, session->notes);
    setup.money = options.money.value_or(mission                  ? mission->dispatch_budget()
                                         : setup.freeplay_params ? setup.freeplay_params->start_budget
                                                                 : 0);
    const auto bounds = playable_bounds(*map);
    session->centre = {(bounds[0] + bounds[2]) * 0.5f, (bounds[1] + bounds[3]) * 0.5f, 0};
    choose_entries(*map, session->centre, setup, *session);
    for (const Entry& entry : session->entries) {
        // An entry can lie inside the playable rectangle but outside the road grid.
        if (entry.medium == 0) {
            setup.entry_lanes.emplace_back(entry.position, entry.destination);
        }
    }
    prepare_fire(vfs, *map, *session, setup);
    setup.fire.original = options.original_fire;
    setup.unstuck_player_vehicles = options.unstuck_vehicles;
    setup.behaviour.squad_always_run = options.squad_always_run;
    setup.blue_lights_full_response = options.blue_lights_full_response;
    // Units that the map does not place but that can be spawned (every vehicle of the
    // catalogue, the --squad crew) need their fire data too: scripts read a vehicle's
    // energy (EnterCar refuses a wreck), which comes from it.
    std::vector<std::string> spawnable;
    for (const auto& [path, unit] : setup.units) {
        spawnable.push_back(path);
    }
    for (const std::string& path : squad_persons) {
        if (!path.empty()) spawnable.push_back(lower_ascii(path));
    }
    std::erase_if(spawnable, [&](const std::string& path) { return setup.fire.prototypes.contains(path); });
    std::vector<std::optional<model::FirePrototype>> spawnable_fire(spawnable.size());
    parallel_for(
        spawnable.size(),
        [&](std::size_t i) {
            if (const auto doc = codec::legacy::read_prototype_tree(read, spawnable[i])) {
                spawnable_fire[i] = codec::legacy::fire_prototype(*doc);
            }
        },
        8);
    for (std::size_t i = 0; i < spawnable.size(); ++i) {
        if (spawnable_fire[i]) {
            setup.fire.prototypes.emplace(spawnable[i], std::move(*spawnable_fire[i]));
        }
    }
    // Units that scripts make from prototypes named at run time (the mods' station
    // vehicles come from game strings).
    setup.load_prototype = [&vfs, seats, places = compat.default_transports,
                            rotor = compat.rotor_animations](const std::string& path) {
        auto made = codec::legacy::prototype_data(
            [&vfs](const std::string& p) -> std::optional<Bytes> {
                auto data = vfs.read(p);
                return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
            },
            path, seats, rotor);
        if (made.unit) apply_default_transports(*made.unit, places);
        return made;
    };
    setup.seed = game_seed(options, setup);
    session->random_seed = setup.seed;
    session->notes.push_back("random seed: " + std::to_string(setup.seed) + " (OE_SEED repeats it)");
    script::seed_script_random(setup.seed); // before any script runs
    // Texts of the game (US English: the only language of 911: First Responders).
    auto strings =
        std::make_shared<model::StringTable>(codec::legacy::load_string_tables(read, "us", nullptr));
    // Reply groups list text keys (talk.xml); the simulation shows what a person answers.
    for (auto& group : map->groups) {
        for (std::string& member : group.members) {
            const std::string* text = strings->find(member);
            member = text ? *text : std::string();
        }
    }
    load_rules(vfs, setup, session->notes);
    session->simulation = std::make_unique<sim::Simulation>(*map, setup);
    sim::Simulation& sim = *session->simulation;
    sim.set_scenes(load_scenes(vfs, session->notes));
    sim.declare_config(load_mod_config(vfs, options.config_dir, [&](const std::string& text) {
        session->notes.push_back(text);
        options.log("server: " + text);
    }));
    // What OEProfile kept from earlier games, before any script runs; and the unit ids, which
    // OEEconomy::SetUnitAvailable checks.
    session->profile.load(options.config_dir, sim, [&](const std::string& text) {
        session->notes.push_back(text);
        options.log("server: " + text);
    });
    std::vector<std::string> unit_ids;
    unit_ids.reserve(session->catalog.units.size());
    for (const auto& u : session->catalog.units) {
        unit_ids.push_back(u.id);
    }
    sim.set_unit_ids(std::move(unit_ids));

    std::size_t vehicles = 0;
    for (const auto& m : sim.world().movers()) {
        vehicles += m.vehicle_like() ? 1 : 0;
    }
    const auto& roads = sim.roads();
    session->notes.push_back("simulation: " + std::to_string(sim.world().movers().size()) + " movers (" +
                             std::to_string(vehicles) + " vehicles), roads " +
                             std::to_string(roads.streets()) + " streets, " +
                             std::to_string(roads.edges().size()) + " edges, " +
                             std::to_string(roads.components()) + " connected parts");

    // Free play's fleet (docs/sim.md "Purchase"): what the players own at the start, the base's
    // room and the prices, before any script runs.
    if (setup.freeplay && !mission && setup.freeplay_params) {
        if (const auto base = load_freeplay_base(vfs, mode, deluxe, session->notes)) {
            sim::cmd::SetFleet fleet{sim::make_fleet(session->catalog, *setup.freeplay_params, *base)};
            session->notes.push_back("free play: " + std::to_string(fleet.fleet.owned_total()) + " vehicles owned, " +
                                     std::to_string(fleet.fleet.parking) + " parking spaces");
            sim.execute(std::move(fleet));
        }
    }

    // The clock, and when it is night: through commands, like everything else. Before any script:
    // missions read the time in Start (LA mission 9 sets the day's speed from it) and may set it.
    if (options.time_of_day) {
        sim.execute(sim::cmd::SetTimeOfDay{*options.time_of_day});
    } else if (deluxe && !setup.freeplay_params) {
        // The Deluxe viewer defers to the mode clock. If no settings loaded,
        // use the scene's saved time (noon for a map without a clock).
        sim.execute(sim::cmd::SetTimeOfDay{static_cast<float>(map->start_time.value_or(12 * 3600.0))});
    }
    if (options.day_cycle) {
        sim.execute(sim::cmd::SetDayCycle{options.day_cycle->night_from, options.day_cycle->night_to});
    }
    if (options.scripts) {
        // A mission may use different capitalization from its language table.
        // Prefer exact IDs and leave ambiguous case variants unresolved.
        std::unordered_map<std::string, const std::string*> folded;
        folded.reserve(strings->entries.size());
        for (const auto& [key, text] : strings->entries) {
            const auto [it, unique] = folded.emplace(lower_ascii(key), &text);
            if (!unique) it->second = nullptr;
        }
        // A script may pass a truncated buffer back as a string ID. Keep the
        // bounded write and resolve known aliases only when no real ID exists.
        const auto& aliases = compat_list(compat, "game_string_aliases");
        const auto map_path = lower_ascii(vfs::parse(options.map).path);
        for (std::size_t i = 0; i + 2 < aliases.size(); i += 3) {
            if (lower_ascii(aliases[i]) != map_path) continue;
            if (const auto* text = strings->find(aliases[i + 2]))
                folded.try_emplace(lower_ascii(aliases[i + 1]), text);
        }
        auto game_string = [strings, folded = std::move(folded)](std::string_view key)
                                     -> std::optional<std::string> {
            if (const std::string* s = strings->find(key)) return *s;
            const auto it = folded.find(lower_ascii(std::string(key)));
            if (it != folded.end() && it->second) return *it->second;
            return std::nullopt;
        };
        load_command_scripts(vfs, options, *session, std::move(game_string));
    }
    if (session->scripts) {
        session->scripts->set_simulation(&sim);
        if (freeplay_map || (options.multiplayer && mode.starts_with("mp_freeplay"))) {
            start_free_play(vfs, *session, setup.challenge, deluxe);
        }
        if (mission) {
            if (const auto started = session->scripts->start_campaign_mission(mission->script); !started) {
                session->notes.push_back("mission script: " + started.error().message);
            } else {
                session->mission = true;
                load_campaign_audio(vfs, *session);
                for (const model::CompatCollapse& scene : compat.collapses) {
                    if (lower_ascii(scene.mission) == lower_ascii(mission->name)) start_collapse(sim, scene);
                }
                session->notes.push_back("mission " + mission->name + ": " + mission->script);
            }
        }
        load_startup_scripts(vfs, *session);
        // Test aid (ServerOptions::script_events): after the startup scripts have subscribed.
        for (const ScriptEventRequest& request : options.script_events) {
            sim.execute(sim::cmd::RaiseEvent{request.name, {}, {}, request.user, 0, 0.0f, request.text, 1.0f});
        }
    }
    return session;
}

void Session::run_startup_scripts() {
    for (const script::ScriptId id : startup_scripts) {
        if (const auto started = scripts->run_on_load(id); !started) {
            notes.push_back("startup script " + std::string(scripts->path(id)) + ": " + started.error().message);
        }
    }
}

} // namespace oe::server
