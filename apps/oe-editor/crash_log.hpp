#pragma once
// A report on disk when the editor dies (docs/editor-plan.md section 6, stability rules): what
// happened, the last log lines and, where the system can tell, the call stack. It is written by
// best effort from a crashing process.

#include <filesystem>
#include <string_view>

namespace oe::editor_app {

// Handles crashes from now on; the report replaces `file`.
void install_crash_log(const std::filesystem::path& file);
// Remembers a log line for the report (the latest ones are kept).
void crash_log_note(std::string_view line);

} // namespace oe::editor_app
