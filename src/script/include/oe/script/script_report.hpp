#pragma once
// A play session's report for whoever works on the engine (oe-viewer --log-stubs): every
// stub or half-done API function a mod calls, script errors and warnings, and commands the
// game refused. Each is written as it first happens; a summary with counts follows at the end.

#include <cstddef>
#include <string>
#include <string_view>

namespace oe::script {

// Starts (and empties) the report. Scripts run on one thread.
void start_report(const std::string& path);
bool reporting();
void report_message(std::string_view severity, std::string_view file, int line, std::string_view text);
void report_rejected(std::string_view what);
// Appends the counts and closes the file.
void finish_report();

} // namespace oe::script

namespace oe::script::detail {
// From the CINT stubs: kFunctions entry `id` was just called.
void report_call(std::size_t id);
} // namespace oe::script::detail
