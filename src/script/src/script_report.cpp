#include "oe/script/script_report.hpp"

#include "cint_support.hpp"
#include "oe/script/legacy_api_table.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>

namespace oe::script {
namespace {

// Implemented, but only part of what the original does. Add what you find.
struct Partial {
    const char* scope;
    const char* name;
    const char* missing;
};
constexpr Partial kPartial[] = {
    {"Weather", "SetFogIntensity", "fog is remembered, not drawn"},
    {"Weather", "SetFogVisible", "fog is remembered, not drawn"},
    {"Weather", "SetStormIntensity", "remembered, has no effect"},
    {"Mission", "ShowBlackBars", "no fade"},
    {"Mission", "StartCutScene", "the argument is ignored"},
};

struct Report {
    std::FILE* file = nullptr;
    std::vector<bool> called;             // by kFunctions index, stubs and partial ones
    std::map<std::string, std::uint64_t> messages, rejected;
};
Report g_report;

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
    finish_report();
    g_report = {};
    g_report.file = std::fopen(path.c_str(), "w");
    if (g_report.file) {
        g_report.called.assign(legacy_api::kFunctionCount, false);
        std::fill_n(legacy_api::g_call_counts, legacy_api::kFunctionCount, 0);
        line("# OpenEmery script report: first occurrences as they happen, counts at the end");
    }
}

bool reporting() { return g_report.file != nullptr; }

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

void finish_report() {
    if (!g_report.file) {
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
    line("\n# Refused commands, by count");
    for (const auto& [text, count] : g_report.rejected) {
        line(std::to_string(count) + "  " + text);
    }
    std::fclose(g_report.file);
    g_report.file = nullptr;
}

namespace detail {

void report_call(std::size_t id) {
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
