#include "oe/crash/report.hpp"
#include "record.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// After windows.h.
#include <dbghelp.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <memory>

namespace oe::crash {
namespace {

std::string utf8(const wchar_t* text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? static_cast<std::size_t>(n) : 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
    out.pop_back();
    return out;
}

// The crashed thread's stack, read from outside. The process waits meanwhile.
void walk(HANDLE process, Record& r) {
    EXCEPTION_POINTERS pointers{};
    auto context = std::make_unique<CONTEXT>();
    if (!ReadProcessMemory(process, reinterpret_cast<void*>(r.exception), &pointers, sizeof pointers, nullptr) ||
        !ReadProcessMemory(process, pointers.ContextRecord, context.get(), sizeof(CONTEXT), nullptr)) {
        return;
    }
    const HANDLE thread = OpenThread(THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, r.thread);
    if (!thread) {
        return;
    }
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS);
    SymInitialize(process, nullptr, TRUE);
    STACKFRAME64 frame{};
    frame.AddrPC = {context->Rip, 0, AddrModeFlat};
    frame.AddrStack = {context->Rsp, 0, AddrModeFlat};
    frame.AddrFrame = {context->Rbp, 0, AddrModeFlat};
    while (r.frame_count < kFrames &&
           StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, context.get(), nullptr,
                       SymFunctionTableAccess64, SymGetModuleBase64, nullptr) &&
           frame.AddrPC.Offset != 0) {
        const auto i = r.frame_count++;
        const DWORD64 address = frame.AddrPC.Offset;
        r.addresses[i] = address;
        alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 256] = {};
        auto* symbol = reinterpret_cast<SYMBOL_INFO*>(room);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 256;
        // First: it loads the module's symbols, and only then is their type known.
        const bool named = SymFromAddr(process, address, nullptr, symbol) != FALSE;
        IMAGEHLP_MODULE64 module{};
        module.SizeOfStruct = sizeof module;
        if (!SymGetModuleInfo64(process, address, &module)) {
            continue;
        }
        const std::string_view path = get(module.ImageName);
        put(r.frames[i].module, path.substr(path.find_last_of("\\/") + 1));
        r.frames[i].offset = address - module.BaseOfImage;
        // Without its symbols, the nearest exported name would point to the wrong function.
        if (named && module.SymType == SymPdb) {
            put(r.frames[i].symbol, symbol->Name);
        }
    }
    SymCleanup(process);
    CloseHandle(thread);
}

// For whoever has the problem at hand; it stays on this computer.
void dump(HANDLE process, const Record& r, const std::filesystem::path& file) {
    const HANDLE f = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return;
    }
    MINIDUMP_EXCEPTION_INFORMATION about{r.thread, reinterpret_cast<EXCEPTION_POINTERS*>(r.exception), TRUE};
    const auto kind = static_cast<MINIDUMP_TYPE>(MiniDumpNormal | MiniDumpWithThreadInfo |
                                                 MiniDumpWithIndirectlyReferencedMemory);
    MiniDumpWriteDump(process, static_cast<DWORD>(r.pid), f, kind, &about, nullptr, nullptr);
    CloseHandle(f);
}

} // namespace

bool wait_for_crash(const std::filesystem::path& file) {
    Record* r = map_record(file, false);
    if (!r) {
        return false;
    }
    const auto pid = static_cast<DWORD>(r->pid);
    const HANDLE process = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    const std::wstring name = L"Local\\OpenEmery-crash-" + std::to_wstring(pid);
    const HANDLE crashed = OpenEventW(SYNCHRONIZE, FALSE, name.c_str());
    const HANDLE done = OpenEventW(EVENT_MODIFY_STATE, FALSE, (name + L"-done").c_str());
    if (process && crashed && done) {
        const HANDLE either[] = {crashed, process};
        if (WaitForMultipleObjects(2, either, FALSE, INFINITE) == WAIT_OBJECT_0) {
            walk(process, *r);
            std::filesystem::path to = file;
            dump(process, *r, to.replace_extension(".dmp"));
            SetEvent(done);
            WaitForSingleObject(process, 5000);
        } else if (DWORD code = 0; GetExitCodeProcess(process, &code) && (code & 0xF0000000u) == 0xC0000000u &&
                                   code != STATUS_CONTROL_C_EXIT) {
            // It was ended before its handler could run, as the system does when it finds a stack or a
            // heap overwritten.
            r->crashed_at = std::time(nullptr);
            r->reason = static_cast<std::uint32_t>(Reason::Memory);
            std::snprintf(r->detail, sizeof r->detail, "Ended by Windows with code %08lX", code);
            r->state.store(static_cast<std::uint32_t>(State::Crashed));
        }
    }
    for (const HANDLE h : {process, crashed, done}) {
        if (h) {
            CloseHandle(h);
        }
    }
    const bool result = r->state.load() == static_cast<std::uint32_t>(State::Crashed);
    unmap_record(r);
    return result;
}

void add_system_facts(Report& report) {
    OSVERSIONINFOW version{};
    version.dwOSVersionInfoSize = sizeof version;
    using GetVersion = LONG(WINAPI*)(OSVERSIONINFOW*);
    if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (const auto get_version = reinterpret_cast<GetVersion>(
                reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")))) {
            get_version(&version);
        }
    }
    report.facts.emplace_back("System", std::string(version.dwBuildNumber >= 22000 ? "Windows 11" : "Windows 10") +
                                            ", build " + std::to_string(version.dwBuildNumber) + ", x86_64");
    wchar_t cpu[256] = {};
    DWORD size = sizeof cpu;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                 RRF_RT_REG_SZ, nullptr, cpu, &size);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    std::string processor = utf8(cpu);
    processor.erase(processor.find_last_not_of(' ') + 1); // AMD fills the name up with spaces
    report.facts.emplace_back("Processor", processor + ", " + std::to_string(info.dwNumberOfProcessors) + " threads");
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    report.facts.emplace_back("Memory", std::to_string((memory.ullTotalPhys + (1ull << 29)) >> 30) + " GB, " +
                                            std::to_string(memory.ullAvailPhys >> 30) + " GB free after the crash");
}

Private private_names() {
    Private p;
    const auto variable = [](const wchar_t* name) {
        const wchar_t* value = _wgetenv(name);
        return value ? utf8(value) : std::string();
    };
    p.home = variable(L"USERPROFILE");
    p.user = variable(L"USERNAME");
    p.computer = variable(L"COMPUTERNAME");
    return p;
}

} // namespace oe::crash
