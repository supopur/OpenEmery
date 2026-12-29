#pragma once
// Crash reports as oe-bugsquasher reads, shows and saves them (docs/crash-reports.md).

#include "oe/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace oe::crash {

struct Frame {
    std::uint64_t address = 0;
    std::string module;       // empty: unknown
    std::uint64_t offset = 0; // from the module's start
    std::string symbol;       // empty: unknown
};

struct Report {
    std::string name;    // the program, as the player calls it
    std::string version; // "0.1.4 (commit)"
    std::string when;    // local time
    std::string reason;  // for the player
    std::string detail;  // for us: the signal or exception
    std::vector<std::pair<std::string, std::string>> facts;
    std::string script; // script functions running at the time
    std::vector<Frame> frames;
    std::vector<std::string> log;
    std::string player; // what the player wrote

    std::filesystem::path folder; // where reports go
    std::string stamp;            // the report's file name without extension
    std::vector<std::string> restart;
};

// Waits until the program of this record has ended. True: it crashed.
bool wait_for_crash(const std::filesystem::path& record);
Result<Report> read_record(const std::filesystem::path& record);
void add_system_facts(Report& report);

std::string to_text(const Report& report);
// Writes `<folder>/<stamp>.txt`, replacing it, and deletes the oldest reports beyond 20.
Result<std::filesystem::path> save(const Report& report);

// Records left by crashes nobody was shown; others of dead programs are deleted.
std::vector<std::filesystem::path> pending(const std::filesystem::path& folder);
// The window for this record is open: nobody else shows it.
void mark_shown(const std::filesystem::path& record);

// What must not leave the computer: the names of the user and the machine, and addresses.
struct Private {
    std::string home, user, computer;
};
Private private_names();
std::string scrub(std::string text, const Private& names);

} // namespace oe::crash
