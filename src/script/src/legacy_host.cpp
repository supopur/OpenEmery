#include "oe/script/legacy_host.hpp"

#include "api/bridge.hpp"

#include "cint_support.hpp"
#include "host_hooks.hpp"
#include "native_compiler.hpp"
#include "vm.hpp"
#include "oe/core/text.hpp"
#include "oe/script/legacy_preprocess.hpp"
#include "oe/script/script_report.hpp"
#include "oe/sim/world.hpp"
#include "oe/codec/audio/sound.hpp"
#include "oe/codec/legacy/prototype_source.hpp"
#include "oe/codec/legacy/e4p.hpp"
#include "oe/codec/legacy/units.hpp"
#include "config_rows.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <climits>
#include <array>
#include <utility>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#if !defined(_WIN32)
#include <signal.h>
#endif

namespace oe::script {

namespace {

using Clock = std::chrono::steady_clock;

struct TransparentStringHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    std::size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
};

enum class HotMethod : std::uint8_t {
    CheckPossible = 0,
    CheckGroupVisibility,
    CheckTarget,
    PushActions,
    PushActionsWithPosition,
    OnTimer,
    OnTrigger,
    OnLoad,
    Start,
    OnCheckCommand,
    OnPreCommand,
    OnPostCommand,
    OnSetup,
    OnSpawn,
    Count
};

inline int hot_method_slot(std::string_view name) noexcept
{
    switch (name.size()) {
    case 5:
        if (name == "Start") return static_cast<int>(HotMethod::Start);
        break;
    case 6:
        if (name == "OnLoad") return static_cast<int>(HotMethod::OnLoad);
        break;
    case 7:
        if (name == "OnTimer") return static_cast<int>(HotMethod::OnTimer);
        if (name == "OnSetup") return static_cast<int>(HotMethod::OnSetup);
        if (name == "OnSpawn") return static_cast<int>(HotMethod::OnSpawn);
        break;
    case 9:
        if (name == "OnTrigger") return static_cast<int>(HotMethod::OnTrigger);
        break;
    case 11:
        if (name == "CheckTarget") return static_cast<int>(HotMethod::CheckTarget);
        if (name == "PushActions") return static_cast<int>(HotMethod::PushActions);
        break;
    case 12:
        if (name == "OnPreCommand") return static_cast<int>(HotMethod::OnPreCommand);
        break;
    case 13:
        if (name == "CheckPossible") return static_cast<int>(HotMethod::CheckPossible);
        if (name == "OnPostCommand") return static_cast<int>(HotMethod::OnPostCommand);
        break;
    case 14:
        if (name == "OnCheckCommand") return static_cast<int>(HotMethod::OnCheckCommand);
        break;
    case 20:
        if (name == "CheckGroupVisibility") return static_cast<int>(HotMethod::CheckGroupVisibility);
        break;
    case 23:
        if (name == "PushActionsWithPosition") return static_cast<int>(HotMethod::PushActionsWithPosition);
        break;
    default:
        break;
    }
    return -1;
}

struct CachedParam {
    int type = 0;
    int tagnum = -1;
    int typenum = -1;
};

struct CachedMethod {
    std::string name;
    G__MethodInfo method;
    std::size_t narg = 0;
    std::size_t ndefault = 0;
    std::int32_t next_overload = -1;
    std::vector<CachedParam> params;
    TrivialMethodResult trivial = TrivialMethodResult::None;
    // The compiled function, set between calls once its library is loaded.
    const OeNativeFnEntry* native = nullptr;
    // The same for the script engine (vm.hpp), which owns it in Script::module.
    const vm::Function* engine = nullptr;
    bool native_allowed = false; // the return value reaches the host the same way natively
    std::string return_class;    // for returned object pointers
};

// Pre-resolved CINT scope metadata populated once when a script loads.
// `class_info` is heap-allocated so its address stays stable for G__MethodInfo::belongingclass
// and is declared before `methods` so methods are destroyed first.
struct ScopeCache {
    std::unique_ptr<G__ClassInfo> class_info;
    std::string scope_name;
    int tagnum = -1;
    bool valid = false;
    std::uint32_t hot_mask = 0;
    std::array<std::int32_t, static_cast<std::size_t>(HotMethod::Count)> hot_first{};
    std::vector<CachedMethod> methods;
    std::unordered_map<std::string_view, std::size_t> by_name;

    bool has(std::string_view name) const noexcept
    {
        if (!valid) return false;
        if (const int slot = hot_method_slot(name); slot >= 0) {
            return (hot_mask & (1u << slot)) != 0;
        }
        return by_name.find(name) != by_name.end();
    }

    const CachedMethod* resolve(std::string_view name, std::size_t argc) const noexcept
    {
        if (!valid) return nullptr;
        std::int32_t idx = -1;
        if (const int slot = hot_method_slot(name); slot >= 0) {
            idx = hot_first[static_cast<std::size_t>(slot)];
        } else {
            auto it = by_name.find(name);
            if (it != by_name.end()) idx = static_cast<std::int32_t>(it->second);
        }
        while (idx >= 0) {
            const CachedMethod& cm = methods[static_cast<std::size_t>(idx)];
            if (argc <= cm.narg && argc + cm.ndefault >= cm.narg) return &cm;
            idx = cm.next_overload;
        }
        return nullptr;
    }

    // Trivial result only when the method has a single unambiguous matching overload.
    TrivialMethodResult unique_trivial(std::string_view name, std::size_t argc) const noexcept
    {
        if (!valid) return TrivialMethodResult::None;
        std::int32_t idx = -1;
        if (const int slot = hot_method_slot(name); slot >= 0) {
            idx = hot_first[static_cast<std::size_t>(slot)];
        } else {
            auto it = by_name.find(name);
            if (it != by_name.end()) idx = static_cast<std::int32_t>(it->second);
        }
        if (idx < 0) return TrivialMethodResult::None;
        const CachedMethod& cm = methods[static_cast<std::size_t>(idx)];
        if (cm.next_overload >= 0) return TrivialMethodResult::None;
        if (argc <= cm.narg && argc + cm.ndefault >= cm.narg) return cm.trivial;
        return TrivialMethodResult::None;
    }
};

// Conservatively inspects the preprocessed source right after CINT's recorded method position
// to detect provably side-effect-free trivial bodies: empty / `return;` (void), or
// `return true;` / `return false;` (bool), ignoring whitespace and comments.
TrivialMethodResult detect_trivial_body(G__MethodInfo& m, std::string_view cint_name, std::string_view source)
{
    const int ret_type = m.Type()->Type();
    if (ret_type != 'y' && ret_type != 'g') return TrivialMethodResult::None;
    const char* fname = m.FileName();
    if (fname == nullptr || cint_name != fname) return TrivialMethodResult::None;
    const G__long raw_pos = m.FilePosition();
    if (raw_pos <= 0 || static_cast<std::size_t>(raw_pos) >= source.size()) return TrivialMethodResult::None;
    std::size_t i = static_cast<std::size_t>(raw_pos);

    if (source[i - 1] == '(') {
        // CINT recorded position right after '('.
    } else if (source[i] == '(') {
        ++i;
    } else {
        return TrivialMethodResult::None;
    }

    auto skip_ws_comments = [&](bool& saw_hash) {
        while (i < source.size()) {
            const char c = source[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v') {
                ++i;
            } else if (c == '/' && i + 1 < source.size() && source[i + 1] == '/') {
                i += 2;
                while (i < source.size() && source[i] != '\n') ++i;
            } else if (c == '/' && i + 1 < source.size() && source[i + 1] == '*') {
                const std::size_t end = source.find("*/", i + 2);
                if (end == std::string_view::npos) {
                    i = source.size();
                    return;
                }
                i = end + 2;
            } else if (c == '#') {
                saw_hash = true;
                return;
            } else {
                return;
            }
        }
    };

    // Advance past the parameter list to its matching ')'.
    bool saw_hash = false;
    int paren = 1;
    while (i < source.size() && paren > 0) {
        skip_ws_comments(saw_hash);
        if (saw_hash || i >= source.size()) return TrivialMethodResult::None;
        const char c = source[i++];
        if (c == '"' || c == '\'') {
            while (i < source.size() && source[i] != c && source[i] != '\n') {
                if (source[i] == '\\' && i + 1 < source.size()) ++i;
                ++i;
            }
            if (i < source.size() && source[i] == c) ++i;
        } else if (c == '(') {
            ++paren;
        } else if (c == ')') {
            --paren;
        }
    }
    if (paren != 0) return TrivialMethodResult::None;

    auto next_tok = [&]() -> std::string_view {
        skip_ws_comments(saw_hash);
        if (saw_hash || i >= source.size()) return {};
        const std::size_t start = i;
        const char c = source[i];
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_' ||
            std::isdigit(static_cast<unsigned char>(c))) {
            while (i < source.size() &&
                   (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) {
                ++i;
            }
            return source.substr(start, i - start);
        }
        ++i;
        return source.substr(start, 1);
    };

    // Optional `const` qualifier, then opening '{'.
    std::string_view tok = next_tok();
    if (tok == "const") tok = next_tok();
    if (saw_hash || tok != "{") return TrivialMethodResult::None;

    std::string_view t1 = next_tok();
    if (saw_hash) return TrivialMethodResult::None;
    while (t1 == ";") {
        t1 = next_tok();
        if (saw_hash) return TrivialMethodResult::None;
    }
    if (t1 == "}") {
        return ret_type == 'y' ? TrivialMethodResult::ReturnVoid : TrivialMethodResult::None;
    }
    if (t1 != "return") return TrivialMethodResult::None;

    std::string_view t2 = next_tok();
    if (saw_hash) return TrivialMethodResult::None;
    if (t2 == ";") {
        if (ret_type != 'y') return TrivialMethodResult::None;
        std::string_view t3 = next_tok();
        while (t3 == ";") t3 = next_tok();
        return (!saw_hash && t3 == "}") ? TrivialMethodResult::ReturnVoid : TrivialMethodResult::None;
    }
    if (ret_type == 'g' && (t2 == "true" || t2 == "false" || t2 == "1" || t2 == "0")) {
        const std::string_view t3 = next_tok();
        if (saw_hash || t3 != ";") return TrivialMethodResult::None;
        std::string_view t4 = next_tok();
        while (t4 == ";") t4 = next_tok();
        if (saw_hash || t4 != "}") return TrivialMethodResult::None;
        return (t2 == "true" || t2 == "1") ? TrivialMethodResult::ReturnTrue : TrivialMethodResult::ReturnFalse;
    }
    return TrivialMethodResult::None;
}

void populate_scope_cache(ScopeCache& cache, const std::string& qualified_name,
                          std::string_view cint_name, const std::string* source)
{
    cache.class_info = std::make_unique<G__ClassInfo>(qualified_name.c_str());
    cache.valid = cache.class_info->IsValid() != 0;
    cache.hot_mask = 0;
    cache.hot_first.fill(-1);
    cache.methods.clear();
    cache.by_name.clear();
    if (!cache.valid) return;
    cache.tagnum = static_cast<int>(cache.class_info->Tagnum());
    const char* cname = cache.class_info->Name();
    cache.scope_name = cname != nullptr ? cname : "";

    G__MethodInfo m(*cache.class_info);
    while (m.Next()) {
        const char* mname = m.Name();
        if (mname == nullptr || *mname == '\0') continue;
        CachedMethod cm;
        cm.name = mname;
        cm.method = m;
        {
            G__TypeInfo* result = m.Type();
            // Objects returned by value or reference exist only in the interpreter.
            cm.native_allowed = result->Type() != 'u' && (result->Property() & G__BIT_ISREFERENCE) == 0;
            const int tag = static_cast<int>(result->Tagnum());
            if (std::isupper(result->Type()) && tag >= 0) {
                const char* full = G__fulltagname(tag, 1);
                cm.return_class = full != nullptr ? full : "";
            }
        }
        const int raw_narg = m.NArg();
        const int raw_def = m.NDefaultArg();
        cm.narg = raw_narg > 0 ? static_cast<std::size_t>(raw_narg) : 0;
        cm.ndefault = raw_def > 0 ? static_cast<std::size_t>(raw_def) : 0;
        cm.params.reserve(cm.narg);
        bool has_by_value_class = false;
        G__MethodArgInfo param(m);
        while (param.Next()) {
            G__TypeInfo* t = param.Type();
            const int ty = t->Type();
            if (ty == 'u') has_by_value_class = true;
            cm.params.push_back(CachedParam{ty, static_cast<int>(t->Tagnum()), static_cast<int>(t->Typenum())});
        }
        if (source != nullptr && cm.ndefault == 0 && !has_by_value_class &&
            cm.name != cache.scope_name && cm.name.front() != '~') {
            cm.trivial = detect_trivial_body(m, cint_name, *source);
        }
        cache.methods.push_back(std::move(cm));
    }

    cache.by_name.reserve(cache.methods.size());
    std::vector<std::size_t> tails(cache.methods.size(), 0);
    for (std::size_t i = 0; i < cache.methods.size(); ++i) {
        const std::string_view key(cache.methods[i].name);
        auto [it, inserted] = cache.by_name.emplace(key, i);
        if (inserted) {
            tails[i] = i;
            if (const int slot = hot_method_slot(key); slot >= 0) {
                cache.hot_mask |= (1u << slot);
                cache.hot_first[static_cast<std::size_t>(slot)] = static_cast<std::int32_t>(i);
            }
        } else {
            const std::size_t head = it->second;
            cache.methods[tails[head]].next_overload = static_cast<std::int32_t>(i);
            tails[head] = i;
        }
    }
}

struct ScriptObject {
    std::string name;
    std::string base;
    std::string class_name; // "CLASS_<name>", qualified by the script's namespace in CINT
    void* base_address = nullptr;
    G__long address = 0;
    ScopeCache cache;
};

struct Script {
    std::string path;
    std::string cint_name; // the name CINT knows the file by
    std::string ns;
    std::unique_ptr<std::string> source; // preprocessed; CINT reads it as long as the script is loaded
    std::vector<LegacyObjectDecl> decls;
    std::vector<ScriptObject> objects;
    std::unordered_map<std::string_view, std::size_t> object_index;
    ScopeCache ns_cache;
    // Storage of scalar list globals, owned by CINT until the script unloads.
    std::vector<const void*> list_globals;
    std::vector<ScriptMessage> messages;
    bool loaded = false;
    bool native_attempted = false;
    std::unique_ptr<vm::Module> module; // what the script engine made of it
    bool has_mission_object = false;

