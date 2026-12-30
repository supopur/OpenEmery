#pragma once
// The session record: written by the running program and its crash handler, read by oe-bugsquasher.
// Plain fixed memory, so that a handler needs neither malloc nor locks. Both sides are the same build.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace oe::crash {

struct ScriptSending;

inline constexpr std::uint32_t kRecordMagic = 0x51534245, kRecordVersion = 1;
inline constexpr std::size_t kFacts = 24, kLogLines = 64, kFrames = 64, kRestartArguments = 32;

enum class State : std::uint32_t { Running, Crashed, Shown };
enum class Reason : std::uint32_t { Unknown, Memory, Stack, Abort, Exception, Arithmetic, Instruction };

struct Record {
    std::uint32_t magic, version;
    std::atomic<std::uint32_t> state;
    std::uint32_t reason;
    std::uint64_t pid;
    std::int64_t crashed_at; // seconds since 1970
    char name[64], program_version[64];
    char log_file[1024];
    char restart[kRestartArguments][512]; // ends at an empty one
    struct {
        char key[32], value[256];
    } facts[kFacts];
    std::atomic<std::uint32_t> next_line;
    char log[kLogLines][256];
    char detail[512];
    char script[1024];
    std::uint32_t frame_count;
    std::uint64_t addresses[kFrames];
    struct {
        char module[128];
        std::uint64_t offset;
        char symbol[256];
    } frames[kFrames];
    // Windows: what the watcher needs to look into the crashed process.
    std::uint32_t thread;
    std::uint64_t exception;
};
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
static_assert(std::is_standard_layout_v<Record>);

template <std::size_t N> void put(char (&to)[N], std::string_view from) {
    const std::size_t n = from.size() < N ? from.size() : N - 1;
    std::memcpy(to, from.data(), n);
    std::memset(to + n, 0, N - n);
}
template <std::size_t N> std::string_view get(const char (&from)[N]) {
    std::size_t n = 0;
    while (n < N && from[n] != 0) {
        ++n;
    }
    return {from, n};
}

// The record in a file, shared with it. Null when it cannot be made or is not one of ours.
Record* map_record(const std::filesystem::path& file, bool create);
void unmap_record(Record* record);
bool process_alive(std::uint64_t pid);

// Per system: the handlers, the watcher's start and this program's own path.
extern Record* g_record;
extern void (*g_script_stack)(char* out, int size);
void install_handlers();
bool start_squasher(const std::filesystem::path& squasher, const std::filesystem::path& record, bool watch);
std::filesystem::path program_path();
std::uint64_t process_id();

// What install() and context() were told; nothing before install().
struct Session {
    std::string name, version;
    std::filesystem::path folder;
    std::vector<std::pair<std::string, std::string>> facts;
};
std::optional<Session> session_facts();

// Valid UTF-8 on one line, whatever it was.
std::string clean(std::string_view text);
// A message of the report server's protocol, version 1, as JSON.
using Facts = std::vector<std::pair<std::string, std::string>>;
struct Message {
    std::string kind, body; // "crash", "script" or "bug"
};
std::string player_id(const std::filesystem::path& folder); // random, made once, for reports only
struct Report;
struct ScriptError;
struct BugReport;
Message message(const Report& report, std::string_view player);
Message message(const ScriptError& error, std::string_view version, const Facts& facts, std::string_view player);
Message message(const BugReport& report, std::string_view version, const Facts& facts, std::string_view player);
std::vector<std::string> session_log(); // the last lines of this program's log, as they are

// POSTs to a URL. The HTTP status; 0: no answer, -1: no curl.
int post(const std::string& url, const std::string& agent, const std::string& body);

// One script error on its way: `key` tells errors apart. Called with the collection locked.
struct Outgoing {
    std::string key;
    Message message;
};
bool wants_script_error(const std::string& key, bool again); // not sent, not waiting, and there is room
void queue_script_error(Outgoing outgoing);
bool always_sending();
ScriptSending sending_of(const std::vector<std::string>& keys);

// Deletes the oldest `<start>*.txt` beyond `keep`, by name, and dumps of the same name.
void keep_newest(const std::filesystem::path& folder, std::string_view start, std::size_t keep);

} // namespace oe::crash
