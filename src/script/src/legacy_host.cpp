#include "oe/script/legacy_host.hpp"

#include "api/bridge.hpp"

#include "cint_support.hpp"
#include "host_hooks.hpp"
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
#include <utility>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>

#if defined(_WIN32)
#include <process.h>
#else
#include <signal.h>
#endif

namespace oe::script {

namespace {

using Clock = std::chrono::steady_clock;

struct ScriptObject {
    std::string name;
    std::string base;
    std::string class_name; // "CLASS_<name>", qualified by the script's namespace in CINT
    void* base_address = nullptr;
    G__long address = 0;
};

struct Script {
    std::string path;
    std::string cint_name; // the name CINT knows the file by
    std::string ns;
    std::unique_ptr<std::string> source; // preprocessed; CINT reads it as long as the script is loaded
    std::vector<LegacyObjectDecl> decls;
    std::vector<ScriptObject> objects;
    std::vector<ScriptMessage> messages;
    bool loaded = false;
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
    std::map<ScriptId, Script> scripts;
    ScriptId next_id = 1;
    ScriptId current = 0; // script being loaded or called
    ScriptId loading = 0; // script whose source the CINT source hook serves
    ScriptId last_failed = 0;
    std::string pending; // CINT output not yet ended by a newline
    std::vector<Constructed> constructed;
    // Command scripts by the address of their CommandScript part, and by lower-case name
    // (in construction order).
    std::map<const void*, CommandInfo> commands;
    std::unordered_map<std::string, std::vector<const void*>> command_names;
    std::vector<const void*> command_order;
    std::string current_command;
    bool deadline_active = false;
    Clock::time_point deadline{};

    Impl(const vfs::Vfs& v, Options o) : vfs(v), options(std::move(o)) {}

    Script* find(ScriptId id)
    {
        auto it = scripts.find(id);
        return it == scripts.end() ? nullptr : &it->second;
    }

    // An error whose place CINT has not said yet: it may follow on a line of its own.
    struct Unplaced {
        ScriptMessage message;
        std::string running;
    };
    std::optional<Unplaced> unplaced;

