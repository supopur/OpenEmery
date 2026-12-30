#pragma once
// Sends reports to our own server, squasher.nazev.eu (docs/crash-reports.md "Sending"). Only what the player
// agreed to: with the Send button, or for script errors once and for all with "Always send".

#include "oe/crash/report.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace oe::crash {

enum class Answer : std::uint8_t {
    None,    // nothing was sent yet
    Taken,
    TooMany, // the server wants no more from here for now
    Refused, // it will never take this one
    Silent,  // no server, no network, or it has a problem
    NoCurl,  // macOS and Linux: the system's curl is missing
};
const char* explain(Answer answer); // for the player

// Sends a crash report. Blocks, for a minute at most.
Answer send(const Report& report);

// Script errors: a thread of their own sends them. Each goes out once while the program runs, and at most
// ten in all. Any thread.
void send_script_errors();             // those collected now
void always_send_script_errors(bool on); // also those to come, as they happen
struct ScriptSending {
    bool busy = false;
    std::size_t sent = 0, left = 0; // of the errors of this game
    Answer last = Answer::None;
};
ScriptSending script_sending();

// What a player reports from the game, after install().
struct BugReport {
    std::string note;                  // in their own words
    std::string details;               // bug_details(), as the player saw it
    std::vector<std::uint8_t> picture; // a JPEG or PNG file, or empty
};
std::string bug_details(); // mod, map, computer, last log lines and script errors
void send_bug(BugReport report); // on a thread of its own. One at a time: ignored while busy
struct BugSending {
    bool busy = false;
    Answer last = Answer::None;
};
BugSending bug_sending();

} // namespace oe::crash
