#include "oe/crash/script_errors.hpp"

#include "oe/core/text.hpp"
#include "oe/crash/report.hpp"
#include "oe/crash/send.hpp"
#include "record.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <optional>

namespace oe::crash {

namespace fs = std::filesystem;

namespace {

constexpr std::size_t kLongest = 300; // bytes of a line of code or a message
constexpr std::size_t kReportsKept = 20;

std::string shorten(std::string text) {
    if (text.size() > kLongest) {
        std::size_t end = kLongest;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) {
            --end; // not in the middle of a character
        }
        text.resize(end);
        text += "...";
    }
    return text;
}

// The same error again: numbers in the text (a pointer, an index) do not make another one of it.
std::string key_of(const ScriptError& e) {
    std::string key = e.file + ":" + std::to_string(e.line) + ":";
    for (const char c : e.text) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            key += c;
        }
    }
    return key;
}

struct Collected {
    std::mutex mutex;
    ScriptErrors errors;
    std::string stamp, when; // of the first one
    std::vector<std::pair<std::string, std::string>> system;
    Private names;
};
Collected& collected() {
    static Collected c;
    return c;
}
std::atomic<std::size_t> g_count{0};

std::string now(const char* format) {
    const std::time_t t = std::time(nullptr);
    std::tm parts{};
#ifdef _WIN32
    localtime_s(&parts, &t);
#else
    localtime_r(&t, &parts);
#endif
    char out[64];
    return {out, std::strftime(out, sizeof out, format, &parts)};
}

std::string report_text(const Collected& c) {
    std::string out;
    if (const auto session = session_facts()) {
        out = session->name + " " + session->version + ": script errors\n" + c.when + "\n\n";
        for (const auto& [key, value] : session->facts) {
            out += key + ": " + scrub(value, c.names) + "\n";
        }
    }
    for (const auto& [key, value] : c.system) {
        out += key + ": " + value + "\n";
    }
    for (const ScriptError& e : c.errors.list()) {
        out += "\n" + to_text(e);
    }
    if (c.errors.left_out() > 0) {
        out += "\nOther errors after these: " + std::to_string(c.errors.left_out()) + "\n";
    }
    return out;
}

fs::path write(const Collected& c) {
    const auto session = session_facts();
    if (!session || c.errors.empty()) {
        return {};
    }
    const fs::path file = session->folder / (c.stamp + ".txt");
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    const std::string text = report_text(c);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    return out ? file : fs::path{};
}

// Hands an error to the sender. With `again` also one that did not get through before.
void hand_over(const Collected& c, const ScriptError& error, bool again) {
    const auto session = session_facts();
    const std::string key = key_of(error);
    if (!session || !wants_script_error(key, again)) {
        return;
    }
    Facts facts;
    for (const auto& [name, value] : session->facts) {
        facts.emplace_back(name, scrub(value, c.names));
    }
    facts.insert(facts.end(), c.system.begin(), c.system.end());
    queue_script_error({key, message(error, session->version, facts, player_id(session->folder))});
}

} // namespace

ScriptCode code_around(std::string_view source, int line) {
    ScriptCode out;
    out.first_line = std::max(1, line - kCodeAround);
    int number = 1;
    for (std::size_t at = 0; line > 0 && at <= source.size() && number <= line + kCodeAround; ++number) {
        const std::size_t end = std::min(source.find('\n', at), source.size());
        if (number >= out.first_line && !(end == source.size() && at == end)) {
            std::string text;
            for (const char c : source.substr(at, end - at)) {
                if (c == '\t') {
                    text += "    ";
                } else if (static_cast<unsigned char>(c) >= 0x20) {
                    text += c;
                }
            }
            out.lines.push_back(shorten(std::move(text)));
        }
        at = end + 1;
    }
    if (out.first_line + static_cast<int>(out.lines.size()) <= line) {
        out.lines.clear(); // the script ends before it
    }
    return out;
}

ScriptError* ScriptErrors::add(ScriptError error, const std::function<ScriptCode()>& code) {
    const auto [it, fresh] = known_.try_emplace(key_of(error), list_.size());
    if (!fresh) {
        ++list_[it->second].count;
        return nullptr;
    }
    if (list_.size() >= kMost) {
        known_.erase(it); // or a script that makes up new errors would fill the memory
        ++left_out_;
        return nullptr;
    }
    error.text = shorten(std::move(error.text));
    if (code) {
        error.code = code();
    }
    error.count = 1;
    list_.push_back(std::move(error));
    return &list_.back();
}

std::string to_text(const ScriptError& e) {
    std::string out = (e.file.empty() ? "Unknown script" : e.file) + (e.line > 0 ? ":" + std::to_string(e.line) : "") +
                      "\n" + e.text + "\n";
    if (e.count > 1) {
        out += "Happened " + std::to_string(e.count) + " times\n";
    }
    if (!e.running.empty()) {
        out += "Running: " + e.running + "\n";
    }
    int number = e.code.first_line;
    for (const std::string& line : e.code.lines) {
        char start[24];
        std::snprintf(start, sizeof start, "%s%5d  ", number == e.line ? ">" : " ", number);
        out += start + line + "\n";
        ++number;
    }
    return out;
}

void begin_script_errors() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    write(c); // the last counts
    c.errors = {};
    g_count = 0;
}

void script_error(ScriptError error, const std::function<ScriptCode()>& code) {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    if (c.system.empty()) {
        Report system;
        add_system_facts(system);
        c.system = std::move(system.facts);
        c.names = private_names();
    }
    // Only a new error is cleaned: scripts can fail on every tick.
    ScriptError* const fresh = c.errors.add(std::move(error), code);
    if (!fresh) {
        return;
    }
    fresh->text = scrub(clean(fresh->text), c.names);
    for (std::string& line : fresh->code.lines) {
        line = scrub(clean(line), c.names);
    }
    if (c.errors.list().size() == 1) {
        c.stamp = "scripts-" + now("%Y-%m-%d_%H-%M-%S");
        c.when = now("%Y-%m-%d %H:%M:%S");
        if (const auto session = session_facts()) {
            keep_newest(session->folder, "scripts-", kReportsKept - 1);
        }
    }
    fresh->running = scrub(clean(fresh->running), c.names);
    g_count = c.errors.list().size();
    write(c);
    if (always_sending()) {
        hand_over(c, *fresh, false);
    }
}

void send_script_errors() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    for (const ScriptError& error : c.errors.list()) {
        hand_over(c, error, true);
    }
}

ScriptSending script_sending() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    std::vector<std::string> keys;
    for (const ScriptError& error : c.errors.list()) {
        keys.push_back(key_of(error));
    }
    return sending_of(keys);
}

std::size_t script_error_count() {
    return g_count;
}

ScriptErrors script_errors() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    return c.errors;
}

fs::path save_script_errors() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    return write(c);
}

std::string script_error_report() {
    auto& c = collected();
    const std::scoped_lock lock(c.mutex);
    return report_text(c);
}

} // namespace oe::crash
