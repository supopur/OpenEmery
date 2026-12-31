#pragma once
// Host for the original game's C++ scripts (`.script`), run by the CINT interpreter
// like the original engine does (decision D-004). Scripts reach the engine only through
// the legacy API (oe/script/legacy_api_table.hpp lists it); until M5 most of that API is
// generated stubs that count their calls and return neutral values.
//
// This header does not include CINT. CINT keeps its state in globals, so a process has
// at most one host at a time, used from one thread.
//
// Errors in a script never stop the host: loading or calling reports them as an error
// result and as messages of that script, and the other scripts keep working.

#include "oe/core/result.hpp"
#include "oe/script/legacy_commands.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace oe::vfs {
class Vfs;
}
namespace oe::sim {
class Simulation;
}

namespace oe::script {

struct ScriptMessage {
    enum class Severity { Error, Warning, Log };
    Severity severity = Severity::Error;
    std::string file; // script path as the host loaded it ("" if unknown)
    int line = 0;     // 1-based, 0 if unknown
    std::string text;
};

// An `object Name : Base` declared by a script; the host has its single instance.
struct ScriptObjectInfo {
    std::string name; // "VcmdRapidDeployment"
    std::string base; // "CommandScript", "MissionScript", "EditorScript"
};

// An engine object passed to a script: the legacy API class name ("GameObject") and the
// address of an object of that class (oe::legacy_api::GameObject*), or null.
struct ObjectRef {
    std::string type;
    void* address = nullptr;
};

// Arguments and results of calls into scripts. Numbers are converted to the declared
// parameter type of the script function (int, float, bool, enums...).
using Value = std::variant<std::monostate, bool, std::int64_t, double, std::string, ObjectRef>;

using ScriptId = std::uint32_t;

// A spoken line, `Lang/<language>/<rest>`: a mod's own file first (mods ship us, de or en), then
// the game's, US English before the others. Empty if no language has it.
std::string voice_file(const vfs::Vfs& vfs, std::string_view rest);

// Starts the scripts' random numbers (Math::rand() and plain rand()) from `seed`.
void seed_script_random(std::uint32_t seed);

class LegacyScriptHost {
public:
    struct Options {
        // A call into a script that runs longer than this is stopped with an error
        // (endless loops). 0 disables the watchdog.
        std::uint32_t call_time_limit_ms = 5000;
        // OEData reads of a key that was never set answer the default, which scripts rely on for
        // a first read: the host notes it (once for each key) only when this is set (the viewer: OE_VIEWER_VERBOSE).
        bool log_missing_data_keys = false;
        // Receives System::Print/Log/Error output and script errors as they happen.
        std::function<void(const ScriptMessage&)> on_message;
        // Errors only, once CINT has said where, with the script functions running and a way to get
        // the script's text (UTF-8, the lines the message counts; empty: unknown script).
        std::function<void(const ScriptMessage&, const std::string& running,
                           const std::function<std::string()>& source)>
            on_error = {};
        // The server supplies its map resolver when it can handle Game::LoadMap.
        std::function<bool(std::string_view)> map_exists = {};
        // Separate from script messages so profiling never affects the HUD or error report.
        std::function<void(const std::string&)> slow_call_log = {};
        std::uint32_t slow_call_ms = 50;
        // Run scripts on our own engine (D-197): their functions become compact instructions
        // at the first call after loading. Functions it cannot take stay in CINT. The same on
        // every system. OE_SCRIPT_ENGINE=0/1 overrides.
        bool engine = false;
        // For developers, needs a C++ compiler: transpile & compile loaded `.script` files to native machine code (cached on disk),
        // falling back per-function to CINT when unavailable or unsupported. Compiling runs in
        // the background; CINT runs the scripts until it is done. OE_SCRIPT_NATIVE=0/1 overrides.
        bool native_compile = false;
        // Directory for cached compiled script shared libraries. Empty: the user's cache folder.
        // Refused if it is a link, not the user's own, or writable by others.
        std::string native_cache_dir = {};
        // The C++ compiler. Empty: OE_SCRIPT_COMPILER, else the system's.
        std::string native_compiler = {};
        // What compiling did: a line for each library loaded or failed. For the log, not the HUD.
        std::function<void(const std::string&)> native_log = {};
    };

    // Fails if another host exists. `vfs` must outlive the host; script paths are
    // virtual paths ("Scripts/startup.script", "mod:Scripts/Game/Command/Foo.script").
    static Result<std::unique_ptr<LegacyScriptHost>> create(const vfs::Vfs& vfs, Options options);
    static Result<std::unique_ptr<LegacyScriptHost>> create(const vfs::Vfs& vfs);
    ~LegacyScriptHost();
    LegacyScriptHost(const LegacyScriptHost&) = delete;
    LegacyScriptHost& operator=(const LegacyScriptHost&) = delete;

