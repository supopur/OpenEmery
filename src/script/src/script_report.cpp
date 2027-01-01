#include "oe/script/script_report.hpp"

#include "cint_support.hpp"
#include "oe/script/legacy_api_table.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

extern "C" void G__oe_script_stack(char* out, int size); // third_party/cint, disp.cxx

namespace oe::script {
namespace {

// Implemented, but only part of what the original does. Add what you find.
struct Partial {
    const char* scope;
    const char* name;
    const char* missing;
};
constexpr Partial kPartial[] = {
    {"OpenHouse", "SetDoorCollision", "entry block on closed doors through the door lock"},
    {"GameObject", "GetOrientedBBoxPoint", "estimated from map radii and vehicle dimensions"},
    {"GameObject", "PushActionCheckVictim", "timed examination only"},
    {"Person", "IsVictim", "shot casualties only"},
    {"Vehicle", "ShootOutOfGetawayCar", "target and range for automatic rifle fire"},
    {"Game", "CollectObstaclesOnPath", "ground footprints against the path centre line"},
    {"System", "Sleep", "waits share a budget of one simulation tick, at most 50 ms"},
    {"GameObject", "PushActionScoutArea", "timed scout action only, no mine detection"},
    {"GameObject", "PushActionScoutHouse", "walks to the house; nothing is detected or forced open"},
    {"GameObject", "PushActionJump", "estimated arc and timing, optional flag ignored"},
    {"GameObject", "HasBlockedPerson", "bounds overlap with a flagged person"},
    {"Game", "CreateAreaLightsAroundTrigger", "up to 128 named ground markers"},
    {"Game", "SetDefaultMessageGroup", "group stored, voice selection pending"},
    {"GameObject", "SetHighlighted", "mission ground ring"},
    {"Audio", "PlayTextureVideo", "up to eight silent material videos per player"},
    {"Weather", "SetHail", "uses snow particles"},
    {"ScriptInterface", "ShowTutorialInstruction", "latest text only, ignores mode, x and y"},
    {"ScriptInterface", "ShowTutorialMessage", "timed player hint, audio shared"},
    {"ScriptInterface", "ShowMap", "shows the radar"},
    {"ScriptInterface", "HideMap", "hides the radar"},
    {"ScriptInterface", "DisableMap", "disables radar input"},
    {"ScriptInterface", "ShowBriefing", "uses a notice with mission text"},
    {"ScriptInterface", "HideBriefing", "closes the current notice"},
    {"ScriptInterface", "OpenTips", "shows the first pending objective hint"},
    {"ScriptInterface", "ShowTips", "shows the first pending objective hint"},
    {"ScriptInterface", "BlinkAmbulanceVehicle", "shares unit ids with fire vehicles"},
    {"ScriptInterface", "UnlockActionButton", "HUD only, indices 0 to 31"},
    {"ScriptInterface", "UnlockExit", "allows the exit panel through an overlay"},
    {"ScriptInterface", "IsTargetOkButtonBlinking", "returns requested blink state"},
    {"ScriptInterface", "IsVehicleOrdered", "last successful vehicle order only"},
    {"ScriptInterface", "IsVehicleOrderedWithTarget", "last targeted vehicle order only"},
    {"ScriptInterface", "SetVehicleBrowserAutohide", "outside click in tutorial mode only"},
    {"ScriptInterface", "OpenActionBar", "shows actions and opens the navigator"},
    {"ScriptInterface", "ShowObjectives", "opens first messages tab"},
    {"ScriptInterface", "HideObjectives", "collapses the messages panel"},
    {"ScriptInterface", "OpenObjectives", "opens first messages tab"},
    {"ScriptInterface", "CloseObjectives", "collapses the messages panel"},
    {"SDialog", "GetEvent", "click events only"},
    {"Weather", "SetStormSpeed", "stored for scripts only"},
    {"Weather", "SetStormVisible", "stored for scripts only"},
    {"ScriptInterface", "ShowMainMenu", "opens the viewer exit panel"},
    {"ScriptInterface", "BlinkPopupMenuCommand", "highlights the command bar"},
    {"ScriptInterface", "GetMousePos", "calling player drawable pixels after first report"},
    {"EditorScript", "LoadDialog", "flat controls, edit boxes are labels"},
    {"Game", "ActivateWaitingPoint", "boat landing stages only"},
    {"Game", "DeactivateWaitingPoint", "boat landing stages only"},
    {"Weather", "SetStormIntensity", "remembered, has no effect"},
    {"Mission", "ShowBlackBars", "no fade"},
};

struct Report {
    std::FILE* file = nullptr;
    std::vector<bool> called;             // by kFunctions index, stubs and partial ones
    std::map<std::string, std::uint64_t> messages, rejected, partial;
};
Report g_report;

struct CallLog {
    std::FILE* file = nullptr;
    std::chrono::steady_clock::time_point start;
    std::string last; // without its time
    std::uint64_t repeats = 0, lines = 0;
    bool all = false; // every call, else only those that break the pattern
    // A call's place: the script functions, file, line and API function.
    struct Site {
        double last = 0;
        std::uint64_t count = 0;
        std::vector<std::size_t> arguments; // hashes of the first few different ones
    };
    std::unordered_map<std::string, Site> sites;
};
CallLog g_calls;
constexpr std::uint64_t kMaxLines = 3'000'000;
// What breaks the pattern: a place called for the first time, one of its first few different
// argument lists, or a rare place coming back after a quiet while (a click, an event). A loop
// or a timer is seen once and then stays out of the log.
constexpr std::size_t kVariants = 3;
constexpr std::uint64_t kRare = 20; // calls
constexpr double kQuiet = 10;       // seconds

bool breaks_pattern(const std::string& site, const std::string& arguments, double at) {
    CallLog::Site& s = g_calls.sites[site];
    const bool first = s.count == 0;
    const bool back = !first && at - s.last > kQuiet && s.count < kRare;
    bool variant = false;
    if (s.arguments.size() < kVariants) {
        const std::size_t hash = std::hash<std::string>{}(arguments);
        variant = std::find(s.arguments.begin(), s.arguments.end(), hash) == s.arguments.end();
        if (variant) {
            s.arguments.push_back(hash);
        }
    }
    s.last = at;
    ++s.count;
    return first || back || variant;
}

// Each line is out at once, so the file can be followed while playing; repeats of the last one
// are counted when another call comes.
void write_repeats() {
    if (g_calls.repeats > 0) {
        std::fprintf(g_calls.file, "            ... %llu more times\n",
                     static_cast<unsigned long long>(g_calls.repeats));
        g_calls.repeats = 0;
    }
}

std::string argument(const G__value& v) {
    const auto pointer = static_cast<std::uintptr_t>(v.obj.i);
    switch (v.type) {
    case 'g': return v.obj.i ? "true" : "false";
    case 'f':
    case 'd': return std::to_string(G__double(v));
    case 'C': {
        const char* text = reinterpret_cast<const char*>(pointer);
        if (!text) {
            return "null";
        }
        std::string out = "\"";
        for (int i = 0; i < 120 && text[i]; ++i) {
            out += static_cast<unsigned char>(text[i]) < 32 ? ' ' : text[i];
        }
        return out + "\"";
    }
    case 'u':
    case 'U': {
        const char* name = v.tagnum >= 0 ? G__ClassInfo(v.tagnum).Name() : "object";
        return std::string(v.type == 'U' ? "&" : "") + (name ? name : "object");
    }
    default: return std::to_string(G__int(v));
    }
}

void log_call(const legacy_api::FunctionInfo& f, const G__param* libp) {
    if (g_calls.lines >= kMaxLines) {
        return;
    }
    char stack[512];
    G__oe_script_stack(stack, static_cast<int>(sizeof stack));
    std::string text = stack;
    if (const G__input_file* at = G__get_ifile(); at && at->name[0] != 0) {
        std::string file = at->name;
        file = file.substr(file.find_last_of("/\\") + 1);
        // The host loads X.script as oe<n>_X_script.cxx, line for line.
        if (const auto underscore = file.find('_'); file.starts_with("oe") && underscore != std::string::npos &&
                                                    file.ends_with("_script.cxx")) {
            file = file.substr(underscore + 1, file.size() - underscore - 1 - 11) + ".script";
        }
        text += "  (" + file + ":" + std::to_string(at->line_number) + ")";
    }
    text += "  ";
    if (f.scope[0] != 0) {
        text += std::string(f.scope) + "::";
    }
    text += std::string(f.name);
    const std::string site = text;
    text += "(";
    for (int i = 0; libp && i < libp->paran; ++i) {
        text += (i ? ", " : "") + argument(libp->para[i]);
    }
    text += ")";
    if (!f.implemented) {
        text += "  [stub]";
    }
    const double at = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_calls.start).count();
    if (g_calls.all) {
        if (text == g_calls.last) {
            ++g_calls.repeats;
            return;
        }
        write_repeats();
    } else if (!breaks_pattern(site, text.substr(site.size()), at)) {
        return;
    }
    std::fprintf(g_calls.file, "[%9.3f] %s\n", at, text.c_str());
    std::fflush(g_calls.file);
    g_calls.last = std::move(text);
    ++g_calls.lines;
}

const char* partial_note(const legacy_api::FunctionInfo& f) {
    for (const Partial& p : kPartial) {
        if (std::strcmp(p.scope, f.scope) == 0 && std::strcmp(p.name, f.name) == 0) {
            return p.missing;
        }
    }
    return nullptr;
}

void line(const std::string& text) {
    std::fprintf(g_report.file, "%s\n", text.c_str());
    std::fflush(g_report.file); // a crash keeps what happened before it
}

} // namespace

