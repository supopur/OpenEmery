// oe-tool scripts: load every .script of the base game and of mods into the legacy
// script host, call every function and object method with neutral arguments against
// the stub API, and report what works, what fails and why.

#include "scripts.hpp"

#include "missions.hpp"
#include "oe/script/legacy_api_table.hpp"
#include "oe/script/legacy_host.hpp"
#include "oe/vfs/path.hpp"
#include "oe/vfs/pack.hpp"
#include "oe/vfs/vfs.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using oe::script::LegacyScriptHost;
using oe::script::ObjectRef;
using oe::script::ScriptMessage;
using oe::script::Value;

struct Corpus {
    std::string name;
    fs::path dir;
    bool is_base = false;
};

struct Group {
    std::size_t count = 0;
    std::vector<std::string> examples;
    void add(std::string example)
    {
        ++count;
        if (examples.size() < 3) examples.push_back(std::move(example));
    }
};

// A CINT message without the parts that differ from script to script, so that
// failures with the same cause land in one group; `name` gets the symbol it names.
std::string reason_of(const std::string& text, std::string* name)
{
    static const std::vector<std::pair<std::regex, std::string>> patterns = {
        {std::regex(R"(Symbol (\S+) is not defined in current scope)"), "Symbol <name> is not defined in current scope"},
        {std::regex(R"(Function (\S+?)\(.*is not defined in current scope)"), "Function <name>() is not defined in current scope"},
        {std::regex(R"(Can't call (\S+?)\(.*in current scope)"), "Can't call <name>() in current scope"},
        {std::regex(R"((\S+?)\(.*declared but not defined)"), "<name>() declared but not defined"},
        {std::regex(R"(Undeclared variable (\S+))"), "Undeclared variable <name>"},
        {std::regex(R"(class,struct,union or type (\S+) not defined)"), "class,struct,union or type <name> not defined"},
        {std::regex(R"(No memory for static (\S+))"), "No memory for static <name>"},
    };
    std::smatch m;
    for (const auto& [re, reason] : patterns) {
        if (std::regex_search(text, m, re)) {
            if (name != nullptr) *name = m[1].str();
            return reason;
        }
    }
    static const std::regex quoted(R"('[^']*'|"[^"]*")");
    static const std::regex number(R"(\b0x[0-9a-fA-F]+\b|\b\d+\b)");
    std::string r = std::regex_replace(text, quoted, "'…'");
    return std::regex_replace(r, number, "N");
}

// A neutral argument for a parameter type as CINT spells it ("GameObject*", "const char*").
Value neutral_argument(std::string type, std::deque<std::string>& buffers)
{
    auto strip = [&](std::string_view word) {
        std::size_t p;
        while ((p = type.find(word)) != std::string::npos) type.erase(p, word.size());
    };
    const bool pointer = type.find('*') != std::string::npos;
    const bool is_const = type.rfind("const ", 0) == 0;
    strip("const ");
    strip("*");
    strip("&");
    while (!type.empty() && type.back() == ' ') type.pop_back();
    if (type == "char" && pointer) {
        if (is_const) return std::string();
        buffers.emplace_back(1024, '\0');
        return ObjectRef{"char", buffers.back().data()};
    }
    if (void* object = oe::legacy_api::neutral_object(type)) return ObjectRef{type, object};
    if (pointer) { // a pointer to numbers (an out-parameter or array): give it zeroed room
        buffers.emplace_back(1024, '\0');
        return ObjectRef{type, buffers.back().data()};
    }
    if (type == "float" || type == "double") return 0.0;
    if (type == "bool") return false;
    return std::int64_t{0};
}

struct Report {
    std::size_t scripts = 0, loaded = 0, loaded_with_errors = 0, objects = 0;
    std::map<std::string, std::size_t> object_bases;
    std::size_t calls = 0, calls_ok = 0, functions_without_objects = 0;
    std::map<std::string, Group> load_failures, call_failures, load_errors;
    std::map<std::string, std::set<std::string>> unresolved; // name -> scripts
    std::size_t commands = 0, commands_with_settings = 0;
    std::vector<std::string> case_clashes; // command names declared more than once, ignoring case
};

void note_unresolved(Report& r, const std::string& text, const std::string& script)
{
    std::string name;
    reason_of(text, &name);
    if (!name.empty()) r.unresolved[name].insert(script);
}

void run_corpus(LegacyScriptHost& host, const std::vector<std::string>& paths, Report& r, bool verbose)
{
    std::vector<oe::script::ScriptId> loaded;
    const char* filter = std::getenv("OE_SCRIPTS_FILTER");
    for (const std::string& path : paths) {
        if (filter != nullptr && path.find(filter) == std::string::npos) continue;
        ++r.scripts;
        if (verbose) std::fprintf(stderr, "load %s\n", path.c_str());
        auto id = host.load(path);
        if (verbose) {
            const auto shown = id ? *id : host.last_failed_load();
            for (const ScriptMessage& m : host.messages(shown)) {
                std::fprintf(stderr, "  %d %s:%d %s\n", static_cast<int>(m.severity), m.file.c_str(), m.line, m.text.c_str());
            }
        }
        if (!id) {
            const auto failed = host.last_failed_load();
            std::string first = id.error().message;
            for (const ScriptMessage& m : host.messages(failed)) {
                if (m.severity != ScriptMessage::Severity::Error) continue;
                note_unresolved(r, m.text, path);
            }
            for (const ScriptMessage& m : host.messages(failed)) {
                if (m.severity == ScriptMessage::Severity::Error) {
                    r.load_failures[reason_of(m.text, nullptr)].add(path + ":" + std::to_string(m.line) + ": " + m.text);
                    break;
                }
            }
            host.unload(failed);
            continue;
        }
        ++r.loaded;
        loaded.push_back(*id);
        bool load_errors = false;
        for (const ScriptMessage& m : host.messages(*id)) {
            if (m.severity != ScriptMessage::Severity::Error) continue;
            load_errors = true;
            note_unresolved(r, m.text, path);
            r.load_errors[reason_of(m.text, nullptr)].add(path + ":" + std::to_string(m.line) + ": " + m.text);
        }
        if (load_errors) ++r.loaded_with_errors;

        std::deque<std::string> buffers; // stable addresses
        auto call_all = [&](const std::vector<LegacyScriptHost::FunctionSignature>& sigs, const std::string& object) {
            for (const auto& sig : sigs) {
                buffers.clear();
                std::vector<Value> args;
                for (const std::string& t : sig.parameters) args.push_back(neutral_argument(t, buffers));
                // Range helpers require a nonempty interval. Two neutral zeroes would
                // make their modulo divisor zero before any game code could call them.
                if (sig.name == "GetRandomValue" && sig.parameters.size() == 2 &&
                    sig.parameters[0] == "int" && sig.parameters[1] == "int") {
                    args[1] = std::int64_t{1};
                }
                if (verbose) std::fprintf(stderr, "  call %s %s\n", object.c_str(), sig.name.c_str());
                const std::size_t before = host.messages(*id).size();
                auto result = object.empty() ? host.call_function(*id, sig.name, args)
                                             : host.call_method(*id, object, sig.name, args);
                ++r.calls;
                if (verbose) {
                    for (std::size_t i = before; i < host.messages(*id).size(); ++i) {
                        std::fprintf(stderr, "    %s\n", host.messages(*id)[i].text.c_str());
                    }
                    if (!result) std::fprintf(stderr, "    failed: %s\n", result.error().message.c_str());
                }
                if (result) {
                    ++r.calls_ok;
                    continue;
                }
                const auto msgs = host.messages(*id);
                std::string text = result.error().message;
                int line = 0;
                for (std::size_t i = before; i < msgs.size(); ++i) {
                    if (msgs[i].severity == ScriptMessage::Severity::Error) {
                        note_unresolved(r, msgs[i].text, path);
                        if (line == 0) {
                            text = msgs[i].text;
                            line = msgs[i].line;
                        }
                    }
                }
                const std::string where = object.empty() ? sig.name : object + "::" + sig.name;
                r.call_failures[reason_of(text, nullptr)].add(path + ":" + std::to_string(line) + " " + where + ": " + text);
            }
        };
        call_all(host.functions(*id), {});
        for (const auto& obj : host.objects(*id)) {
            ++r.objects;
            ++r.object_bases[obj.base];
            call_all(host.methods(*id, obj.name), obj.name);
        }
    }
    // The command scripts, found by name without case (docs/legacy/scripts.md).
    std::map<std::string, std::vector<std::string>> by_folded_name;
    for (const oe::script::CommandInfo* c : host.commands()) {
        ++r.commands;
        if (!(c->settings == oe::script::CommandSettings{})) ++r.commands_with_settings;
        by_folded_name[oe::vfs::fold_case(c->name)].push_back(c->name + " (" + std::string(host.path(c->script)) + ")");
    }
    for (const auto& [folded, names] : by_folded_name) {
        if (names.size() < 2) continue;
        std::string line;
        for (const std::string& n : names) line += (line.empty() ? "" : ", ") + n;
        r.case_clashes.push_back(line);
    }
    for (auto it = loaded.rbegin(); it != loaded.rend(); ++it) host.unload(*it);
}

void print_groups(const char* title, const std::map<std::string, Group>& groups)
{
    if (groups.empty()) return;
    std::vector<std::pair<std::string, Group>> sorted(groups.begin(), groups.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second.count > b.second.count; });
    std::printf("%s:\n", title);
    for (const auto& [reason, g] : sorted) {
        std::printf("  %4zu  %s\n", g.count, reason.c_str());
        for (const auto& e : g.examples) std::printf("          %s\n", e.c_str());
    }
}