    std::string source_of(const std::string& file) const
    {
        const auto at = std::find_if(scripts.begin(), scripts.end(),
                                     [&](const auto& s) { return s.second.path == file; });
        if (at == scripts.end()) return {};
        // As the mod wrote it: preprocessing keeps the lines.
        if (const Result<Bytes> data = vfs.read(file)) return text::decode_legacy_text(*data);
        return at->second.source ? *at->second.source : std::string();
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
            char running[512] = "";
            running_functions(running, static_cast<int>(sizeof running));
            std::string names = running; // without the namespaces that keep scripts apart
            for (const auto& [_, s] : scripts) {
                const std::string prefix = s.ns + "::";
                for (std::size_t at = 0; !s.ns.empty() && (at = names.find(prefix, at)) != std::string::npos;) {
                    names.erase(at, prefix.size());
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
            for (auto& [id, s] : scripts) {
                if (s.cint_name == file) {
                    owner = id;
                    file = s.path;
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
        command_names[lower_ascii(name)].push_back(base);
        command_order.push_back(base);
        commands[base] = CommandInfo{std::move(name), script, {}};
    }

    void remove_command(const void* base)
    {
        auto it = commands.find(base);
        if (it == commands.end()) return;
        auto names = command_names.find(lower_ascii(it->second.name));
        if (names != command_names.end()) {
            std::erase(names->second, base);
            if (names->second.empty()) command_names.erase(names);
        }
        std::erase(command_order, base);
        commands.erase(it);
    }

    const CommandInfo* find_command(std::string_view name) const
    {
        auto names = command_names.find(lower_ascii(name));
        if (names == command_names.end()) return nullptr;
        const CommandInfo* first = nullptr;
        for (const void* base : names->second) {
            const CommandInfo& c = commands.at(base);
            if (c.name == name) return &c;
            if (first == nullptr) first = &c;
        }
        return first;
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
    Result<Value> invoke(ScriptId id, G__ClassInfo& scope, G__long address, std::string_view function,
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

FILE* open_from_memory(const std::string& text)
{
#if defined(_WIN32)
    // No fmemopen: a temporary file that Windows deletes when CINT closes it.
    static unsigned counter = 0;
    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec) return nullptr;
    const std::filesystem::path file =
        dir / ("openemery-script-" + std::to_string(::_getpid()) + "-" + std::to_string(++counter) + ".tmp");
    FILE* fp = ::_wfopen(file.c_str(), L"w+bTD");
    if (fp == nullptr) return nullptr;
    std::fwrite(text.data(), 1, text.size(), fp);
    std::rewind(fp);
    return fp;
#else
    if (text.empty()) return std::tmpfile();
    FILE* fp = ::fmemopen(const_cast<char*>(text.data()), text.size(), "r");
    // CINT reads a character at a time and seeks back on every loop turn. macOS leaves a memory
    // stream unbuffered for stdio's purposes, so every refill flushed all open streams first.
    if (fp != nullptr) std::setvbuf(fp, nullptr, _IOFBF, BUFSIZ);
    return fp;
#endif
}

FILE* open_source(const char* name)
{
    if (g_host == nullptr || name == nullptr) return nullptr;
    Script* s = g_host->find(g_host->loading);
    if (s == nullptr || s->cint_name != name) return nullptr;
    return open_from_memory(*s->source);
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

} // namespace

Result<ScriptId> LegacyScriptHost::Impl::load(std::string_view path, std::string_view raw, std::string_view compiled)
{
    const ScriptId id = next_id++;
    Script& s = scripts[id];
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

    Script& sr = scripts[id];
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

    // The objects the script constructed.
    for (const LegacyObjectDecl& d : sr.decls) {
        ScriptObject o;
        o.name = d.name;
        o.base = d.base;
        o.class_name = legacy_object_class_name(d.name);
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
        sr.objects.push_back(std::move(o));
    }
    std::erase_if(constructed, [id](const Constructed& c) { return c.script == id; });
    current = saved_current;
    return id;
}

void LegacyScriptHost::Impl::unload(ScriptId id)
{
    Script* s = find(id);
    if (s == nullptr) return;
    if (s->loaded) {
        const ScriptId saved = current;
        current = id;
        G__unloadfile(s->cint_name.c_str());
        G__oe_clear_error();
        flush_output();
        current = saved;
    }
    scripts.erase(id);
}

Result<Value> LegacyScriptHost::Impl::invoke(ScriptId id, G__ClassInfo& scope, G__long address,
                                             std::string_view function, std::span<const Value> args)
{
    G__MethodInfo method(scope);
    bool found = false;
    while (method.Next()) {
        if (function != method.Name()) continue;
        const auto n = static_cast<std::size_t>(method.NArg());
        const auto defaults = static_cast<std::size_t>(method.NDefaultArg());
        if (args.size() <= n && args.size() + defaults >= n) {
            found = true;
            break;
        }
    }
    if (!found) {
        return make_error("no function " + std::string(function) + " with " + std::to_string(args.size()) +
                          " parameters in " + std::string(scope.Name()));
    }

    G__CallFunc call;
    call.SetFunc(method);
    call.ResetArg();
    G__MethodArgInfo param(method);
    for (const Value& arg : args) {
        if (!param.Next()) break;
        G__TypeInfo* t = param.Type();
        const int type = t->Type();
        G__value v = G__null;
        if (const auto* obj = std::get_if<ObjectRef>(&arg)) {
            const auto p = reinterpret_cast<G__long>(obj->address);
            G__letint(&v, type == 'u' || std::isupper(type) ? type : 'U', p);
            v.ref = type == 'u' ? p : 0;
        } else if (const auto* str = std::get_if<std::string>(&arg)) {
            G__letint(&v, 'C', reinterpret_cast<G__long>(str->c_str()));
        } else if (type == 'f' || type == 'd') {
            G__letdouble(&v, type, as_double(arg));
        } else {
            G__letint(&v, type, static_cast<G__long>(as_integer(arg)));
        }
        v.tagnum = t->Tagnum();
        v.typenum = t->Typenum();
        call.SetArg(v);
    }

    const ScriptId saved_current = current;
    current = id;
    const Script* script = find(id);
    const std::size_t messages_before = script ? script->messages.size() : 0;
    G__oe_clear_error();
    if (options.call_time_limit_ms != 0) {
        deadline = Clock::now() + std::chrono::milliseconds(options.call_time_limit_ms);
        deadline_active = true;
    }
    // Like G__calc: remember the dictionary, and after an error undo what the failed
    // call half-defined and reset the interpreter's error state.
    G__storerewindposition();
    G__value result = call.Execute(reinterpret_cast<void*>(address));
    deadline_active = false;
    const bool cint_error = G__oe_error_state() != 0;
    G__security_recover(nullptr);
    G__oe_clear_error();
    flush_output();
    current = saved_current;

    // Logs and warnings share the message list with errors. Only this call's
    // messages can explain its failure, even after an earlier call failed.
    if (const Script* s = find(id)) {
        for (std::size_t i = messages_before; i < s->messages.size(); ++i) {
            const auto& message = s->messages[i];
            if (message.severity != ScriptMessage::Severity::Error) continue;
            std::string why = std::string(function) + " failed: " + message.text;
            if (message.line > 0) why += " (line " + std::to_string(message.line) + ")";
            return make_error(why);
        }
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
    while (!impl_->scripts.empty()) impl_->unload(std::prev(impl_->scripts.end())->first);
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
        sim->set_command_handler([](const sim::Simulation::ScriptCommandCall& call) {
            detail::execute_queued_command(call);
        });
        sim->set_timer_handler(
            [](const sim::Simulation::TimerCall& call) { detail::run_timer_callback(call); });
        sim->set_custom_action_handler([](const sim::Simulation::CustomActionCall& call) {
            detail::run_custom_action_callback(call);
        });
        sim->set_event_handler(
            [](const sim::Simulation::EventCall& call) { detail::run_event_callback(call); });
        sim->set_hook_handler([](const sim::HookCall& call) { return detail::run_hook_callback(call); });
        sim->set_mission_handler([](const sim::MissionCall& call) { return detail::run_mission_call(call); });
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

namespace {

bool scope_has(G__ClassInfo& scope, std::string_view name)
{
    if (!scope.IsValid()) return false;
    G__MethodInfo m(scope);
    while (m.Next()) {
        if (name == m.Name()) return true;
    }
    return false;
}

const ScriptObject* find_object(const Script& s, std::string_view name)
{
    for (const ScriptObject& o : s.objects) {
        if (o.name == name) return &o;
    }
    return nullptr;
}

} // namespace

bool LegacyScriptHost::has_function(ScriptId id, std::string_view name) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return false;
    G__ClassInfo scope(s->ns.c_str());
    return scope_has(scope, name);
}

Result<Value> LegacyScriptHost::call_function(ScriptId id, std::string_view name, std::span<const Value> args)
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return make_error("no such script");
    G__ClassInfo scope(s->ns.c_str());
    if (!scope.IsValid()) return make_error("the script's namespace is missing");
    return impl_->invoke(id, scope, 0, name, args);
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
    const ScriptObject* o = find_object(*s, object);
    if (o == nullptr) return false;
    G__ClassInfo cls((s->ns + "::" + o->class_name).c_str());
    return scope_has(cls, method);
}

Result<Value> LegacyScriptHost::call_method(ScriptId id, std::string_view object, std::string_view method,
                                            std::span<const Value> args)
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return make_error("no such script");
    const ScriptObject* o = find_object(*s, object);
    if (o == nullptr || o->address == 0) return make_error("no object " + std::string(object) + " in " + s->path);
    G__ClassInfo cls((s->ns + "::" + o->class_name).c_str());
    if (!cls.IsValid()) return make_error("the class of object " + std::string(object) + " is missing");
    return impl_->invoke(id, cls, o->address, method, args);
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
    if (s == nullptr || !s->loaded) return {};
    G__ClassInfo scope(s->ns.c_str());
    return signatures_of(scope, {});
}

std::vector<LegacyScriptHost::FunctionSignature> LegacyScriptHost::methods(ScriptId id, std::string_view object) const
{
    const Script* s = impl_->find(id);
    if (s == nullptr || !s->loaded) return {};
    const ScriptObject* o = find_object(*s, object);
    if (o == nullptr) return {};
    G__ClassInfo cls((s->ns + "::" + o->class_name).c_str());
    return signatures_of(cls, o->class_name);
}

const CommandInfo* LegacyScriptHost::find_command(std::string_view name) const { return impl_->find_command(name); }

std::vector<const CommandInfo*> LegacyScriptHost::commands() const
{
    std::vector<const CommandInfo*> out;
    out.reserve(impl_->command_order.size());
    for (const void* base : impl_->command_order) out.push_back(&impl_->commands.at(base));
    return out;
}

const std::string& LegacyScriptHost::current_command() const { return impl_->current_command; }

void LegacyScriptHost::set_current_command(std::string_view name) { detail::set_current_command(name); }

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
    const ScriptObject* o = find_object(*s, object);
    if (o == nullptr || o->address == 0) return "the script has no object of that name";
    for (const char* method : {"OnSetup", "OnSpawn"}) {
        if (script_has_method(id, object, method)) return nullptr;
    }
    return "the object has neither OnSetup nor OnSpawn";
}

const char* callback_problem(ScriptId id, std::string_view callback)
{
    const Script* s = g_host != nullptr ? g_host->find(id) : nullptr;
    if (s == nullptr || !s->loaded) return "no loaded script is running that could be called back";
    if (callback.empty()) return "there is no function of that name";
    std::string scope_name = s->ns;
    std::string_view function = callback;
    if (const std::size_t at = callback.rfind("::"); at != std::string_view::npos) {
        const ScriptObject* o = find_object(*s, callback.substr(0, at));
        if (o == nullptr || o->address == 0) return "the script has no object of that name";
        scope_name += "::" + o->class_name;
        function = callback.substr(at + 2);
    }
    G__ClassInfo scope(scope_name.c_str());
    if (!scope.IsValid()) return "there is no function of that name";
    G__MethodInfo method(scope);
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
    std::string scope_name = s->ns;
    std::string_view function = callback;
    if (const std::size_t at = callback.rfind("::"); at != std::string_view::npos) {
        const ScriptObject* o = find_object(*s, callback.substr(0, at));
        if (o == nullptr || o->address == 0) return "the script has no object of that name";
        scope_name += "::" + o->class_name;
        function = callback.substr(at + 2);
    }
    G__ClassInfo scope(scope_name.c_str());
    if (!scope.IsValid()) return "there is no function of that name";
    G__MethodInfo method(scope);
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

bool log_missing_data_keys()
{
    return g_host != nullptr && g_host->options.log_missing_data_keys;
}

std::size_t output_buffer_size(const char* buffer, std::size_t count)
{
    // Mods pass the payload length for writable literals. Only use the extra
    // terminator byte when the interpreter can prove it fits. Arrays and
    // other pointers keep the caller's total byte limit.
    const std::size_t capacity = G__oe_literal_capacity(buffer);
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
    std::vector<std::pair<ScriptId, std::string>> out;
    if (g_host == nullptr) return out;
    for (const auto& [id, s] : g_host->scripts) {
        if (!s.loaded) continue;
        for (const ScriptObject& o : s.objects) {
            if (o.base == "MissionScript") {
                out.emplace_back(id, o.name);
            }
        }
    }
    return out;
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
