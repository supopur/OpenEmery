#include "oe/crash/send.hpp"

#include "oe/crash/script_errors.hpp"
#include "record.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <thread>

namespace oe::crash {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kServer = "https://squasher.nazev.eu";
constexpr std::size_t kMostErrors = 10;        // a run of the program sends no more script errors
constexpr std::size_t kLongestDetails = 100'000; // bytes; the server takes 256 KB in all

// Where reports go. OE_REPORTS_URL names another server, for trying out; plain HTTP only on this computer.
std::string server() {
    const char* other = std::getenv("OE_REPORTS_URL");
    const std::string url = other ? other : std::string(kServer);
    const bool local = url.starts_with("http://127.0.0.1:") || url.starts_with("http://localhost:");
    return url.starts_with("https://") || local ? url : std::string();
}

std::string in_quotes(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (static_cast<unsigned char>(c) < 0x20) {
            out += ' ';
        } else {
            out += c;
        }
    }
    return out + '"';
}

// Every line as valid UTF-8, and not too long: the server refuses anything else.
std::string details(std::string_view text) {
    std::string out;
    for (std::size_t at = 0; at < text.size() && out.size() < kLongestDetails;) {
        const auto end = std::min(text.find('\n', at), text.size());
        out += clean(text.substr(at, end - at)) + "\n";
        at = end + 1;
    }
    return out;
}

class Json {
  public:
    Json& raw(std::string_view key, std::string_view value) {
        out_ += out_.empty() ? '{' : ',';
        out_ += in_quotes(key) + ":";
        out_ += value;
        return *this;
    }
    Json& add(std::string_view key, std::string_view text) {
        return text.empty() ? *this : raw(key, in_quotes(clean(text)));
    }
    std::string end() { return out_ + "}"; }

  private:
    std::string out_;
};

// What both kinds have: "0.1.4 (0123456789)" in its parts, mod, map and computer.
Json common(std::string_view version, const Facts& facts, std::string_view player) {
    Json json;
    const auto space = version.find(' ');
    json.add("version", version.substr(0, space));
    if (space != version.npos) {
        std::string_view commit = version.substr(space + 1);
        if (commit.size() > 2 && commit.front() == '(' && commit.back() == ')') {
            json.add("commit", commit.substr(1, commit.size() - 2));
        }
    }
    json.add("player", player);
    std::string system;
    for (const auto& [key, value] : facts) {
        if (key == "Mod" || key == "Map") {
            json.add(key == "Mod" ? "mod" : "map", value);
        } else if (key == "System" || key == "Processor" || key == "Memory" || key == "Graphics") {
            system += (system.empty() ? "" : "; ") + value;
        }
    }
    return json.add("system", system);
}

std::string number_of(std::string_view version) {
    return std::string(version.substr(0, version.find(' ')));
}

Answer deliver(const Message& message, const std::string& version) {
    const std::string url = server();
    if (url.empty()) {
        return Answer::Silent;
    }
    const int status = post(url + "/v1/" + message.kind, "OpenEmery/" + version, message.body);
    return status == -1                                     ? Answer::NoCurl
           : status == 202                                  ? Answer::Taken
           : status == 429                                  ? Answer::TooMany
           : status >= 400 && status < 500 && status != 408 ? Answer::Refused
                                                            : Answer::Silent;
}

struct Sender {
    std::mutex mutex;
    std::condition_variable wake;
    std::deque<Outgoing> queue;
    enum class At : std::uint8_t { Waiting, Taken, Failed };
    std::map<std::string, At> errors;
    std::size_t taken = 0, waiting = 0;
    bool started = false, always = false, enough = false;
    Answer last = Answer::None;

    void run() {
        std::string version;
        if (const auto session = session_facts()) {
            version = number_of(session->version);
        }
        std::unique_lock lock(mutex);
        for (;;) {
            wake.wait(lock, [&] { return !queue.empty(); });
            const Outgoing out = std::move(queue.front());
            queue.pop_front();
            Answer answer = Answer::TooMany;
            if (!enough) {
                lock.unlock();
                answer = deliver(out.message, version);
                lock.lock();
            }
            last = answer;
            enough = enough || answer == Answer::TooMany;
            errors[out.key] = answer == Answer::Taken ? At::Taken : At::Failed;
            taken += answer == Answer::Taken ? 1 : 0;
            --waiting;
        }
    }
};
// Never destroyed: its thread may still be at work when the program ends, and simply ends with it.
Sender& sender() {
    static Sender* const s = new Sender;
    return *s;
}

std::string base64(const std::vector<std::uint8_t>& data) {
    constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::size_t n = std::min<std::size_t>(3, data.size() - i);
        std::uint32_t bits = 0;
        for (std::size_t k = 0; k < 3; ++k) {
            bits = bits << 8 | (k < n ? data[i + k] : 0u);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            out += k <= n ? kLetters[bits >> (18 - 6 * k) & 63] : '=';
        }
    }
    return out;
}

// This program's facts and the computer's, without names.
Facts all_facts(const Session& session, const Private& names) {
    Facts facts;
    for (const auto& [key, value] : session.facts) {
        facts.emplace_back(key, scrub(value, names));
    }
    Report system;
    add_system_facts(system);
    facts.insert(facts.end(), system.facts.begin(), system.facts.end());
    return facts;
}

struct Bug {
    std::mutex mutex;
    BugSending state;
};
Bug& bug() { // never destroyed, like the sender
    static Bug* const b = new Bug;
    return *b;
}

} // namespace