void start_report(const std::string& path) {
    if (g_report.file) {
        std::fclose(g_report.file);
    }
    g_report = {};
    g_report.file = std::fopen(path.c_str(), "w");
    detail::g_api_report_active = g_report.file != nullptr || g_calls.file != nullptr;
    if (g_report.file) {
        g_report.called.assign(legacy_api::kFunctionCount, false);
        std::fill_n(legacy_api::g_call_counts, legacy_api::kFunctionCount, 0);
        line("# OpenEmery script report: first occurrences as they happen, counts at the end");
    }
}

bool reporting() { return g_report.file != nullptr; }

void start_call_log(const std::string& path, bool all) {
    g_calls = {};
    g_calls.all = all;
    g_calls.file = std::fopen(path.c_str(), "w");
    g_calls.start = std::chrono::steady_clock::now();
    detail::g_api_report_active = g_report.file != nullptr || g_calls.file != nullptr;
}

void report_message(std::string_view severity, std::string_view file, int number, std::string_view text) {
    // Mods ship preprocessed scripts; the original runs them too.
    if (!g_report.file || text.starts_with("the file holds a script the original engine")) {
        return;
    }
    const std::string key = std::string(severity) + " " + std::string(file) + ":" + std::to_string(number) +
                            ": " + std::string(text);
    if (g_report.messages[key]++ == 0) {
        line(key);
    }
}

