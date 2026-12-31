#pragma once
// A play session's report for whoever works on the engine (oe-viewer --log-stubs): every
// stub or half-done API function a mod calls, script errors and warnings, and commands the
// game refused. Each is written as it first happens; a summary with counts follows at the end.

#include <chrono>
#include <cstddef>
#include <cstdint>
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
// Active per-invocation call counters exposed for inline recording from generated API stubs.
// Scripts run on one thread, so a single pointer + boolean guards avoid cross-TU calls and
// steady_clock::now() overhead on every API call.
struct ActiveApiFrame {
    std::uint32_t* calls = nullptr;
    std::uint32_t* used = nullptr;
    std::size_t used_count = 0;
};

extern ActiveApiFrame* g_active_api_frame;
extern bool g_api_report_active;
extern bool g_api_profile_timing;

// From the CINT stubs: kFunctions entry `id` was just called with these arguments.
void report_call(std::size_t id, const ::G__param* libp);
void record_api_time(std::size_t id, std::chrono::steady_clock::duration elapsed);

// One frame per nested host call. Only active when the server supplies a log sink.
class ScriptTiming {
public:
    explicit ScriptTiming(bool enabled);
    ~ScriptTiming();
    ScriptTiming(const ScriptTiming&) = delete;
    ScriptTiming& operator=(const ScriptTiming&) = delete;
    std::string slow_summary(std::chrono::milliseconds threshold) const;

private:
    bool enabled_;
    std::chrono::steady_clock::time_point start_;
};

class ApiTimer {
public:
    inline ApiTimer(std::size_t id, const ::G__param* args) noexcept
        : id_(id), timed_(g_api_profile_timing && g_active_api_frame != nullptr) {
        if (ActiveApiFrame* frame = g_active_api_frame) {
            if (frame->calls[id]++ == 0) {
                frame->used[frame->used_count++] = static_cast<std::uint32_t>(id);
            }
        }
        if (g_api_report_active) [[unlikely]] {
            report_call(id, args);
        }
        if (timed_) [[unlikely]] {
            start_ = std::chrono::steady_clock::now();
        }
    }
    inline ~ApiTimer() noexcept {
        if (timed_) [[unlikely]] {
            record_api_time(id_, std::chrono::steady_clock::now() - start_);
        }
    }
    ApiTimer(const ApiTimer&) = delete;
    ApiTimer& operator=(const ApiTimer&) = delete;

private:
    std::size_t id_;
    bool timed_;
    std::chrono::steady_clock::time_point start_{};
};
} // namespace oe::script::detail