std::vector<std::string> list_scripts(const fs::path& dir)
{
    std::vector<std::string> out;
    auto mount = oe::vfs::open_mount(dir);
    if (!mount) return out;
    (*mount)->for_each([&](const std::string& rel) {
        if (rel.size() > 7 && oe::vfs::fold_case(rel.substr(rel.size() - 7)) == ".script") out.push_back(rel);
    });
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

int cmd_scripts(const std::vector<std::string>& positional, bool missions_only)
{
    if (positional.empty()) {
        std::fprintf(stderr, "%s needs the game folder\n", missions_only ? "missions" : "scripts");
        return 2;
    }
    std::vector<Corpus> corpora;
    fs::path base = fs::path(positional[0]);
    if (fs::is_directory(base / "Data")) base /= "Data";
    corpora.push_back({"base game", base, true});
    for (std::size_t i = 1; i < positional.size(); ++i) {
        const fs::path dir(positional[i]);
        const std::u8string name = dir.filename().u8string();
        corpora.push_back({std::string(name.begin(), name.end()), dir, false});
    }

    int exit_code = 0;
    std::map<std::string, std::set<std::string>> all_unresolved;
    for (const Corpus& c : corpora) {
        // Each corpus gets its own file system: the base game, and the mod on top.
        oe::vfs::Vfs vfs;
        auto add = [&](const std::string& name, const fs::path& dir) {
            auto m = oe::vfs::open_mount(dir);
            if (!m) {
                std::fprintf(stderr, "%s\n", m.error().message.c_str());
                return false;
            }
            vfs.add_mount(name, std::move(*m));
            return true;
        };
        if (!add("base", base) || (!c.is_base && !add("mod", c.dir))) return 2;
        const std::u8string dir = c.dir.u8string();
        std::printf("== %s (%s)\n", c.name.c_str(), std::string(dir.begin(), dir.end()).c_str());
        if (missions_only) {
            if (run_campaign_missions(vfs, true) != 0) exit_code = 1;
            continue;
        }
        auto host = LegacyScriptHost::create(vfs, LegacyScriptHost::Options{2000, false, {}});
        if (!host) {
            std::fprintf(stderr, "%s\n", host.error().message.c_str());
            return 1;
        }
        std::fill(oe::legacy_api::g_call_counts, oe::legacy_api::g_call_counts + oe::legacy_api::kFunctionCount, 0);

        Report r;
        run_corpus(**host, list_scripts(c.dir), r, std::getenv("OE_SCRIPTS_VERBOSE") != nullptr);
        // One legacy host at a time: the missions make their own.
        host->reset();

        std::printf("scripts %zu, loaded %zu (%.1f%%), loaded with errors %zu\n", r.scripts, r.loaded,
                    r.scripts != 0 ? 100.0 * static_cast<double>(r.loaded) / static_cast<double>(r.scripts) : 100.0,
                    r.loaded_with_errors);
        std::printf("objects %zu:", r.objects);
        for (const auto& [b, n] : r.object_bases) std::printf(" %s=%zu", b.c_str(), n);
        std::printf("\ncalls into scripts %zu, ok %zu, failed %zu\n", r.calls, r.calls_ok, r.calls - r.calls_ok);
        std::size_t called = 0, called_stubs = 0;
        for (std::size_t i = 0; i < oe::legacy_api::kFunctionCount; ++i) {
            if (oe::legacy_api::g_call_counts[i] == 0) continue;
            ++called;
            if (!oe::legacy_api::kFunctions[i].implemented) ++called_stubs;
        }
        std::printf("engine API functions called %zu of %zu (%zu of them stubs)\n", called,
                    oe::legacy_api::kFunctionCount, called_stubs);
        std::printf("command scripts %zu, with settings %zu, names declared twice (case ignored) %zu\n", r.commands,
                    r.commands_with_settings, r.case_clashes.size());
        for (const std::string& clash : r.case_clashes) std::printf("  %s\n", clash.c_str());
        print_groups("load failures", r.load_failures);
        print_groups("errors in scripts that loaded", r.load_errors);
        print_groups("failed calls", r.call_failures);
        if (!r.unresolved.empty()) {
            std::printf("names the scripts use that neither they nor the API define:\n");
            for (const auto& [name, scripts] : r.unresolved) {
                std::printf("  %-40s %zu script(s), e.g. %s\n", name.c_str(), scripts.size(), scripts.begin()->c_str());
                all_unresolved[name].insert(scripts.begin(), scripts.end());
            }
        }
        // Only the base game has a campaign of its own; a mod without one shares it.
        if (c.is_base && run_campaign_missions(vfs, false) != 0) exit_code = 1;
        std::printf("\n");
        if (r.loaded != r.scripts) exit_code = 1;
    }
    return exit_code;
}