void report_rejected(std::string_view what) {
    if (g_report.file && g_report.rejected[std::string(what)]++ == 0) {
        line("refused " + std::string(what));
    }
}

void report_partial(std::string_view what) {
    if (g_report.file && g_report.partial[std::string(what)]++ == 0) {
        line("partial " + std::string(what));
    }
}

void running_functions(char* out, int size) {
    G__oe_script_stack(out, size);
}

void finish_report() {
    if (g_calls.file) {
        write_repeats();
        std::fclose(g_calls.file);
        g_calls.file = nullptr;
    }
    if (!g_report.file) {
        detail::g_api_report_active = false;
        return;
    }
    std::vector<std::pair<std::uint64_t, std::size_t>> calls;
    for (std::size_t i = 0; i < g_report.called.size(); ++i) {
        if (g_report.called[i]) {
            calls.emplace_back(legacy_api::g_call_counts[i], i);
        }
    }
    std::sort(calls.rbegin(), calls.rend());
    line("\n# Stubs and half-done functions, by calls");
    for (const auto& [count, i] : calls) {
        const legacy_api::FunctionInfo& f = legacy_api::kFunctions[i];
        const char* note = partial_note(f);
        line(std::to_string(count) + "  " + f.signature + (note ? std::string("  (partial: ") + note + ")" : ""));
    }
    line("\n# Script errors and warnings, by count");
    for (const auto& [text, count] : g_report.messages) {
        line(std::to_string(count) + "  " + text);
    }
    line("\n# Half-done callbacks, by count");
    for (const auto& [text, count] : g_report.partial) {
        line(std::to_string(count) + "  " + text);
    }
    line("\n# Refused commands, by count");
    for (const auto& [text, count] : g_report.rejected) {
        line(std::to_string(count) + "  " + text);
    }
    std::fclose(g_report.file);
    g_report.file = nullptr;
    detail::g_api_report_active = false;
}