const char* explain(Answer answer) {
    switch (answer) {
    case Answer::TooMany:
        return "The server takes no more reports from you for now.";
    case Answer::Refused:
        return "The server refused the report.";
    case Answer::Silent:
        return "The server didn't answer. Check your connection.";
    case Answer::NoCurl:
        return "Sending needs the program curl.";
    case Answer::None:
    case Answer::Taken:
        break;
    }
    return "";
}

std::string player_id(const fs::path& folder) {
    const fs::path file = folder / "report-id.txt";
    std::string id;
    std::ifstream(file) >> id;
    if (id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos) {
        return id;
    }
    id.clear();
    std::random_device random;
    for (int i = 0; i < 4; ++i) {
        char part[9];
        std::snprintf(part, sizeof part, "%08x", random());
        id += part;
    }
    std::ofstream(file) << id << "\n";
    return id;
}

Message message(const Report& report, std::string_view player) {
    Json json = common(report.version, report.facts, player);
    json.add("reason", report.detail.empty() ? report.reason : report.reason + ": " + report.detail);
    std::string stack;
    for (const Frame& f : report.frames) {
        stack += stack.empty() ? "[" : ",";
        stack += Json()
                     .add("module", f.module)
                     .add("function", f.symbol)
                     .raw("offset", std::to_string(f.module.empty() ? f.address : f.offset))
                     .end();
    }
    if (!stack.empty()) {
        json.raw("stack", stack + "]");
    }
    json.add("note", report.player);
    return {"crash", json.raw("details", in_quotes(details(to_text(report)))).end()};
}

Message message(const ScriptError& error, std::string_view version, const Facts& facts, std::string_view player) {
    Json json = common(version, facts, player);
    json.add("message", error.text.empty() ? "Unknown error" : error.text).add("file", error.file);
    if (error.line > 0) {
        json.raw("line", std::to_string(error.line));
    }
    const auto inner = error.running.rfind("> ");
    json.add("function", inner == std::string::npos ? error.running : error.running.substr(inner + 2));
    std::string text;
    for (const auto& [key, value] : facts) {
        text += key + ": " + value + "\n";
    }
    return {"script", json.raw("details", in_quotes(details(text + "\n" + to_text(error)))).end()};
}

Message message(const BugReport& report, std::string_view version, const Facts& facts, std::string_view player) {
    Json json = common(version, facts, player);
    json.raw("note", in_quotes(details(report.note))).raw("details", in_quotes(details(report.details)));
    if (!report.picture.empty()) {
        json.raw("screenshot", in_quotes(base64(report.picture)));
    }
    return {"bug", json.end()};
}

std::string bug_details() {
    const auto session = session_facts();
    if (!session) {
        return {};
    }
    const Private names = private_names();
    std::string out = session->name + " " + session->version + "\n";
    for (const auto& [key, value] : all_facts(*session, names)) {
        out += key + ": " + value + "\n";
    }
    if (const auto log = session_log(); !log.empty()) {
        out += "\nLast log lines\n";
        for (const std::string& line : log) {
            out += scrub(clean(line), names) + "\n";
        }
    }
    if (const auto errors = script_errors(); !errors.empty()) {
        out += "\nScript errors\n";
        for (const ScriptError& error : errors.list()) {
            out += to_text(error) + "\n";
        }
    }
    return out;
}

void send_bug(BugReport report) {
    const auto session = session_facts();
    Bug& b = bug();
    const std::scoped_lock lock(b.mutex);
    if (!session || b.state.busy) {
        return;
    }
    b.state.busy = true;
    std::thread([&b, session = *session, report = std::move(report)]() mutable {
        const Private names = private_names();
        report.note = scrub(std::move(report.note), names);
        const Answer answer = deliver(
            message(report, session.version, all_facts(session, names), player_id(session.folder)),
            number_of(session.version));
        const std::scoped_lock done(b.mutex);
        b.state = {false, answer};
    }).detach();
}

BugSending bug_sending() {
    Bug& b = bug();
    const std::scoped_lock lock(b.mutex);
    return b.state;
}

Answer send(const Report& report) {
    // The player's own words may name them too.
    Report cleaned = report;
    cleaned.player = scrub(clean(report.player), private_names());
    return deliver(message(cleaned, player_id(report.folder)), number_of(report.version));
}

bool wants_script_error(const std::string& key, bool again) {
    Sender& s = sender();
    const std::scoped_lock lock(s.mutex);
    if (const auto known = s.errors.find(key);
        known != s.errors.end() && !(again && known->second == Sender::At::Failed)) {
        return false;
    }
    if (s.enough || s.taken + s.waiting >= kMostErrors) {
        s.last = Answer::TooMany;
        return false;
    }
    return true;
}

void queue_script_error(Outgoing outgoing) {
    Sender& s = sender();
    const std::scoped_lock lock(s.mutex);
    s.errors[outgoing.key] = Sender::At::Waiting;
    ++s.waiting;
    s.queue.push_back(std::move(outgoing));
    if (!s.started) {
        s.started = true;
        std::thread([&s] { s.run(); }).detach();
    }
    s.wake.notify_one();
}

void always_send_script_errors(bool on) {
    Sender& s = sender();
    {
        const std::scoped_lock lock(s.mutex);
        s.always = on;
    }
    if (on) {
        send_script_errors();
    }
}

bool always_sending() {
    Sender& s = sender();
    const std::scoped_lock lock(s.mutex);
    return s.always;
}

ScriptSending sending_of(const std::vector<std::string>& keys) {
    Sender& s = sender();
    const std::scoped_lock lock(s.mutex);
    ScriptSending out{s.waiting > 0, 0, 0, s.last};
    for (const std::string& key : keys) {
        const auto known = s.errors.find(key);
        ++(known != s.errors.end() && known->second == Sender::At::Taken ? out.sent : out.left);
    }
    return out;
}

} // namespace oe::crash