    const ScriptObject* find_object(std::string_view name) const noexcept
    {
        const std::size_t n = objects.size();
        if (n == 1) return objects[0].name == name ? &objects[0] : nullptr;
        if (n == 0) return nullptr;
        if (n <= 4) {
            for (const ScriptObject& o : objects) {
                if (o.name == name) return &o;
            }
            return nullptr;
        }
        auto it = object_index.find(name);
        return it == object_index.end() ? nullptr : &objects[it->second];
    }
};

// Objects constructed while a script loads, before the host knows their address.
struct Constructed {
    void* base_address;
    std::string base;
    std::string class_name;
    std::string object_name;
    ScriptId script;
};

bool g_cint_initialized = false;

std::string lower_ascii(std::string_view s)
{
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

} // namespace

bool same_command_name(std::string_view a, std::string_view b) { return sim::same_command_name(a, b); }

struct LegacyScriptHost::Impl {
    sim::ScriptPresentation unbound_presentation;
    const vfs::Vfs& vfs;
    std::optional<detail::ConfigRows> rows;
    Options options;
    std::function<std::optional<std::string>(std::string_view)> game_string;
    // By path, folded: what scripts asked about game files (sound_length, prototype_name).
    std::unordered_map<std::string, float> sound_lengths;
    std::unordered_map<std::string, detail::PrototypeNames> prototype_names;
    std::string pending_map;
    std::vector<std::unique_ptr<Script>> scripts_by_id; // indexed by ScriptId (0 unused)
    std::vector<ScriptId> active_scripts;               // load order of live scripts
    ScriptId next_id = 1;
    ScriptId current = 0; // script being loaded or called
    ScriptId loading = 0; // script whose source the CINT source hook serves
    ScriptId last_failed = 0;
    std::string pending; // CINT output not yet ended by a newline
    std::vector<Constructed> constructed;
    // Command scripts by the address of their CommandScript part, and by lower-case name
    // (in construction order). unordered_map gives pointer stability + O(1) lookup.
    std::unordered_map<const void*, CommandInfo> commands;
    std::unordered_map<std::string, std::vector<CommandInfo*>, TransparentStringHash, std::equal_to<>> command_names;
    std::vector<const CommandInfo*> command_order;
    std::string current_command;
    bool deadline_active = false;
    Clock::time_point deadline{};
    // Reusable G__CallFunc pool per call nesting depth: G__CallFunc contains a ~164 KB
    // G__param member, so reusing one per nesting level avoids stack/init overhead on every call.
    std::vector<std::unique_ptr<G__CallFunc>> call_stack;
    std::size_t call_depth = 0;
    std::vector<std::pair<ScriptId, std::string>> cached_mission_objects;

    // Scripts, constructors or destructors on the stack. Compiled code is put into use
    // only when there are none.
    std::size_t script_depth = 0;
    struct MissionContext {
        const sim::MissionCall* call = nullptr;
        std::size_t depth = 0;
    } mission_context;

    // Native script compiler state: background compile, disk cache, per-function CINT fallback.
    bool native_enabled = false;
    bool engine_enabled = false; // the script engine
    // Modules of scripts unloaded while a script ran, which may be one of their functions.
    std::vector<std::unique_ptr<vm::Module>> retired_modules;
    bool has_uncompiled_scripts = false;
    OeNativeRuntime native_runtime{};
    std::unique_ptr<native::NativeCompiler> native_compiler;
    std::vector<std::unique_ptr<native::LoadedBatch>> native_batches;
    NativeStats native_stats{};
    std::optional<std::string> native_running_override;

    Impl(const vfs::Vfs& v, Options o) : vfs(v), options(std::move(o)) {
        native_enabled = options.native_compile;
        engine_enabled = options.engine;
        if (const char* env = std::getenv("OE_SCRIPT_ENGINE")) {
            if (std::strcmp(env, "0") == 0 || std::strcmp(env, "false") == 0) engine_enabled = false;
            else if (std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0) engine_enabled = true;
        }
        if (const char* env = std::getenv("OE_SCRIPT_NATIVE")) {
            if (std::strcmp(env, "0") == 0 || std::strcmp(env, "false") == 0) native_enabled = false;
            else if (std::strcmp(env, "1") == 0 || std::strcmp(env, "true") == 0) native_enabled = true;
        }
    }

    Script* find(ScriptId id) noexcept
    {
        return id < scripts_by_id.size() ? scripts_by_id[id].get() : nullptr;
    }

    const Script* find(ScriptId id) const noexcept
    {
        return id < scripts_by_id.size() ? scripts_by_id[id].get() : nullptr;
    }

    // An error whose place CINT has not said yet: it may follow on a line of its own.
    struct Unplaced {
        ScriptMessage message;
        std::string running;
    };
    std::optional<Unplaced> unplaced;

    std::string source_of(const std::string& file) const
    {
        const Script* found = nullptr;
        for (const ScriptId id : active_scripts) {
            const Script* s = find(id);
            if (s != nullptr && s->path == file) {
                found = s;
                break;
            }
        }
        if (found == nullptr) return {};
        // As the mod wrote it: preprocessing keeps the lines.
        if (const Result<Bytes> data = vfs.read(file)) return text::decode_legacy_text(*data);
        return found->source ? *found->source : std::string();
    }

    void tell_error()
    {
        if (!unplaced) return;
        const Unplaced e = std::move(*unplaced);
        unplaced.reset();
        options.on_error(e.message, e.running, [&] { return source_of(e.message.file); });
    }

    void add_message(ScriptId id, ScriptMessage m)
    {
        tell_error();
        if (options.on_error && m.severity == ScriptMessage::Severity::Error) {
            std::string names;
            if (native_running_override) {
                names = *native_running_override;
            } else {
                char running[512] = "";
                running_functions(running, static_cast<int>(sizeof running));
                names = running; // without the namespaces that keep scripts apart
                for (const ScriptId sid : active_scripts) {
                    const Script* s = find(sid);
                    if (s == nullptr || s->ns.empty()) continue;
                    const std::string prefix = s->ns + "::";
                    for (std::size_t at = 0; (at = names.find(prefix, at)) != std::string::npos;) {
                        names.erase(at, prefix.size());
                    }
                }
            }
            unplaced = Unplaced{m, std::move(names)};
            if (m.line > 0) tell_error();
        }
        if (options.on_message) options.on_message(m);
        if (m.severity != ScriptMessage::Severity::Log) {
            report_message(m.severity == ScriptMessage::Severity::Error ? "error" : "warning", m.file, m.line,
                           m.text);
        }
        if (Script* s = find(id)) s->messages.push_back(std::move(m));
    }

    std::size_t error_count(ScriptId id)
    {
        Script* s = find(id);
        if (s == nullptr) return 0;
        return static_cast<std::size_t>(std::count_if(s->messages.begin(), s->messages.end(), [](const ScriptMessage& m) {
            return m.severity == ScriptMessage::Severity::Error;
        }));
    }

    // One line of CINT diagnostics. CINT writes a message, then " FILE:<name> LINE:<n>".
    void cint_line(std::string line)
    {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
        std::size_t start = 0;
        while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
        line.erase(0, start);
        if (line.empty() || line.rfind("*** Interpreter error recovered", 0) == 0) return;

        std::string file;
        int line_number = 0;
        const std::size_t f = line.find("FILE:");
        if (f != std::string::npos) {
            const std::size_t l = line.find(" LINE:", f);
            if (l != std::string::npos) {
                file = line.substr(f + 5, l - f - 5);
                line_number = std::atoi(line.c_str() + l + 6);
                line.erase(f);
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
            }
        }
        ScriptId owner = current;
        if (!file.empty()) {
            for (const ScriptId id : active_scripts) {
                const Script* s = find(id);
                if (s != nullptr && s->cint_name == file) {
                    owner = id;
                    file = s->path;
                    break;
                }
            }
        }
        // CINT's own bookkeeping after an error ("!!!Dictionary position rewound...",
        // "!!!Error recovered!!!") says nothing about the script.
        if (line.rfind("!!!", 0) == 0) return;
        Script* s = find(owner);
        if (line.empty()) {
            // Location of the previous message.
            if (s != nullptr && !s->messages.empty() && s->messages.back().line == 0) {
                s->messages.back().file = file;
                s->messages.back().line = line_number;
            }
            if (unplaced) {
                unplaced->message.file = file;
                unplaced->message.line = line_number;
                tell_error();
            }
            return;
        }
        ScriptMessage m;
        m.severity = (line.find("Warning") != std::string::npos || line.rfind("Note", 0) == 0)
                         ? ScriptMessage::Severity::Warning
                         : ScriptMessage::Severity::Error;
        m.file = file.empty() && s != nullptr ? s->path : file;
        m.line = line_number;
        m.text = std::move(line);
        add_message(owner, std::move(m));
    }

    void cint_output(const char* text)
    {
        pending += text;
        std::size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            cint_line(std::move(line));
        }
    }