namespace detail {
ActiveApiFrame* g_active_api_frame = nullptr;
bool g_api_report_active = false;
bool g_api_profile_timing = [] {
    const char* env = std::getenv("OE_PROFILE_SCRIPT_API");
    return env != nullptr && env[0] == '1' && env[1] == '\0';
}();

namespace {
using TimerClock = std::chrono::steady_clock;
struct Frame {
    std::vector<std::uint32_t> calls = std::vector<std::uint32_t>(legacy_api::kFunctionCount, 0);
    std::vector<std::uint32_t> used = std::vector<std::uint32_t>(legacy_api::kFunctionCount, 0);
    std::vector<TimerClock::duration> totals;
    ActiveApiFrame view{};

    Frame() {
        view.calls = calls.data();
        view.used = used.data();
        view.used_count = 0;
        if (g_api_profile_timing) {
            totals.assign(legacy_api::kFunctionCount, TimerClock::duration{});
        }
    }
};
// CINT runs on one thread. Reuse storage between calls and clear only touched entries.
std::vector<std::unique_ptr<Frame>> frames;
std::size_t depth = 0;

std::string milliseconds(TimerClock::duration d) {
    char text[48];
    std::snprintf(text, sizeof text, "%.2f ms", std::chrono::duration<double, std::milli>(d).count());
    return text;
}
} // namespace

ScriptTiming::ScriptTiming(bool enabled) : enabled_(enabled) {
    if (!enabled_) return;
    if (depth == frames.size()) frames.push_back(std::make_unique<Frame>());
    g_active_api_frame = &frames[depth]->view;
    ++depth;
    start_ = TimerClock::now();
}

ScriptTiming::~ScriptTiming() {
    if (!enabled_) return;
    Frame& frame = *frames[--depth];
    const std::size_t n = frame.view.used_count;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t id = frame.used[i];
        frame.calls[id] = 0;
        if (!frame.totals.empty()) frame.totals[id] = {};
    }
    frame.view.used_count = 0;
    g_active_api_frame = depth > 0 ? &frames[depth - 1]->view : nullptr;
}

void record_api_time(std::size_t id, TimerClock::duration elapsed) {
    if (!depth) return;
    Frame& frame = *frames[depth - 1];
    if (frame.totals.empty()) frame.totals.assign(legacy_api::kFunctionCount, TimerClock::duration{});
    frame.totals[id] += elapsed;
}

std::string ScriptTiming::slow_summary(std::chrono::milliseconds threshold) const {
    if (!enabled_) return {};
    const auto elapsed = TimerClock::now() - start_;
    if (elapsed < threshold) return {};
    Frame& frame = *frames[depth - 1];
    const std::size_t n = frame.view.used_count;
    const auto count = std::min<std::size_t>(3, n);
    const bool has_totals = g_api_profile_timing && !frame.totals.empty();
    auto begin = frame.used.begin();
    auto end = begin + static_cast<std::ptrdiff_t>(n);
    std::partial_sort(begin, begin + static_cast<std::ptrdiff_t>(count), end,
                      [&](std::uint32_t a, std::uint32_t b) {
                          if (has_totals) return frame.totals[a] > frame.totals[b];
                          return frame.calls[a] > frame.calls[b];
                      });
    std::string result = milliseconds(elapsed);
    for (std::size_t i = 0; i < count; ++i) {
        const auto id = frame.used[i];
        const auto& fn = legacy_api::kFunctions[id];
        result += " | ";
        if (*fn.scope) result += std::string(fn.scope) + "::";
        result += std::string(fn.name) + " x" + std::to_string(frame.calls[id]);
        if (has_totals) result += " " + milliseconds(frame.totals[id]);
    }
    return result;
}

void report_call(std::size_t id, const G__param* libp) {
    if (g_calls.file && id < legacy_api::kFunctionCount) {
        log_call(legacy_api::kFunctions[id], libp);
    }
    if (!g_report.file || id >= g_report.called.size() || g_report.called[id]) {
        return;
    }
    const legacy_api::FunctionInfo& f = legacy_api::kFunctions[id];
    const char* note = partial_note(f);
    if (f.implemented && !note) {
        return;
    }
    g_report.called[id] = true;
    std::string where;
    if (const G__input_file* at = G__get_ifile(); at && at->name[0] != 0) {
        where = std::string("  at ") + at->name + ":" + std::to_string(at->line_number);
    }
    line(std::string(note ? "partial " : "stub ") + f.signature + where);
}

} // namespace detail
} // namespace oe::script
