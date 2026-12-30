// Windows: the crashing process only says that it crashed and waits. oe-bugsquasher reads its stack
// and writes the dump from outside (watch_windows.cpp), so a broken heap or a full stack does not matter.
#include "oe/crash/crash.hpp"
#include "record.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <string>

namespace oe::crash {
namespace {

HANDLE g_crashed = nullptr, g_done = nullptr;
DWORD g_squasher = 0;
constexpr DWORD kCppException = 0xE06D7363;

// The message of a thrown std::exception, from the type information the compiler puts beside a throw
// (x64: offsets from the module's start). Null when it is something else.
const char* exception_text(const EXCEPTION_RECORD& e) {
#ifdef _M_X64
    if (e.ExceptionCode != kCppException || e.NumberParameters < 4 || !e.ExceptionInformation[1] ||
        !e.ExceptionInformation[2]) {
        return nullptr;
    }
    const auto base = e.ExceptionInformation[3];
    const auto* throw_info = reinterpret_cast<const std::int32_t*>(e.ExceptionInformation[2]);
    const auto* types = reinterpret_cast<const std::int32_t*>(base + throw_info[3]);
    for (int i = 1; i <= types[0] && i < 32; ++i) {
        const auto* type = reinterpret_cast<const std::int32_t*>(base + types[i]); // CatchableType
        const auto* name = reinterpret_cast<const char*>(base + type[1] + 2 * sizeof(void*));
        if (std::strcmp(name, ".?AVexception@std@@") == 0) {
            const auto object = e.ExceptionInformation[1] + static_cast<ULONG_PTR>(type[2]);
            return reinterpret_cast<const std::exception*>(object)->what();
        }
    }
#else
    (void)e;
#endif
    return nullptr;
}

void describe(const EXCEPTION_RECORD& e) {
    Record& r = *g_record;
    Reason reason = Reason::Unknown;
    switch (e.ExceptionCode) {
    case EXCEPTION_ACCESS_VIOLATION:
    case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_DATATYPE_MISALIGNMENT:
        reason = Reason::Memory;
        std::snprintf(r.detail, sizeof r.detail, "Exception %08lX, %s %p", e.ExceptionCode,
                      e.NumberParameters < 2             ? "at"
                      : e.ExceptionInformation[0] == 1 ? "writing"
                      : e.ExceptionInformation[0] == 8 ? "running"
                                                       : "reading",
                      reinterpret_cast<void*>(e.NumberParameters < 2 ? 0 : e.ExceptionInformation[1]));
        break;
    case EXCEPTION_STACK_OVERFLOW:
        reason = Reason::Stack;
        break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO:
    case EXCEPTION_INT_OVERFLOW:
    case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        reason = Reason::Arithmetic;
        break;
    case EXCEPTION_ILLEGAL_INSTRUCTION:
    case EXCEPTION_PRIV_INSTRUCTION:
        reason = Reason::Instruction;
        break;
    case kCppException: {
        reason = Reason::Exception;
        const char* text = nullptr;
        __try {
            text = exception_text(e);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        std::snprintf(r.detail, sizeof r.detail, "Unhandled exception: %s",
                      text ? text : "an exception of unknown type");
        break;
    }
    default:
        break;
    }
    if (!r.detail[0]) {
        std::snprintf(r.detail, sizeof r.detail, "Exception %08lX", e.ExceptionCode);
    }
    r.reason = static_cast<std::uint32_t>(reason);
}

void script_stack() {
    __try {
        if (g_script_stack) {
            g_script_stack(g_record->script, sizeof g_record->script);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void report(EXCEPTION_POINTERS* pointers) {
    static std::atomic_flag taken = ATOMIC_FLAG_INIT;
    if (taken.test_and_set()) {
        Sleep(INFINITE); // another thread is reporting and will end the process
    }
    Record& r = *g_record;
    r.crashed_at = std::time(nullptr);
    r.thread = GetCurrentThreadId();
    r.exception = reinterpret_cast<std::uint64_t>(pointers);
    if (r.reason == 0) { // else abort() said it
        describe(*pointers->ExceptionRecord);
    }
    r.state.store(static_cast<std::uint32_t>(State::Crashed));
    script_stack();
    if (g_squasher && g_crashed && g_done) {
        AllowSetForegroundWindow(g_squasher);
        SetEvent(g_crashed);
        WaitForSingleObject(g_done, 20000);
    }
}

LONG WINAPI on_exception(EXCEPTION_POINTERS* pointers) {
    report(pointers);
    TerminateProcess(GetCurrentProcess(), pointers->ExceptionRecord->ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

// An exception nobody caught on a thread of std::thread ends in abort(), not in on_exception().
// set_terminate() holds for one thread only here, so abort() asks what is being thrown.
void describe_abort() {
    Record& r = *g_record;
    put(r.detail, "abort()");
    r.reason = static_cast<std::uint32_t>(Reason::Abort);
    try {
        if (const auto thrown = std::current_exception()) {
            r.reason = static_cast<std::uint32_t>(Reason::Exception);
            put(r.detail, "Unhandled exception: an exception of unknown type");
            std::rethrow_exception(thrown);
        }
    } catch (const std::exception& e) {
        std::snprintf(r.detail, sizeof r.detail, "Unhandled exception: %s", e.what());
    } catch (...) {
    }
}

// abort(), and with it std::terminate, failed assertions and calls of pure virtual functions.
void on_abort(int) {
    describe_abort();
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = STATUS_FATAL_APP_EXIT;
    record.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
    EXCEPTION_POINTERS pointers{&record, &context};
    report(&pointers);
    TerminateProcess(GetCurrentProcess(), 3);
}

} // namespace

Record* map_record(const std::filesystem::path& file, bool create) {
    const HANDLE f = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 create ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    LARGE_INTEGER size{};
    void* memory = nullptr;
    if (create || (GetFileSizeEx(f, &size) && size.QuadPart == static_cast<LONGLONG>(sizeof(Record)))) {
        if (const HANDLE mapping =
                CreateFileMappingW(f, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(sizeof(Record)), nullptr)) {
            memory = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Record));
            CloseHandle(mapping);
        }
    }
    CloseHandle(f);
    if (!memory) {
        return nullptr;
    }
    auto* r = static_cast<Record*>(memory);
    if (create) {
        r->magic = kRecordMagic;
        r->version = kRecordVersion;
    } else if (r->magic != kRecordMagic || r->version != kRecordVersion) {
        UnmapViewOfFile(memory);
        return nullptr;
    }
    return r;
}

void unmap_record(Record* record) {
    UnmapViewOfFile(record);
}

bool process_alive(std::uint64_t pid) {
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (!process) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    const bool alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return alive;
}

std::uint64_t process_id() {
    return GetCurrentProcessId();
}

std::filesystem::path program_path() {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path;
}

void install_handlers() {
    const std::wstring name = L"Local\\OpenEmery-crash-" + std::to_wstring(GetCurrentProcessId());
    g_crashed = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
    g_done = CreateEventW(nullptr, TRUE, FALSE, (name + L"-done").c_str());
    SetUnhandledExceptionFilter(on_exception);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, on_abort);
}

void prepare_thread() {
    ULONG bytes = 64 * 1024;
    SetThreadStackGuarantee(&bytes);
}

bool start_squasher(const std::filesystem::path& squasher, const std::filesystem::path& record, bool watch) {
    std::wstring line = L"\"" + squasher.wstring() + (watch ? L"\" --watch \"" : L"\" --open \"") +
                        record.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(squasher.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr,
                        nullptr, &startup, &process)) {
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (watch) {
        g_squasher = process.dwProcessId;
    }
    return true;
}

} // namespace oe::crash