    void add_command(const void* base, std::string name, ScriptId script)
    {
        remove_command(base);
        std::string key = lower_ascii(name);
        auto [it, _] = commands.emplace(base, CommandInfo{std::move(name), script, {}, {}});
        CommandInfo* info = &it->second;
        command_names[std::move(key)].push_back(info);
        command_order.push_back(info);
    }

    void remove_command(const void* base)
    {
        auto it = commands.find(base);
        if (it == commands.end()) return;
        CommandInfo* info = &it->second;
        auto names = command_names.find(lower_ascii(info->name));
        if (names != command_names.end()) {
            std::erase(names->second, info);
            if (names->second.empty()) command_names.erase(names);
        }
        std::erase(command_order, static_cast<const CommandInfo*>(info));
        commands.erase(it);
    }

    const CommandInfo* find_command(std::string_view name) const
    {
        auto lookup = [&](std::string_view key) -> const CommandInfo* {
            auto names = command_names.find(key);
            if (names == command_names.end()) return nullptr;
            const CommandInfo* first = nullptr;
            for (const CommandInfo* c : names->second) {
                if (c->name == name) return c;
                if (first == nullptr) first = c;
            }
            return first;
        };
        if (name.size() <= 128) {
            char buf[128];
            for (std::size_t i = 0; i < name.size(); ++i) {
                const char ch = name[i];
                buf[i] = (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
            }
            return lookup(std::string_view(buf, name.size()));
        }
        const std::string key = lower_ascii(name);
        return lookup(key);
    }

    void flush_output()
    {
        if (!pending.empty()) {
            std::string line;
            line.swap(pending);
            cint_line(std::move(line));
        }
        tell_error();
    }

    Result<ScriptId> load(std::string_view path, std::string_view raw, std::string_view compiled = {});
    void unload(ScriptId id);
    // The safe point between host calls: takes finished libraries into use and starts
    // compiling what was loaded since.
    void service_native()
    {
        if (script_depth != 0 || loading != 0) return;
        if (!retired_modules.empty()) retired_modules.clear();
        if ((!native_enabled && !engine_enabled) || detail::g_api_report_active) return;
        if (native_compiler && native_compiler->has_finished()) publish_native();
        if (has_uncompiled_scripts) compile_pending_scripts();
    }
    void compile_pending_scripts();
    void publish_native();
    void publish_native(native::BuildResult result);
    void run_on_engine(ScriptId id, const native::ScriptInput& input);
    // Scripts came or went: what copied constants of others is compiled again.
    void drop_dependent_modules();
    // Where each variable of a script or one of its objects is, listed once for a scope.
    using Variables = std::unordered_map<std::string, std::unordered_map<std::string, G__long>>;
    bool resolve_slot(Variables& variables, ScriptId id, const OeNativeSlotDesc& desc, void*& out_ptr,
                      std::ptrdiff_t& out_offset) const;
    // CINT's function that a compiled one stands for, if the number of parameters says which.
    CachedMethod* method_for(Script& s, std::string_view object, std::string_view name, int min_args, int max_args);
    void native_note(const std::string& line) const
    {
        if (options.native_log) options.native_log(line);
    }
    Result<Value> invoke_native(ScriptId id, const ScopeCache& scope, G__long address, const CachedMethod& cm,
                                std::string_view function, std::span<const Value> args);
    Result<Value> invoke(ScriptId id, const ScopeCache& scope, G__long address, std::string_view function,
                         std::span<const Value> args);
};

namespace {

LegacyScriptHost::Impl* g_host = nullptr;
LegacyScriptHost* g_public_host = nullptr;

void on_cint_message(char* text)
{
    if (g_host != nullptr && text != nullptr) g_host->cint_output(text);
}

int on_loop_check()
{
    return g_host != nullptr && g_host->deadline_active && Clock::now() > g_host->deadline ? 1 : 0;
}

FILE* open_source(const char* name)
{
    if (g_host == nullptr || name == nullptr) return nullptr;
    Script* s = g_host->find(g_host->loading);
    if (s == nullptr || s->cint_name != name) return nullptr;
    return G__oe_open_memory(s->source->data(), s->source->size());
}

std::string type_name_of(int tagnum)
{
    if (tagnum < 0) return {};
    const char* n = G__fulltagname(tagnum, 1);
    return n != nullptr ? n : "";
}

std::int64_t as_integer(const Value& v)
{
    if (const auto* b = std::get_if<bool>(&v)) return *b ? 1 : 0;
    if (const auto* i = std::get_if<std::int64_t>(&v)) return *i;
    if (const auto* d = std::get_if<double>(&v)) return static_cast<std::int64_t>(*d);
    return 0;
}

double as_double(const Value& v)
{
    if (const auto* d = std::get_if<double>(&v)) return *d;
    return static_cast<double>(as_integer(v));
}

Value from_cint(const G__value& r)
{
    switch (r.type) {
    case 0:
    case 'y':
        return std::monostate{};
    case 'g':
        return G__int(r) != 0;
    case 'f':
    case 'd':
    case 'q':
        return G__double(r);
    case 'C': {
        const char* s = reinterpret_cast<const char*>(G__int(r));
        if (s == nullptr) return std::monostate{};
        return std::string(s);
    }
    case 'n':
    case 'm':
        return static_cast<std::int64_t>(G__Longlong(r));
    default:
        if (std::isupper(r.type) || r.type == 'u') {
            return ObjectRef{type_name_of(r.tagnum), reinterpret_cast<void*>(G__int(r))};
        }
        return static_cast<std::int64_t>(G__int(r));
    }
}

#if !defined(_WIN32)
// CINT installs process-wide signal handlers when it starts. The engine keeps its own.
struct SavedSignals {
    static constexpr int kSignals[] = {SIGINT, SIGFPE, SIGSEGV, SIGBUS, SIGALRM};
    struct sigaction saved[std::size(kSignals)]{};
    SavedSignals()
    {
        for (std::size_t i = 0; i < std::size(kSignals); ++i) sigaction(kSignals[i], nullptr, &saved[i]);
    }
    ~SavedSignals()
    {
        for (std::size_t i = 0; i < std::size(kSignals); ++i) sigaction(kSignals[i], &saved[i], nullptr);
    }
};
#else
struct SavedSignals {
    using Handler = void (*)(int);
    static constexpr int kSignals[] = {SIGINT, SIGFPE, SIGSEGV};
    Handler saved[std::size(kSignals)]{};
    SavedSignals()
    {
        for (std::size_t i = 0; i < std::size(kSignals); ++i) {
            saved[i] = std::signal(kSignals[i], SIG_DFL);
            std::signal(kSignals[i], saved[i]);
        }
    }
    ~SavedSignals()
    {
        for (std::size_t i = 0; i < std::size(kSignals); ++i) std::signal(kSignals[i], saved[i]);
    }
};
#endif

Result<void> init_cint()
{
    if (g_cint_initialized) return {};
    G__set_errmsgcallback(G__func2void(&on_cint_message));
    G__add_setup_func("OeLegacyApi", reinterpret_cast<G__incsetup>(&detail::setup_legacy_api_dictionary));
    G__oe_set_source_hook(&open_source);
    G__oe_set_loop_hook(&on_loop_check);
    {
        SavedSignals keep;
        // -DOPENEMERY: a mod's script can use engine extensions behind #ifdef and still run in
        // the original (docs/sim.md "Pursuits").
        char arg0[] = "openemery -DOPENEMERY";
        if (G__init_cint(arg0) == G__INIT_CINT_FAILURE) return make_error("the script interpreter failed to start");
    }
    // Level 4, CINT's default, compiles whole functions to bytecode; that compiler
    // miscompiles calls on 64-bit (crashes in Aim.script, docs/legacy/engine.md). Level 3
    // compiles loops only and interprets the rest.
    G__optimizemode(3);
    g_cint_initialized = true;
    return {};
}

// While one call into a script runs: whose it is and how long it may take. Every call gets
// the whole time limit; the caller's is restored afterwards.
class CallScope {
public:
    CallScope(LegacyScriptHost::Impl& host, ScriptId id)
        : host_(host), current_(host.current), active_(host.deadline_active), deadline_(host.deadline)
    {
        ++host_.script_depth;
        host_.current = id;
        if (host_.options.call_time_limit_ms != 0) {
            host_.deadline = Clock::now() + std::chrono::milliseconds(host_.options.call_time_limit_ms);
            host_.deadline_active = true;
        }
    }
    ~CallScope()
    {
        --host_.script_depth;
        host_.current = current_;
        host_.deadline_active = active_;
        host_.deadline = deadline_;
    }
    CallScope(const CallScope&) = delete;
    CallScope& operator=(const CallScope&) = delete;

private:
    LegacyScriptHost::Impl& host_;
    ScriptId current_;
    bool active_;
    Clock::time_point deadline_;
};

// What a call's own error messages say about it; earlier and later ones are not its.
std::optional<std::string> call_failure(const Script* s, std::size_t messages_before, std::string_view function)
{
    if (s == nullptr) return std::nullopt;
    for (std::size_t i = messages_before; i < s->messages.size(); ++i) {
        const ScriptMessage& message = s->messages[i];
        if (message.severity != ScriptMessage::Severity::Error) continue;
        std::string why = std::string(function) + " failed: " + message.text;
        if (message.line > 0) why += " (line " + std::to_string(message.line) + ")";
        return why;
    }
    return std::nullopt;
}

// Identifiers of a script, to keep only the constants of others that it can mean: a change
// of an unrelated one must not rebuild its library.
std::unordered_set<std::string_view> identifiers(std::string_view source)
{
    std::unordered_set<std::string_view> out;
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    for (std::size_t i = 0; i < source.size();) {
        if (!word(source[i])) {
            ++i;
            continue;
        }
        const std::size_t start = i;
        while (i < source.size() && word(source[i])) ++i;
        out.insert(source.substr(start, i - start));
    }
    return out;
}

} // namespace

Result<ScriptId> LegacyScriptHost::Impl::load(std::string_view path, std::string_view raw, std::string_view compiled)
{
    const ScriptId id = next_id++;
    if (scripts_by_id.size() <= id) scripts_by_id.resize(id + 1);
    scripts_by_id[id] = std::make_unique<Script>();
    active_scripts.push_back(id);
    Script& s = *scripts_by_id[id];
    s.path = std::string(path);
    // CINT knows the file by a name that is unique, has no ':' and ends like C++.
    std::string stem;
    for (char c : path.substr(path.find_last_of("/\\:") == std::string_view::npos ? 0 : path.find_last_of("/\\:") + 1)) {
        stem += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    }
    s.cint_name = "oe" + std::to_string(id) + "_" + stem + ".cxx";

    std::optional<PreprocessedScript> pre = read_preprocessed_legacy_script(raw, path, static_cast<int>(id));
    if (!pre && !compiled.empty()) pre = read_compiled_legacy_script(compiled, raw, path, static_cast<int>(id));
    PreprocessedScript pp = pre ? std::move(*pre)
                                : preprocess_legacy_script(text::decode_legacy_text(ByteView(
                                                               reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size())),
                                                           path, static_cast<int>(id));
    s.ns = pp.namespace_name;
    s.decls = std::move(pp.objects);
    s.source = std::make_unique<std::string>(std::move(pp.source));
    for (std::string& w : pp.warnings) {
        add_message(id, ScriptMessage{ScriptMessage::Severity::Warning, s.path, 0, std::move(w)});
    }

    const ScriptId saved_current = current;
    current = id;
    loading = id;
    G__oe_clear_error();
    const std::size_t errors_before = error_count(id);
    if (options.call_time_limit_ms != 0) {
        deadline = Clock::now() + std::chrono::milliseconds(options.call_time_limit_ms);
        deadline_active = true;
    }
    const int status = G__loadfile(s.cint_name.c_str());
    deadline_active = false;
    flush_output();
    loading = 0;
    G__oe_clear_error();

    Script& sr = *scripts_by_id[id];
    if (status != G__LOADFILE_SUCCESS) {
        G__unloadfile(sr.cint_name.c_str());
        G__oe_clear_error();
        flush_output();
        current = saved_current;
        last_failed = id;
        std::erase_if(constructed, [id](const Constructed& c) { return c.script == id; });
        std::vector<const void*> stale;
        for (const auto& [base, c] : commands) {
            if (c.script == id) stale.push_back(base);
        }
        for (const void* base : stale) remove_command(base);
        std::string why = "cannot load " + sr.path;
        for (const ScriptMessage& m : sr.messages) {
            if (m.severity == ScriptMessage::Severity::Error) {
                why += ": " + m.text + (m.line > 0 ? " (line " + std::to_string(m.line) + ")" : "");
                break;
            }
        }
        if (error_count(id) == errors_before) {
            add_message(id, ScriptMessage{ScriptMessage::Severity::Error, sr.path, 0,
                                          "the interpreter rejected the script without saying why"});
        }
        return make_error(why);
    }
    sr.loaded = true;
    populate_scope_cache(sr.ns_cache, sr.ns, sr.cint_name, sr.source.get());

    // Lists are copied as two words by both script engines. Remember
    // persistent roots here rather than relying on C++ copy constructors.
    G__ClassInfo scope(sr.ns.c_str());
    if (scope.IsValid()) {
        G__DataMemberInfo dm(scope);
        while (dm.Next()) {
            auto* type = dm.Type();
            if (!type || type->Type() != 'u' || dm.ArrayDim() || (dm.Property() & G__BIT_ISREFERENCE) ||
                type->Size() != static_cast<int>(2 * sizeof(std::uint32_t))) continue;
            const char* type_name = type->Name();
            if (!type_name) continue;
            std::string_view name = type_name;
            if (const auto pos = name.rfind("::"); pos != name.npos) name.remove_prefix(pos + 2);
            if (name != "ActorList" && name != "GameObjectList" && name != "PersonList" &&
                name != "VehicleList" && name != "OpenHouseList" && name != "PathList" &&
                name != "SpawnPointList" && name != "FireObjectList") continue;
            const auto* ptr = reinterpret_cast<const void*>(dm.Offset());
            if (legacy_api::bridge::valid_ptr(ptr)) sr.list_globals.push_back(ptr);
        }
    }

    // The objects the script constructed.
    sr.objects.reserve(sr.decls.size());
    for (const LegacyObjectDecl& d : sr.decls) {
        ScriptObject o;
        o.name = d.name;
        o.base = d.base;
        o.class_name = legacy_object_class_name(d.name);
        if (o.base == "MissionScript") {
            sr.has_mission_object = true;
            cached_mission_objects.emplace_back(id, o.name);
        }
        for (const Constructed& c : constructed) {
            if (c.script == id && c.object_name == d.name) o.base_address = c.base_address;
        }
        const std::string expr = "(long)&" + sr.ns + "::" + d.name;
        o.address = G__int(G__calc(expr.c_str()));
        G__oe_clear_error();
        flush_output();
        if (o.address == 0) {
            add_message(id, ScriptMessage{ScriptMessage::Severity::Error, sr.path, d.line,
                                          "object " + d.name + " was not created"});
        }
        populate_scope_cache(o.cache, sr.ns + "::" + o.class_name, sr.cint_name, sr.source.get());
        if (o.base_address != nullptr) {
            if (auto cmd_it = commands.find(o.base_address); cmd_it != commands.end()) {
                CommandFastMethods& fast = cmd_it->second.fast;
                fast.present_mask = 0;
                if (o.cache.has("CheckPossible")) fast.present_mask |= CommandFastMethods::kCheckPossible;
                if (o.cache.has("CheckGroupVisibility")) fast.present_mask |= CommandFastMethods::kCheckGroupVisibility;
                if (o.cache.has("CheckTarget")) fast.present_mask |= CommandFastMethods::kCheckTarget;
                if (o.cache.has("PushActions")) fast.present_mask |= CommandFastMethods::kPushActions;
                if (o.cache.has("PushActionsWithPosition")) {
                    fast.present_mask |= CommandFastMethods::kPushActionsWithPosition;
                }
                fast.check_possible = o.cache.unique_trivial("CheckPossible", 1);
                fast.check_group_visibility = o.cache.unique_trivial("CheckGroupVisibility", 1);
                fast.check_target = o.cache.unique_trivial("CheckTarget", 3);
                fast.push_actions = o.cache.unique_trivial("PushActions", 3);
                fast.push_actions_with_position = o.cache.unique_trivial("PushActionsWithPosition", 4);
            }
        }
        sr.objects.push_back(std::move(o));
    }
    if (sr.objects.size() > 4) {
        sr.object_index.reserve(sr.objects.size());
        for (std::size_t i = 0; i < sr.objects.size(); ++i) {
            sr.object_index.emplace(sr.objects[i].name, i);
        }
    }
    std::erase_if(constructed, [id](const Constructed& c) { return c.script == id; });
    if (native_enabled || engine_enabled) has_uncompiled_scripts = true;
    if (engine_enabled) drop_dependent_modules();
    current = saved_current;
    return id;
}

namespace {

bool is_known_legacy_class(std::string_view name)
{
    static constexpr std::string_view kClasses[] = {
        "Actor",          "CommandScript",    "Vector",           "GameObject",
        "OpenHouse",      "MoveResult",       "FireObject",       "ActionParameters",
        "ActionCallback", "ActorList",        "GameObjectList",   "PersonList",
        "VehicleList",    "FireObjectList",   "OpenHouseList",    "PathList",
        "SpawnPointList", "MissionScoring",   "MissionScript",    "Path",
        "Person",         "ScriptSerializer", "SpawnPoint",       "Vehicle",
        "GameDialog",     "EditorScript",     "SDialog",          "SDialogEvent",
    };
    for (std::string_view c : kClasses) {
        if (name == c) return true;
    }
    return false;
}

std::string strip_type_decorations(std::string_view raw)
{
    while (raw.starts_with("const ")) raw.remove_prefix(6);
    while (!raw.empty() && (raw.back() == '*' || raw.back() == '&' || raw.back() == ' ')) raw.remove_suffix(1);
    while (raw.starts_with("const ")) raw.remove_prefix(6);
    // Strip namespace qualification if present (e.g. "oe::legacy_api::GameObject")
    if (const std::size_t col = raw.rfind("::"); col != std::string_view::npos) {
        raw = raw.substr(col + 2);
    }
    return std::string(raw);
}

// Whether `source` gives `name` a string literal or an address as its initialiser.
bool initialised_from_address(std::string_view source, std::string_view name)
{
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_'; };
    const auto skip = [source](std::size_t i) {
        while (i < source.size() && std::isspace(static_cast<unsigned char>(source[i]))) ++i;
        return i;
    };
    for (std::size_t at = source.find(name); at != std::string_view::npos; at = source.find(name, at + 1)) {
        if (at > 0 && word(source[at - 1])) continue;
        std::size_t i = skip(at + name.size());
        if (i >= source.size() || source[i] != '=') continue;
        i = skip(i + 1);
        if (i < source.size() && (source[i] == '"' || source[i] == '&')) return true;
    }
    return false;
}

// Reflects one CINT G__DataMemberInfo into a native::VarBinding. Returns false to omit
// (e.g. PROCESS_ID or CLASS_* object instances).
bool reflect_cint_var(G__DataMemberInfo& dm, bool is_namespace_var, std::string_view source,
                      native::VarBinding& out)
{
    const char* raw_name = dm.Name();
    if (!raw_name || !*raw_name) return false;
    out = {};
    out.name = raw_name;
    if (is_namespace_var && out.name == "PROCESS_ID") return false;

    const G__long prop = dm.Property();
    out.is_const = (prop & G__BIT_ISCONSTANT) != 0;
    out.is_static = (prop & G__BIT_ISSTATIC) != 0;

    G__TypeInfo* ti = dm.Type();
    if (!ti) {
        out.supported = false;
        return true;
    }
    const int t = ti->Type();
    const char* tname_c = ti->Name();
    const std::string_view tname = tname_c ? std::string_view(tname_c) : std::string_view{};

    // Skip CLASS_<Obj> global instances (handled via ObjectMeta).
    if (is_namespace_var && t == 'u' && tname.find("CLASS_") != std::string_view::npos) {
        return false;
    }
    if ((prop & G__BIT_ISREFERENCE) != 0) {
        out.supported = false;
        return true;
    }

    switch (t) {
    case 'g':
#ifdef G__BOOL4BYTE
#error "native_runtime.hpp, OeBool: CINT's bool is one byte"
#endif
        out.cpp_type = "::oe_rt::OeBool";
        break;
    case 'i': out.cpp_type = "int"; break;
    case 'h': out.cpp_type = "unsigned int"; break;
    case 's': out.cpp_type = "short"; break;
    case 'r': out.cpp_type = "unsigned short"; break;
    case 'l': out.cpp_type = "long"; break;
    case 'k': out.cpp_type = "unsigned long"; break;
    case 'c': out.cpp_type = "char"; break;
    case 'b': out.cpp_type = "unsigned char"; break;
    case 'f': out.cpp_type = "float"; break;
    case 'd': out.cpp_type = "double"; break;
    case 'C':
        out.cpp_type = out.is_const ? "const char*" : "char*";
        out.is_cstr = true;
        break;
    case 'I': out.cpp_type = "int*"; break;
    case 'F': out.cpp_type = "float*"; break;
    case 'D': out.cpp_type = "double*"; break;
    case 'Y': out.cpp_type = "void*"; break;
    case 'u': {
        if ((prop & G__BIT_ISENUM) != 0) {
            out.cpp_type = "int";
        } else {
            const std::string clean = strip_type_decorations(tname);
            if (is_known_legacy_class(clean)) {
                out.cpp_type = clean;
            } else {
                out.supported = false;
                return true;
            }
        }
        break;
    }
    case 'U': {
        const std::string clean = strip_type_decorations(tname);
        if (is_known_legacy_class(clean)) {
            out.cpp_type = clean + "*";
        } else {
            out.supported = false;
            return true;
        }
        break;
    }
    default:
        out.supported = false;
        return true;
    }

    const int ndim = dm.ArrayDim();
    for (int d = 0; d < ndim; ++d) {
        const G__long sz = dm.MaxIndex(d);
        if (sz <= 0) {
            out.supported = false;
            return true;
        }
        out.dims.push_back(static_cast<std::size_t>(sz));
    }
    if (t == 'c' && out.dims.size() == 1) out.is_cstr = true;

    // Extract compile-time constant values from CINT namespace storage. Never a value that
    // is an address: it differs on every run, so it would miss the cache and mean nothing
    // there. A scalar char can hold one (`const char X = "text";`, the low byte of where the
    // literal is) and so stays in its live slot, as does a number initialised that way.
    const bool address = out.dims.empty() && (t == 'c' || t == 'b' || initialised_from_address(source, out.name));
    if (is_namespace_var && out.is_const && !address) {
        const G__long addr = dm.Offset();
        if (addr != 0 && static_cast<std::uintptr_t>(addr) >= 4096u) {
            const void* ptr = reinterpret_cast<const void*>(addr);
            if (out.dims.empty()) {
                switch (t) {
                case 'i': out.const_int = *static_cast<const int*>(ptr); break;
                case 'h': out.const_int = static_cast<std::int64_t>(*static_cast<const unsigned int*>(ptr)); break;
                case 's': out.const_int = *static_cast<const short*>(ptr); break;
                case 'r': out.const_int = *static_cast<const unsigned short*>(ptr); break;
                case 'l': out.const_int = static_cast<std::int64_t>(*static_cast<const G__long*>(ptr)); break;
                case 'g': out.const_int = (*static_cast<const unsigned char*>(ptr) != 0) ? 1 : 0; break;
                case 'f': out.const_float = *static_cast<const float*>(ptr); break;
                case 'd': out.const_float = *static_cast<const double*>(ptr); break;
                case 'u':
                    if ((prop & G__BIT_ISENUM) != 0) out.const_int = *static_cast<const int*>(ptr);
                    break;
                default: break;
                }
            } else if (t == 'c' && out.dims.size() == 1) {
                const char* s = static_cast<const char*>(ptr);
                const std::size_t len = ::strnlen(s, out.dims[0]);
                out.const_str = std::string(s, len);
            }
        }
    }
    return true;
}

} // namespace

void LegacyScriptHost::Impl::compile_pending_scripts()
{
    if (!has_uncompiled_scripts) return;
    has_uncompiled_scripts = false;
    if (native_enabled && !native_compiler) {
        native_compiler = std::make_unique<native::NativeCompiler>(options.native_cache_dir, options.native_compiler);
        if (native_compiler->available()) {
            native_runtime.abi_version = OE_NATIVE_ABI_VERSION;
            native_runtime.check_deadline = &on_loop_check;
            native_runtime.register_literal_cap = nullptr;
            native_runtime.call_cint = nullptr;
        } else {
            native_note("no machine code for scripts: " + native_compiler->problem());
            native_compiler.reset();
            native_enabled = false;
        }
    }
    if (!native_enabled && !engine_enabled) return;

    std::vector<native::ScriptInput> batch_inputs;
    std::vector<ScriptId> batch_ids;

    // Collect cross-script const globals from all loaded scripts (CINT change 24)
    std::vector<native::VarBinding> all_consts;
    for (const ScriptId id : active_scripts) {
        Script& s = *find(id);
        if (!s.loaded || !s.source) continue;
        G__ClassInfo ns(s.ns.c_str());
        if (!ns.IsValid()) continue;
        G__DataMemberInfo dm(ns);
        while (dm.Next()) {
            native::VarBinding vb;
            if (reflect_cint_var(dm, true, *s.source, vb) && vb.supported && vb.is_const &&
                (vb.const_int.has_value() || vb.const_str.has_value())) {
                all_consts.push_back(std::move(vb));
            }
        }
    }

    for (const ScriptId id : active_scripts) {
        Script& s = *find(id);
        if (!s.loaded || s.native_attempted || !s.source) continue;
        s.native_attempted = true;

        native::ScriptInput in;
        in.script_index = static_cast<std::uint32_t>(batch_inputs.size());
        in.path = s.path;
        in.ns = s.ns;
        in.source = *s.source;
        in.process_id = static_cast<int>(id);
        const std::unordered_set<std::string_view> used = identifiers(*s.source);
        for (const native::VarBinding& c : all_consts) {
            if (used.contains(c.name)) in.cross_script_consts.push_back(c);
        }

        // Reflect namespace globals
        G__ClassInfo ns(s.ns.c_str());
        if (ns.IsValid()) {
            G__DataMemberInfo dm(ns);
            while (dm.Next()) {
                native::VarBinding vb;
                if (reflect_cint_var(dm, true, *s.source, vb)) in.globals.push_back(std::move(vb));
            }
        }

        // Reflect ScriptObject classes and their member fields
        for (const ScriptObject& o : s.objects) {
            if (o.address == 0) continue;
            native::ObjectMeta om;
            om.name = o.name;
            om.class_name = o.class_name;
            om.base = o.base;
            G__ClassInfo cls((s.ns + "::" + o.class_name).c_str());
            if (cls.IsValid()) {
                G__DataMemberInfo dm(cls);
                while (dm.Next()) {
                    native::VarBinding vb;
                    if (reflect_cint_var(dm, false, *s.source, vb)) om.members.push_back(std::move(vb));
                }
            }
            in.objects.push_back(std::move(om));
        }

        batch_inputs.push_back(std::move(in));
        batch_ids.push_back(id);
    }

    if (batch_inputs.empty()) return;

    if (engine_enabled) {
        const auto start = std::chrono::steady_clock::now();
        const std::size_t before = native_stats.functions_engine;
        const std::size_t before_total = native_stats.functions_seen;
        for (std::size_t i = 0; i < batch_inputs.size(); ++i) run_on_engine(batch_ids[i], batch_inputs[i]);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        native_stats.engine_ms += ms;
        const std::size_t total = native_stats.functions_seen - before_total;
        const std::size_t done = native_stats.functions_engine - before;
        char line[160];
        std::snprintf(line, sizeof line, "script engine: %zu scripts, %zu functions compiled, %zu interpreted, %.0f ms",
                      batch_inputs.size(), done, total - done, ms);
        native_note(line);
    }
    if (!native_enabled) return;

    // Several libraries, a script's one chosen by its path: they build in parallel, a change
    // in one script rebuilds only a part, and one that fails leaves the others. Scripts do not
    // call each other's code, and constants of other scripts are copied into each input.
    constexpr std::size_t kSourcePerLibrary = 150 * 1024;
    constexpr std::size_t kMaxLibraries = 8;
    std::size_t bytes = 0;
    for (const native::ScriptInput& in : batch_inputs) bytes += in.source.size();
    const std::size_t count = std::min(kMaxLibraries, bytes / kSourcePerLibrary + 1);
    std::vector<native::BuildJob> jobs(count);
    for (std::size_t i = 0; i < batch_inputs.size(); ++i) {
        std::uint32_t hash = 2166136261u; // FNV-1a: the same on every run
        for (const char c : batch_inputs[i].path) hash = (hash ^ static_cast<unsigned char>(c)) * 16777619u;
        native::BuildJob& job = jobs[hash % count];
        batch_inputs[i].script_index = static_cast<std::uint32_t>(job.scripts.size());
        job.scripts.push_back(std::move(batch_inputs[i]));
        job.script_ids.push_back(batch_ids[i]);
    }
    for (native::BuildJob& job : jobs) {
        if (job.scripts.empty()) continue;
        job.key = native_compiler->key(job.scripts);
        native::BuildResult cached = native_compiler->find_cached(std::move(job));
        if (cached.cache_hit) {
            publish_native(std::move(cached)); // in use from this call on
        } else {
            native_compiler->submit(std::move(cached.job));
        }
    }
}

bool LegacyScriptHost::Impl::resolve_slot(Variables& variables, ScriptId id, const OeNativeSlotDesc& desc,
                                          void*& out_ptr, std::ptrdiff_t& out_offset) const
{
    const Script* s = find(id);
    if (s == nullptr || !s->loaded) return false;
    const std::string_view object = desc.object_name != nullptr ? desc.object_name : "";
    std::string scope = s->ns;
    if (!object.empty()) {
        const ScriptObject* o = s->find_object(object);
        if (o == nullptr) return false;
        if (desc.is_base_ptr) {
            out_ptr = o->base_address;
            return true;
        }
        scope += "::" + o->class_name;
    }
    auto [it, added] = variables.try_emplace(scope);
    if (added) {
        G__ClassInfo info(scope.c_str());
        if (info.IsValid()) {
            G__DataMemberInfo dm(info);
            while (dm.Next()) {
                if (dm.Name() != nullptr) it->second.try_emplace(dm.Name(), dm.Offset());
            }
        }
    }
    const auto found = it->second.find(desc.member_name != nullptr ? desc.member_name : "");
    if (found == it->second.end()) return false;
    if (desc.is_offset) {
        if (found->second < 0) return false;
        out_offset = static_cast<std::ptrdiff_t>(found->second);
        return true;
    }
    if (found->second == 0) return false;
    out_ptr = reinterpret_cast<void*>(found->second);
    return true;
}

CachedMethod* LegacyScriptHost::Impl::method_for(Script& s, std::string_view object, std::string_view name,
                                                 int min_args, int max_args)
{
    ScopeCache* cache = &s.ns_cache;
    if (!object.empty()) {
        const ScriptObject* o = s.find_object(object);
        if (o == nullptr) return nullptr;
        cache = &s.objects[static_cast<std::size_t>(o - s.objects.data())].cache;
    }
    CachedMethod* match = nullptr;
    for (CachedMethod& cm : cache->methods) {
        if (cm.name != name || static_cast<int>(cm.narg) != max_args ||
            static_cast<int>(cm.narg - std::min(cm.ndefault, cm.narg)) != min_args) {
            continue;
        }
        if (match != nullptr) return nullptr;
        match = &cm;
    }
    return match != nullptr && match->native_allowed ? match : nullptr;
}

void LegacyScriptHost::Impl::drop_dependent_modules()
{
    for (const ScriptId id : active_scripts) {
        Script& s = *find(id);
        if (!s.module || !s.module->uses_other_scripts) continue;
        for (CachedMethod& cm : s.ns_cache.methods) cm.engine = nullptr;
        for (ScriptObject& o : s.objects) {
            for (CachedMethod& cm : o.cache.methods) cm.engine = nullptr;
        }
        native_stats.functions_seen -= s.module->total;
        native_stats.functions_engine -= s.module->total - s.module->skipped.size();
        retired_modules.push_back(std::move(s.module)); // one of its functions may be running
        s.native_attempted = false;
        has_uncompiled_scripts = true;
    }
}

void LegacyScriptHost::Impl::run_on_engine(ScriptId id, const native::ScriptInput& input)
{
    Script& s = *find(id);
    Variables variables;
    s.module = vm::compile_script(input, [&](const OeNativeSlotDesc& desc, void*& address, std::ptrdiff_t& offset) {
        return resolve_slot(variables, id, desc, address, offset);
    });
    for (const vm::Export& e : s.module->exports) {
        if (CachedMethod* cm = method_for(s, e.object, e.name, e.min_args, e.max_args)) cm->engine = e.function;
    }
    native_stats.functions_seen += s.module->total;
    native_stats.functions_engine += s.module->total - s.module->skipped.size();
    static const bool verbose = std::getenv("OE_SCRIPT_ENGINE_VERBOSE") != nullptr;
    if (!verbose) return;
    for (const native::SkippedFunction& f : s.module->skipped) {
        native_note("interpreted: " + s.path + " " + f.class_name + "::" + f.func_name + ": " + f.reason);
    }
}

void LegacyScriptHost::Impl::publish_native()
{
    for (native::BuildResult& result : native_compiler->take_finished()) publish_native(std::move(result));
}

void LegacyScriptHost::Impl::publish_native(native::BuildResult result)
{
    const auto live = static_cast<std::size_t>(std::count_if(
        result.job.script_ids.begin(), result.job.script_ids.end(), [this](ScriptId id) { return find(id) != nullptr; }));
    if (live == 0) return;
    char seconds[32];
    std::snprintf(seconds, sizeof seconds, "%.1f s", result.milliseconds / 1000.0);
    if (!result.ok) {
        ++native_stats.libraries_failed;
        native_note("scripts not compiled, " + std::to_string(live) + " scripts stay interpreted (" +
                    (result.cache_hit ? std::string("it failed before") : seconds) + "): " + result.first_error);
        return;
    }

    Variables variables;
    const auto resolver = [this, &variables](ScriptId sid, const OeNativeSlotDesc& desc, void*& out_ptr,
                                             std::ptrdiff_t& out_offset) {
        return resolve_slot(variables, sid, desc, out_ptr, out_offset);
    };

    std::string why;
    std::unique_ptr<native::LoadedBatch> batch =
        native_compiler->load(result.job.key, result.job.script_ids, &native_runtime, resolver, &why);
    if (!batch) {
        native_note("scripts stay interpreted, loading the compiled library failed: " + why);
        if (result.cache_hit) {
            // A damaged or outdated file: build it anew.
            native_compiler->discard(result.job.key);
            native_compiler->submit(std::move(result.job));
        } else {
            ++native_stats.libraries_failed;
            native_compiler->mark_failed(result.job.key, why);
        }
        return;
    }

    native_stats.scripts_compiled += live;
    native_stats.functions_total += result.functions_total;
    native_stats.functions_native += result.functions_native;
    const std::size_t interpreted = result.functions_total - std::min(result.functions_total, result.functions_native);
    native_stats.functions_fallback += interpreted;
    if (result.cache_hit) ++native_stats.cache_hits;
    else ++native_stats.cache_misses;

    for (std::uint32_t i = 0; i < batch->info->num_functions; ++i) {
        const OeNativeFnEntry& fn = batch->info->functions[i];
        if (fn.invoke == nullptr || fn.script_index >= batch->script_ids.size() || batch->unbound[fn.script_index]) {
            continue;
        }
        Script* s = find(batch->script_ids[fn.script_index]);
        if (s == nullptr || !s->loaded) continue;
        const std::string_view object = fn.object_name != nullptr ? fn.object_name : "";
        if (CachedMethod* cm = method_for(*s, object, fn.func_name, fn.min_args, fn.max_args)) cm->native = &fn;
    }

    std::string line = "scripts compiled: " + std::to_string(live) + " scripts, " +
                       std::to_string(result.functions_native) + " functions native, " +
                       std::to_string(interpreted) + " interpreted, " +
                       (result.cache_hit ? std::string("from the cache") : "built in " + std::string(seconds));
    if (!result.first_error.empty()) line += "; first error: " + result.first_error;
    native_note(line);
    native_batches.push_back(std::move(batch));
}

Result<Value> LegacyScriptHost::Impl::invoke_native(ScriptId id, const ScopeCache& scope, G__long address,
                                                    const CachedMethod& cm, std::string_view function,
                                                    std::span<const Value> args)
{
    OeNativeVal argv_stack[16];
    std::vector<OeNativeVal> argv_heap;
    OeNativeVal* argv = argv_stack;
    if (args.size() > 16) {
        argv_heap.resize(args.size());
        argv = argv_heap.data();
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        OeNativeVal& dst = argv[i];
        dst = {};
        if (const auto* b = std::get_if<bool>(&args[i])) {
            dst.kind = OeNativeValKind::Bool;
            dst.i64 = *b ? 1 : 0;
        } else if (const auto* iv = std::get_if<std::int64_t>(&args[i])) {
            dst.kind = OeNativeValKind::Int64;
            dst.i64 = *iv;
        } else if (const auto* dv = std::get_if<double>(&args[i])) {
            dst.kind = OeNativeValKind::Double;
            dst.f64 = *dv;
        } else if (const auto* sv = std::get_if<std::string>(&args[i])) {
            dst.kind = OeNativeValKind::CStr;
            dst.ptr = const_cast<char*>(sv->c_str());
        } else if (const auto* obj = std::get_if<ObjectRef>(&args[i])) {
            dst.kind = OeNativeValKind::Ptr;
            dst.ptr = obj->address;
            dst.type_name = obj->type.c_str();
        }
    }

    const CallScope call_scope(*this, id);
    const Script* script = find(id);
    const std::size_t messages_before = script ? script->messages.size() : 0;
    detail::ScriptTiming timing(static_cast<bool>(options.slow_call_log));
    OeNativeVal ret{};
    OeNativeError err{};
    void* const self = reinterpret_cast<void*>(address);
    const int argc = static_cast<int>(args.size());
    const int rc = cm.native != nullptr ? cm.native->invoke(self, argc, argv, &ret, &err)
                                        : vm::run(*cm.engine, self, argc, argv, &ret, &err, &on_loop_check);
    const auto summary = timing.slow_summary(std::chrono::milliseconds(options.slow_call_ms));
    if (!summary.empty()) {
        std::string label = address ? scope.scope_name : "";
        if (label.starts_with("CLASS_")) label.erase(0, 6);
        if (!label.empty()) label += "::";
        options.slow_call_log("slow script " + (script ? script->path : std::string{}) + " " + label +
                              std::string(function) + " " + summary + " (compiled)");
    }

    const bool failed = rc != 0 || err.failed;
    if (failed) {
        ScriptMessage m;
        m.severity = ScriptMessage::Severity::Error;
        script = find(id);
        m.file = err.file[0] ? std::string(err.file) : (script ? script->path : std::string{});
        m.line = err.line;
        m.text = err.message[0] ? std::string(err.message) : (std::string(function) + " failed");
        native_running_override = err.running[0] ? std::string(err.running) : std::string(function);
        add_message(id, std::move(m));
    }
    flush_output(); // reports the error while the override holds
    native_running_override.reset();
    // As in invoke(): errors of calls nested in this one fail it too.
    if (std::optional<std::string> why = call_failure(find(id), messages_before, function)) {
        return make_error(*why);
    }
    if (failed) return make_error(std::string(function) + " failed");

    switch (ret.kind) {
    case OeNativeValKind::Void:
        return Value{std::monostate{}};
    case OeNativeValKind::Bool:
        return Value{ret.i64 != 0};
    case OeNativeValKind::Int64:
        return Value{ret.i64};
    case OeNativeValKind::Double:
        return Value{ret.f64};
    case OeNativeValKind::CStr: {
        if (ret.ptr == nullptr) return Value{std::monostate{}};
        const auto value = reinterpret_cast<std::uintptr_t>(ret.ptr);
        if (value < 4096u || value == static_cast<std::uintptr_t>(-1)) {
            return make_error(std::string(function) + " returned an invalid string pointer");
        }
        return Value{std::string(static_cast<const char*>(ret.ptr))};
    }
    case OeNativeValKind::Ptr:
        return Value{ObjectRef{cm.return_class, ret.ptr}};
    }
    return Value{std::monostate{}};
}

void LegacyScriptHost::Impl::unload(ScriptId id)
{
    Script* s = find(id);
    if (s == nullptr) return;
    // A library being compiled for this script keeps copies only; publishing skips it. Its
    // compiled entries go with the ScopeCaches.
    if (s->loaded) {
        const ScriptId saved = current;
        current = id;
        ++script_depth; // destructors run
        s->list_globals.clear();
        G__unloadfile(s->cint_name.c_str());
        G__oe_clear_error();
        flush_output();
        --script_depth;
        current = saved;
    }
    if (s->has_mission_object) {
        std::erase_if(cached_mission_objects, [id](const auto& entry) { return entry.first == id; });
    }
    std::erase(active_scripts, id);
    if (script_depth != 0 && s->module) retired_modules.push_back(std::move(s->module));
    scripts_by_id[id].reset();
    if (engine_enabled && loading == 0) drop_dependent_modules();
}

Result<Value> LegacyScriptHost::Impl::invoke(ScriptId id, const ScopeCache& scope, G__long address,
                                             std::string_view function, std::span<const Value> args)
{
    const CachedMethod* cm = scope.resolve(function, args.size());
    if (cm == nullptr) {
        return make_error("no function " + std::string(function) + " with " + std::to_string(args.size()) +
                          " parameters in " + scope.scope_name);
    }

    // Declarative fast-path: skip CINT entirely for provably side-effect-free trivial bodies,
    // except when slow_call_log is configured with a 0 ms threshold (deterministic log tests).
    if (cm->trivial != TrivialMethodResult::None && !(options.slow_call_log && options.slow_call_ms == 0)) {
        switch (cm->trivial) {
        case TrivialMethodResult::ReturnVoid:
            return Value{std::monostate{}};
        case TrivialMethodResult::ReturnTrue:
            return Value{true};
        case TrivialMethodResult::ReturnFalse:
            return Value{false};
        case TrivialMethodResult::None:
            break;
        }
    }

    // The API's call reports come from the interpreter's stubs, so reporting runs everything there.
    if ((cm->native != nullptr || cm->engine != nullptr) && !detail::g_api_report_active) {
        return invoke_native(id, scope, address, *cm, function, args);
    }

    if (call_depth == call_stack.size()) {
        call_stack.push_back(std::make_unique<G__CallFunc>());
    }
    G__CallFunc& call = *call_stack[call_depth++];
    struct DepthGuard {
        std::size_t& depth;
        G__CallFunc& cf;
        ~DepthGuard()
        {
            cf.SetFunc(G__MethodInfo());
            --depth;
        }
    } depth_guard{call_depth, call};

    call.SetFunc(cm->method);
    call.ResetArg();
    const std::size_t n_params = cm->params.size();
    for (std::size_t i = 0; i < args.size() && i < n_params; ++i) {
        const CachedParam& p = cm->params[i];
        const Value& arg = args[i];
        G__value v = G__null;
        if (const auto* obj = std::get_if<ObjectRef>(&arg)) {
            const auto ptr = reinterpret_cast<G__long>(obj->address);
            G__letint(&v, p.type == 'u' || std::isupper(p.type) ? p.type : 'U', ptr);
            v.ref = p.type == 'u' ? ptr : 0;
        } else if (const auto* str = std::get_if<std::string>(&arg)) {
            G__letint(&v, 'C', reinterpret_cast<G__long>(str->c_str()));
        } else if (p.type == 'f' || p.type == 'd') {
            G__letdouble(&v, p.type, as_double(arg));
        } else {
            G__letint(&v, p.type, static_cast<G__long>(as_integer(arg)));
        }
        v.tagnum = p.tagnum;
        v.typenum = p.typenum;
        call.SetArg(v);
    }

    const CallScope call_scope(*this, id);
    const Script* script = find(id);
    const std::size_t messages_before = script ? script->messages.size() : 0;
    G__oe_clear_error();
    // Like G__calc: remember the dictionary, and after an error undo what the failed
    // call half-defined and reset the interpreter's error state.
    G__storerewindposition();
    detail::ScriptTiming timing(static_cast<bool>(options.slow_call_log));
    G__value result = call.Execute(reinterpret_cast<void*>(address));
    const auto summary = timing.slow_summary(std::chrono::milliseconds(options.slow_call_ms));
    if (!summary.empty()) {
        std::string label = address ? scope.scope_name : "";
        if (label.starts_with("CLASS_")) label.erase(0, 6);
        if (!label.empty()) label += "::";
        options.slow_call_log("slow script " + (script ? script->path : std::string{}) + " " +
                              label + std::string(function) + " " + summary);
    }
    const bool cint_error = G__oe_error_state() != 0;
    G__security_recover(nullptr);
    G__oe_clear_error();
    flush_output();

    // Logs and warnings share the message list with errors. Only this call's
    // messages can explain its failure, even after an earlier call failed.
    if (std::optional<std::string> why = call_failure(find(id), messages_before, function)) {
        return make_error(*why);
    }
    if (cint_error) return make_error(std::string(function) + " failed");
    // CINT uses small integers and -1 for objects that exist only during compilation.
    if (result.type == 'C') {
        const auto address_value = static_cast<std::uintptr_t>(G__int(result));
        if ((address_value && address_value < 4096) || G__int(result) == -1) {
            return make_error(std::string(function) + " returned an invalid string pointer");
        }
    }
    return from_cint(result);
}

// ---------------------------------------------------------------- public interface

LegacyScriptHost::LegacyScriptHost(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) { g_public_host = this; }

Result<std::unique_ptr<LegacyScriptHost>> LegacyScriptHost::create(const vfs::Vfs& vfs)
{
    return create(vfs, Options{});
}

Result<std::unique_ptr<LegacyScriptHost>> LegacyScriptHost::create(const vfs::Vfs& vfs, Options options)
{
    if (g_host != nullptr) return make_error("a legacy script host exists already (one per process)");
    auto impl = std::make_unique<Impl>(vfs, std::move(options));
    g_host = impl.get();
    if (Result<void> r = init_cint(); !r) {
        g_host = nullptr;
        return r.error();
    }
    return std::unique_ptr<LegacyScriptHost>(new LegacyScriptHost(std::move(impl)));
}

LegacyScriptHost::~LegacyScriptHost()
{
    // First: quitting must not wait for a compiler.
    impl_->native_compiler.reset();
    impl_->native_enabled = false;
    impl_->engine_enabled = false;
    finish_report();
    if (sim::Simulation* prev = detail::bridge_simulation(); prev != nullptr) {
        prev->set_command_handler({});
        prev->set_timer_handler({});
        prev->set_custom_action_handler({});
        prev->set_event_handler({});
        prev->set_mission_handler({});
        prev->set_ui_handler({});
        prev->set_callout_handler({});
        prev->set_hook_handler({});
    }
    detail::set_bridge_simulation(nullptr);
    // Unload in reverse order; CINT itself stays initialized for the next host.
    while (!impl_->active_scripts.empty()) impl_->unload(impl_->active_scripts.back());
    g_public_host = nullptr;
    g_host = nullptr;
}

const std::string& LegacyScriptHost::pending_map() const { return impl_->pending_map; }

void LegacyScriptHost::set_simulation(sim::Simulation* sim)
{
    bind_simulation(sim, false);
}

void LegacyScriptHost::continue_mission(sim::Simulation& sim)
{
    bind_simulation(&sim, true);
}

void LegacyScriptHost::bind_simulation(sim::Simulation* sim, bool continuing)
{
    if (sim::Simulation* prev = detail::bridge_simulation(); prev != nullptr && prev != sim) {
        prev->set_command_handler({});
        prev->set_timer_handler({});
        prev->set_custom_action_handler({});
        prev->set_event_handler({});
        prev->set_mission_handler({});
        prev->set_ui_handler({});
        prev->set_callout_handler({});
        prev->set_hook_handler({});
    }
    impl_->pending_map.clear();
    impl_->current_command.clear();
    detail::set_bridge_simulation(sim, continuing);
    if (sim != nullptr) {
        sim->set_command_handler(
            [](const sim::Simulation::ScriptCommandCall& call) { detail::execute_queued_command(call); },
            [this](std::string_view name) { return find_command(name) != nullptr; });
        sim->set_timer_handler(
            [](const sim::Simulation::TimerCall& call) { detail::run_timer_callback(call); });
        sim->set_custom_action_handler([](const sim::Simulation::CustomActionCall& call) {
            detail::run_custom_action_callback(call);
        });
        sim->set_event_handler(
            [](const sim::Simulation::EventCall& call) { detail::run_event_callback(call); });
        sim->set_hook_handler([](const sim::HookCall& call) { return detail::run_hook_callback(call); });
        sim->set_mission_handler([host = impl_.get()](const sim::MissionCall& call) {
            // Only the callback itself sees the parameters, not commands it invokes.
            struct Restore {
                Impl::MissionContext& context;
                Impl::MissionContext previous;
                ~Restore() { context = previous; }
            } restore{host->mission_context, host->mission_context};
            host->mission_context = {&call, host->script_depth + 1};
            return detail::run_mission_call(call);
        });
        sim->set_ui_handler([](const sim::WidgetInput& input) { detail::run_ui_callback(input); });
        sim->set_callout_handler(
            [](const sim::Simulation::CalloutCall& call) { return detail::run_callout_method(call); });
    }
}

void LegacyScriptHost::set_game_string(std::function<std::optional<std::string>(std::string_view key)> lookup)
{
    impl_->game_string = std::move(lookup);
}

Result<ScriptId> LegacyScriptHost::load(std::string_view path)
{
    Result<Bytes> data = impl_->vfs.read(path);
    if (!data) return make_error("cannot read " + std::string(path) + ": " + data.error().message);
    // A baked mod's preprocessed copy; it is used only if it was made from these bytes.
    const std::string beside = std::string(path) + std::string(kCompiledScriptSuffix);
    Bytes compiled;
    if (impl_->vfs.exists(beside)) {
        if (Result<Bytes> found = impl_->vfs.read(beside)) compiled = std::move(*found);
    }
    return impl_->load(path, std::string_view(reinterpret_cast<const char*>(data->data()), data->size()),
                       std::string_view(reinterpret_cast<const char*>(compiled.data()), compiled.size()));
}

Result<ScriptId> LegacyScriptHost::load_source(std::string_view path, std::string_view source)
{
    return impl_->load(path, source);
}

void LegacyScriptHost::unload(ScriptId id) { impl_->unload(id); }

std::string_view LegacyScriptHost::path(ScriptId id) const
{
    const Script* s = impl_->find(id);
    return s != nullptr ? std::string_view(s->path) : std::string_view();
}

std::vector<ScriptObjectInfo> LegacyScriptHost::objects(ScriptId id) const
{
    std::vector<ScriptObjectInfo> out;
    if (const Script* s = impl_->find(id)) {
        for (const ScriptObject& o : s->objects) out.push_back({o.name, o.base});
    }
    return out;
}

std::span<const ScriptMessage> LegacyScriptHost::messages(ScriptId id) const
{
    const Script* s = impl_->find(id);
    return s != nullptr ? std::span<const ScriptMessage>(s->messages) : std::span<const ScriptMessage>();
}

ScriptId LegacyScriptHost::last_failed_load() const { return impl_->last_failed; }

bool LegacyScriptHost::has_function(ScriptId id, std::string_view name) const
{
    const Script* s = impl_->find(id);
    return s != nullptr && s->loaded && s->ns_cache.has(name);
}

Result<Value> LegacyScriptHost::call_function(ScriptId id, std::string_view name, std::span<const Value> args)
{
    impl_->service_native();
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return make_error("no such script");
    if (!s->ns_cache.valid) return make_error("the script's namespace is missing");
    return impl_->invoke(id, s->ns_cache, 0, name, args);
}

Result<void> LegacyScriptHost::start_mission(std::string_view path)
{
    const Result<ScriptId> id = load(path);
    if (!id) return id.error();
    return run_on_load(*id);
}

Result<void> LegacyScriptHost::run_on_load(ScriptId id)
{
    if (!has_function(id, "OnLoad")) return {};
    constexpr std::uint32_t kStartLimitMs = 120000;
    const std::uint32_t limit = impl_->options.call_time_limit_ms;
    if (limit != 0) impl_->options.call_time_limit_ms = std::max(limit, kStartLimitMs);
    const Result<Value> run = call_function(id, "OnLoad");
    impl_->options.call_time_limit_ms = limit;
    if (!run) return run.error();
    return {};
}

Result<void> LegacyScriptHost::start_campaign_mission(std::string_view path)
{
    if (detail::bridge_simulation() == nullptr) return make_error("no simulation to run the mission in");
    const Result<ScriptId> id = load(path);
    if (!id) return id.error();
    std::vector<std::string> missions;
    for (const ScriptObjectInfo& o : objects(*id)) {
        if (o.base == "MissionScript") missions.push_back(o.name);
    }
    if (missions.empty()) return make_error(std::string(path) + " declares no MissionScript object");
    oe::legacy_api::bridge::execute(sim::cmd::SetMissionActive{true});
    constexpr std::uint32_t kStartLimitMs = 120000;
    const std::uint32_t limit = impl_->options.call_time_limit_ms;
    if (limit != 0) impl_->options.call_time_limit_ms = std::max(limit, kStartLimitMs);
    Result<void> result;
    for (const std::string& object : missions) {
        if (!has_method(*id, object, "Start")) continue;
        const Result<Value> run = call_method(*id, object, "Start");
        if (!run) result = run.error();
    }
    impl_->options.call_time_limit_ms = limit;
    return result;
}

bool LegacyScriptHost::has_method(ScriptId id, std::string_view object, std::string_view method) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return false;
    const ScriptObject* o = s->find_object(object);
    return o != nullptr && o->cache.has(method);
}

