#pragma once
// What a program does so that its crash is reported (docs/crash-reports.md). install() starts
// oe-bugsquasher, which sleeps until this program ends. What it will need lies in a small file mapped
// into memory, the session record: the system keeps it whatever happens to this process.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace oe::crash {

struct Options {
    std::string name;                   // what the player calls it: "OpenEmery"
    std::filesystem::path folder;       // for reports and session records; created
    std::filesystem::path log;          // the program's log file, or empty
    std::vector<std::string> arguments; // to start it again; the first one is replaced by its real path
};

// Call it early and once. False: crashes are recorded but no window will open now, because
// oe-bugsquasher is missing or did not start; the next start shows them.
bool install(const Options& options);

// A fact for the report, such as {"Mod", "BFERF 1.0.2"}. An empty value removes it. Any thread.
void context(std::string_view key, std::string_view value);
// A line for the report's log: the last ones are kept. Any thread.
void note(std::string_view line);

// Room to handle an overflow of the calling thread's stack. install() does it for its own thread.
// Call it at the start of threads that run scripts or recurse deeply.
void prepare_thread();

// Writes the script functions running now into a buffer. Called from the crash handler.
void set_script_stack(void (*write)(char* out, int size));

// For trying it out: with OE_CRASH_TEST=memory|stack|abort|exception|thread in the environment this
// crashes. install() takes the variable out, so that a restarted program does not crash again.
void test_point();

// Makes room for a new log: `file` becomes `<name>.1<extension>`, the one before `.2`, up to `keep`.
void rotate_log(const std::filesystem::path& file, int keep = 5);

} // namespace oe::crash