    // Reads, preprocesses and loads a script, and constructs its objects. On failure the
    // script is unloaded again; its messages stay readable through the error's id.
    Result<ScriptId> load(std::string_view path);
    // Attaches or detaches the simulation the script API reads and commands. Callers
    // keep `sim` alive until detached with nullptr or this host is destroyed.
    void set_simulation(sim::Simulation* sim);
    // A successful Game::LoadMap request takes effect between ticks. Rebinding
    // the same mission keeps its CINT globals and dialog handles alive.
    const std::string& pending_map() const;
    void continue_mission(sim::Simulation& sim);
    // Looks up a localized string by key (legacy Game::GetGameString); nullopt if missing.
    void set_game_string(std::function<std::optional<std::string>(std::string_view key)> lookup);
    // Same, with the source given (UTF-8 or Windows-1252); `path` only names it.
    Result<ScriptId> load_source(std::string_view path, std::string_view source);
    // Destroys the script's objects and removes its code.
    void unload(ScriptId id);

    std::string_view path(ScriptId id) const;
    std::vector<ScriptObjectInfo> objects(ScriptId id) const;
    // Messages of a script: load errors, runtime errors, its own log output.
    std::span<const ScriptMessage> messages(ScriptId id) const;
    // The id the last failed load used, to read its messages.
    ScriptId last_failed_load() const;

    // Free functions of the script (`bool OnLoad()` in startup.script).
    bool has_function(ScriptId id, std::string_view name) const;
    Result<Value> call_function(ScriptId id, std::string_view name, std::span<const Value> args = {});

    // What the original does when a mission or free play starts: loads the script and
    // calls its global OnLoad() (none is fine). Setting up a map takes far longer than
    // other calls (KH's free play: 9 s in a Debug build), so this one has its own time
    // limit of two minutes (none if the host's limit is 0).
    Result<void> start_mission(std::string_view path);
    // The second half of start_mission for a script already loaded: calls its global OnLoad()
    // (none is fine) under the same time limit. Startup scripts run it again on every map.
    Result<void> run_on_load(ScriptId id);

    // A campaign mission (docs/sim.md "Missions"): loads the script, makes the simulation's
    // mission active and calls Start() on its MissionScript objects, with the same time
    // limit. The simulation then calls the script's callbacks. Needs set_simulation.
    Result<void> start_campaign_mission(std::string_view path);

    // Methods of a script object (CheckPossible, PushActions, OnTimer...).
    bool has_method(ScriptId id, std::string_view object, std::string_view method) const;
    Result<Value> call_method(ScriptId id, std::string_view object, std::string_view method,
                              std::span<const Value> args = {});
    // What a script defines: its free functions, and the methods of one of its objects
    // (constructors and destructors left out). Types as CINT spells them ("GameObject*").
    struct FunctionSignature {
        std::string name;
        std::string returns;
        std::vector<std::string> parameters;
    };
    std::vector<FunctionSignature> functions(ScriptId id) const;
    std::vector<FunctionSignature> methods(ScriptId id, std::string_view object) const;

    // Command scripts of the loaded scripts (legacy_commands.hpp), with their settings.
    // A name matches its exact spelling first, then any spelling that differs only in
    // ASCII case; null if no loaded script declares it.
    const CommandInfo* find_command(std::string_view name) const;
    std::vector<const CommandInfo*> commands() const; // in the order they were constructed
    // The command the player picked (Game::SetCurrentCommand / IsCurrentCommand), as
    // the declaring script spells it; "" for none. A name no script declares is ignored.
    const std::string& current_command() const;
    void set_current_command(std::string_view name);

    // Native script compiler statistics and introspection.
    struct NativeStats {
        std::size_t scripts_compiled = 0;
        std::size_t functions_total = 0;
        std::size_t functions_native = 0;
        std::size_t functions_fallback = 0;
        std::size_t cache_hits = 0;
        std::size_t cache_misses = 0;
        std::size_t libraries_failed = 0;
        // The script engine
        std::size_t functions_seen = 0;
        std::size_t functions_engine = 0;
        double engine_ms = 0;
    };
    // Compiles any loaded scripts not yet natively compiled and waits until they are in use.
    // For tests and tools: a game gets the same without waiting, started by its script calls.
    // Does nothing while a script is running or calls are being reported.
    void compile_native();
    NativeStats native_stats() const;
    // Whether a call would run compiled now, as machine code or on the engine (never while calls are being reported).
    bool is_function_native(ScriptId id, std::string_view name) const;
    bool is_method_native(ScriptId id, std::string_view object, std::string_view method) const;

    struct Impl;

private:
    void bind_simulation(sim::Simulation* sim, bool continuing);
    explicit LegacyScriptHost(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace oe::script