Result<Value> LegacyScriptHost::call_method(ScriptId id, std::string_view object, std::string_view method,
                                            std::span<const Value> args)
{
    impl_->service_native();
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return make_error("no such script");
    const ScriptObject* o = s->find_object(object);
    if (o == nullptr || o->address == 0) return make_error("no object " + std::string(object) + " in " + s->path);
    if (!o->cache.valid) return make_error("the class of object " + std::string(object) + " is missing");
    return impl_->invoke(id, o->cache, o->address, method, args);
}

namespace {

std::vector<LegacyScriptHost::FunctionSignature> signatures_of(G__ClassInfo& scope, std::string_view class_name)
{
    std::vector<LegacyScriptHost::FunctionSignature> out;
    if (!scope.IsValid()) return out;
    G__MethodInfo m(scope);
    while (m.Next()) {
        const std::string_view name = m.Name();
        if (name.empty() || name == class_name || name.front() == '~' || name.rfind("operator", 0) == 0) continue;
        LegacyScriptHost::FunctionSignature sig;
        sig.name = std::string(name);
        sig.returns = m.Type()->Name() != nullptr ? m.Type()->Name() : "";
        G__MethodArgInfo a(m);
        while (a.Next()) sig.parameters.emplace_back(a.Type()->Name());
        out.push_back(std::move(sig));
    }
    return out;
}

} // namespace

