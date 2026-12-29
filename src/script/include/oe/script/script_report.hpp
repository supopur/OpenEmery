#pragma once
// A play session's report for whoever works on the engine (oe-viewer --log-stubs): every
// stub or half-done API function a mod calls, script errors and warnings, and commands the
// game refused. Each is written as it first happens; a summary with counts follows at the end.

#include <cstddef>
#include <string>
#include <string_view>

struct G__param;

namespace oe::script {

// Starts (and empties) the report. Scripts run on one thread.
void start_report(const std::string& path);
bool reporting();
void report_message(std::string_view severity, std::string_view file, int line, std::string_view text);
void report_rejected(std::string_view what);
// Something a script asked for through a callback that the game does only in part.
void report_partial(std::string_view what);
// Starts (and empties) a log of API calls (oe-viewer --log-calls): seconds since the start, the
// script functions running, file and line, the call and its arguments. Only what breaks the
// pattern: a call from a new place, its first few different arguments, or a rare one coming back
// after 10 s. With `all`, every call, one repeated at once counted on its line.
void start_call_log(const std::string& path, bool all);
// The script functions running now, outermost first: "A > C::B". Usable from a crash handler.
void running_functions(char* out, int size);
// Appends the counts and closes the files.
void finish_report();

} // namespace oe::script

namespace oe::script::detail {
// From the CINT stubs: kFunctions entry `id` was just called with these arguments.
void report_call(std::size_t id, const ::G__param* libp);
} // namespace oe::script::detail
