#pragma once
// Errors in a mod's scripts, for the player and for whoever fixes the mod (docs/crash-reports.md "Script
// errors"). The game goes on after one. The same error counts up instead of being kept again, so a script
// that fails on every tick costs one entry.

#include "oe/core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace oe::crash {

struct ScriptCode {
    int first_line = 1;
    std::vector<std::string> lines;
};
inline constexpr int kCodeAround = 10; // lines above and below the one that failed
// The lines around `line` (1-based) of a script; none if it has no such line.
ScriptCode code_around(std::string_view source, int line);

struct ScriptError {
    std::string file; // "mod:Scripts/Game/Command/VcmdSiren.script"
    int line = 0;     // 0: unknown
    std::string text;
    std::string running; // script functions, outermost first
    ScriptCode code;
    std::uint64_t count = 1;
};

// The errors of one game. Not thread-safe.
class ScriptErrors {
  public:
    static constexpr std::size_t kMost = 50; // different ones; the rest is only counted

    // The entry when it is new and was kept, else null. `code` is asked only then.
    ScriptError* add(ScriptError error, const std::function<ScriptCode()>& code);
    const std::vector<ScriptError>& list() const { return list_; }
    std::uint64_t left_out() const { return left_out_; }
    bool empty() const { return list_.empty(); }

  private:
    std::vector<ScriptError> list_;
    std::map<std::string, std::size_t> known_;
    std::uint64_t left_out_ = 0;
};
std::string to_text(const ScriptError& error);

// What the program collects, after install(). Any thread.
void begin_script_errors(); // a game starts: those of the last one are forgotten
void script_error(ScriptError error, const std::function<ScriptCode()>& code);
std::size_t script_error_count(); // different ones; cheap
ScriptErrors script_errors();     // a copy
// Writes the report now (also done for every new error): the counts have grown since. Empty: no errors.
std::filesystem::path save_script_errors();
std::string script_error_report(); // as text

} // namespace oe::crash