std::vector<LegacyScriptHost::FunctionSignature> LegacyScriptHost::functions(ScriptId id) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded || !s->ns_cache.valid) return {};
    return signatures_of(*s->ns_cache.class_info, {});
}

std::vector<LegacyScriptHost::FunctionSignature> LegacyScriptHost::methods(ScriptId id, std::string_view object) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return {};
    const ScriptObject* o = s->find_object(object);
    if (o == nullptr || !o->cache.valid) return {};
    return signatures_of(*o->cache.class_info, o->class_name);
}

const CommandInfo* LegacyScriptHost::find_command(std::string_view name) const { return impl_->find_command(name); }

std::vector<const CommandInfo*> LegacyScriptHost::commands() const
{
    return impl_->command_order;
}

const std::string& LegacyScriptHost::current_command() const { return impl_->current_command; }

void LegacyScriptHost::set_current_command(std::string_view name) { detail::set_current_command(name); }

void LegacyScriptHost::compile_native()
{
    Impl& impl = *impl_;
    impl.service_native();
    // A cached library that does not load is built again, so look until nothing is left.
    while (impl.native_compiler && impl.script_depth == 0 && impl.native_compiler->busy()) {
        impl.native_compiler->wait();
        impl.publish_native();
    }
}

LegacyScriptHost::NativeStats LegacyScriptHost::native_stats() const { return impl_->native_stats; }

namespace {

bool runs_natively(const ScopeCache& cache, std::string_view name)
{
    return !detail::g_api_report_active &&
           std::any_of(cache.methods.begin(), cache.methods.end(),
                       [name](const CachedMethod& cm) { return cm.name == name && (cm.native != nullptr || cm.engine != nullptr); });
}

} // namespace

bool LegacyScriptHost::is_function_native(ScriptId id, std::string_view name) const
{
    const Script* s = impl_->find(id);
    return s != nullptr && runs_natively(s->ns_cache, name);
}

bool LegacyScriptHost::is_method_native(ScriptId id, std::string_view object, std::string_view method) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr) return false;
    const ScriptObject* o = s->find_object(object);
    return o != nullptr && runs_natively(o->cache, method);
}

// ---------------------------------------------------------------- hooks for the API implementations

namespace detail {

sim::ScriptPresentation* presentation()
{
    if (auto* sim = bridge_simulation()) {
        if (sim->in_hook()) {
            // A hook reads everything and writes nothing: it gets a copy, made once a decision.
            static sim::ScriptPresentation scratch;
            static const sim::Simulation* copied_from = nullptr;
            static std::uint64_t copied_at = 0;
            if (copied_from != sim || copied_at != sim->hook_serial()) {
                scratch = sim->script_presentation();
                copied_from = sim;
                copied_at = sim->hook_serial();
            }
            return &scratch;
        }
        return &sim->script_presentation();
    }
    return g_host ? &g_host->unbound_presentation : nullptr;
}

const ConfigRows& config_rows()
{
    if (!g_host->rows) g_host->rows.emplace(g_host->vfs);
    return *g_host->rows;
}

void script_object_constructed(void* base_object, const char* base, const char* class_name, const char* object_name)
{
    if (g_host == nullptr) return;
    g_host->constructed.push_back({base_object, base != nullptr ? base : "", class_name != nullptr ? class_name : "",
                                   object_name != nullptr ? object_name : "", g_host->current});
    if (base != nullptr && std::strcmp(base, "CommandScript") == 0 && object_name != nullptr && *object_name != 0) {
        g_host->add_command(base_object, object_name, g_host->current);
    }
}

void script_object_destroyed(void* base_object)
{
    if (g_host == nullptr) return;
    std::erase_if(g_host->constructed, [base_object](const Constructed& c) { return c.base_address == base_object; });
    g_host->remove_command(base_object);
}

CommandSettings* command_settings(const void* base_object)
{
    if (g_host == nullptr) return nullptr;
    auto it = g_host->commands.find(base_object);
    return it == g_host->commands.end() ? nullptr : &it->second.settings;
}

const CommandInfo* find_command(std::string_view name)
{
    return g_host != nullptr ? g_host->find_command(name) : nullptr;
}

bool has_method(ScriptId id, std::string_view object, std::string_view method)
{
    return g_public_host != nullptr ? g_public_host->has_method(id, object, method) : false;
}

Result<Value> call_method(ScriptId id, std::string_view object, std::string_view method,
                          std::span<const Value> args)
{
    if (g_public_host == nullptr) return make_error("no legacy script host");
    return g_public_host->call_method(id, object, method, args);
}

ScriptId current_script()
{
    return g_host != nullptr ? g_host->current : 0;
}

const sim::MissionCall* current_mission_call()
{
    if (g_host == nullptr || g_host->mission_context.depth != g_host->script_depth) return nullptr;
    return g_host->mission_context.call;
}

std::string script_mod(ScriptId id)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    if (s == nullptr) return {};
    const vfs::ParsedPath parsed = vfs::parse(s->path);
    const std::string key = vfs::fold_case(parsed.path);
    const vfs::Mount* mount =
        g_host->vfs.find_mount(std::span<const std::string>(&key, 1), parsed.device == "base");
    return mount != nullptr ? mount->folder_name() : std::string{};
}

bool script_loaded(ScriptId id)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    return s != nullptr && s->loaded;
}

bool script_has_method(ScriptId id, std::string_view object, std::string_view method)
{
    return g_public_host != nullptr && g_public_host->has_method(id, object, method);
}

const char* callout_problem(ScriptId id, std::string_view object)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    if (s == nullptr || !s->loaded) return "no loaded script is running that could be called back";
    const ScriptObject* o = s->find_object(object);
    if (o == nullptr || o->address == 0) return "the script has no object of that name";
    if (o->cache.has("OnSetup") || o->cache.has("OnSpawn")) return nullptr;
    return "the object has neither OnSetup nor OnSpawn";
}

const char* callback_problem(ScriptId id, std::string_view callback)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    if (s == nullptr || !s->loaded) return "no loaded script is running that could be called back";
    if (callback.empty()) return "there is no function of that name";
    const ScopeCache* cache = &s->ns_cache;
    std::string_view function = callback;
    if (const std::size_t at = callback.rfind("::"); at != std::string_view::npos) {
        const ScriptObject* o = s->find_object(callback.substr(0, at));
        if (o == nullptr || o->address == 0) return "the script has no object of that name";
        cache = &o->cache;
        function = callback.substr(at + 2);
    }
    if (!cache->valid) return "there is no function of that name";
    G__MethodInfo method(*cache->class_info);
    while (method.Next()) {
        if (function != method.Name()) continue;
        // The first of the name is the one a call takes.
        constexpr const char* kWrong = "the callback must take (GameObject*, int, int)";
        if (method.NArg() != 3) return kWrong;
        G__MethodArgInfo param(method);
        for (int i = 0; param.Next(); ++i) {
            const std::string_view type = param.Type()->Name() != nullptr ? param.Type()->Name() : "";
            const bool object = type.ends_with('*') && (type.find("GameObject") != std::string_view::npos ||
                                                        type.find("Actor") != std::string_view::npos);
            if (i == 0 ? !object : type != "int") return kWrong;
        }
        return nullptr;
    }
    return "there is no function of that name";
}

const char* hook_callback_problem(ScriptId id, std::string_view callback)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    if (s == nullptr || !s->loaded) return "no loaded script is running that could be called back";
    if (callback.empty()) return "there is no function of that name";
    const ScopeCache* cache = &s->ns_cache;
    std::string_view function = callback;
    if (const std::size_t at = callback.rfind("::"); at != std::string_view::npos) {
        const ScriptObject* o = s->find_object(callback.substr(0, at));
        if (o == nullptr || o->address == 0) return "the script has no object of that name";
        cache = &o->cache;
        function = callback.substr(at + 2);
    }
    if (!cache->valid) return "there is no function of that name";
    G__MethodInfo method(*cache->class_info);
    while (method.Next()) {
        if (function != method.Name()) continue;
        constexpr const char* kWrong = "the callback must take (GameObject*, GameObject*)";
        if (method.NArg() != 2) return kWrong;
        G__MethodArgInfo param(method);
        while (param.Next()) {
            const std::string_view type = param.Type()->Name() != nullptr ? param.Type()->Name() : "";
            if (!type.ends_with('*') || (type.find("GameObject") == std::string_view::npos &&
                                         type.find("Actor") == std::string_view::npos)) {
                return kWrong;
            }
        }
        return nullptr;
    }
    return "there is no function of that name";
}

std::uint32_t set_call_time_limit(std::uint32_t ms)
{
    if (g_host == nullptr) return 0;
    return std::exchange(g_host->options.call_time_limit_ms, ms);
}

Result<Value> call_function(ScriptId id, std::string_view name, std::span<const Value> args)
{
    if (g_public_host == nullptr) return make_error("no legacy script host");
    return g_public_host->call_function(id, name, args);
}

const std::string& current_command()
{
    static const std::string kNone;
    return g_host != nullptr ? g_host->current_command : kNone;
}

void set_current_command(std::string_view name)
{
    if (g_host == nullptr) return;
    if (oe::legacy_api::bridge::refused_in_hook("Game::SetCurrentCommand")) return;
    if (name.empty()) {
        g_host->current_command.clear();
    } else if (const CommandInfo* c = g_host->find_command(name)) {
        g_host->current_command = c->name;
    }
}

void script_output(ScriptMessage::Severity severity, std::string text)
{
    if (g_host != nullptr) script_output_for(g_host->current, severity, std::move(text));
}

void script_output_for(ScriptId id, ScriptMessage::Severity severity, std::string text)
{
    if (g_host == nullptr) return;
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    Script* s = g_host->find(id);
    g_host->add_message(id, ScriptMessage{severity, s != nullptr ? s->path : "", 0, std::move(text)});
}

void mark_global_lists(std::span<std::uint32_t> generations) {
    if (!g_host) return;
    for (const auto id : g_host->active_scripts) {
        const auto* script = g_host->find(id);
        if (!script) continue;
        for (const auto* ptr : script->list_globals) {
            std::uint32_t handle[2];
            std::memcpy(handle, ptr, sizeof(handle));
            if (handle[0] && handle[0] <= generations.size()) generations[handle[0] - 1] = handle[1];
        }
    }
}

bool log_missing_data_keys()
{
    return g_host != nullptr && g_host->options.log_missing_data_keys;
}

std::size_t output_buffer_size(const char* buffer, std::size_t count)
{
    // Mods pass the payload length for writable literals. Only use the extra
    // terminator byte when the interpreter can prove it fits. Arrays and
    // other pointers keep the caller's total byte limit.
    std::size_t capacity = G__oe_literal_capacity(buffer);
    if (capacity == 0) capacity = vm::literal_capacity(buffer);
    if (!capacity || !count) return count;
    return std::min(count, capacity - 1) + 1;
}

std::optional<std::string> game_string(std::string_view key)
{
    if (g_host == nullptr || !g_host->game_string) return std::nullopt;
    return g_host->game_string(key);
}

std::optional<oe::Bytes> read_game_file(std::string_view path)
{
    if (g_host == nullptr) return std::nullopt;
    Result<Bytes> data = g_host->vfs.read(path);
    if (!data) return std::nullopt;
    return std::move(*data);
}

std::string voice_file(std::string_view rest)
{
    return g_host == nullptr ? std::string{} : script::voice_file(g_host->vfs, rest);
}

float sound_length(std::string_view path)
{
    if (g_host == nullptr) return 0;
    const auto [it, added] = g_host->sound_lengths.try_emplace(vfs::fold_case(vfs::normalize(path)), 0.0f);
    if (added) {
        if (const Result<Bytes> data = g_host->vfs.read(path)) {
            const auto info = codec::audio::probe_sound(*data);
            if (info && info->sample_rate > 0) {
                it->second = static_cast<float>(static_cast<double>(info->frames) / info->sample_rate);
            }
        }
    }
    return it->second;
}

bool request_map(std::string_view path)
{
    const auto* sim = bridge_simulation();
    if (oe::legacy_api::bridge::refused_in_hook("loading a map")) return false;
    if (!g_host || !sim || !sim->mission_status().active || sim->is_multiplayer() ||
        !g_host->pending_map.empty() || path.empty() || !g_host->options.map_exists ||
        !g_host->options.map_exists(path)) {
        return false;
    }
    g_host->pending_map = path;
    return true;
}

const PrototypeNames& prototype_names(std::string_view path)
{
    static const PrototypeNames empty;
    if (g_host == nullptr || path.empty()) return empty;
    const auto [it, added] = g_host->prototype_names.try_emplace(vfs::fold_case(vfs::normalize(path)));
    if (added) {
        const auto doc = codec::legacy::read_prototype_tree(
            [](const std::string& p) -> std::optional<Bytes> {
                Result<Bytes> data = g_host->vfs.read(p);
                return data ? std::optional<Bytes>(std::move(*data)) : std::nullopt;
            },
            std::string(path));
        if (doc) {
            it->second.name = codec::legacy::prototype_name(*doc);
            if (const auto* proto = doc->root.child("Prototype")) {
                it->second.model = proto->get_string("ModelName").value_or("");
            }
        }
    }
    return it->second;
}

std::vector<std::pair<ScriptId, std::string>> mission_objects()
{
    if (g_host == nullptr || g_host->cached_mission_objects.empty()) return {};
    return g_host->cached_mission_objects;
}

} // namespace detail

std::string voice_file(const vfs::Vfs& vfs, std::string_view rest)
{
    std::string fallback;
    for (const char* language : {"us", "de", "en"}) {
        const std::string path = std::string("mod:Lang/") + language + "/" + std::string(rest);
        if (!vfs.exists(path)) continue;
        vfs::ReadInfo info;
        if (vfs.read_raw(path, &info) && info.mount_name != "base") return path;
        if (fallback.empty()) fallback = path;
    }
    return fallback;
}

} // namespace oe::script
