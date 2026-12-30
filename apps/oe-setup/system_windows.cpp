#include "system.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>
#include <shlobj.h>

#include <array>

namespace oe::setup {
namespace {

namespace fs = std::filesystem;

const std::wstring kUninstall = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\";

std::wstring wide(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end())).wstring();
}

std::wstring value(HKEY root, const std::wstring& key, const wchar_t* name, DWORD view = 0) {
    std::array<wchar_t, 1024> text{};
    DWORD size = sizeof(text);
    const auto result = RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ | view, nullptr, text.data(), &size);
    return result == ERROR_SUCCESS ? std::wstring(text.data()) : std::wstring();
}

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR text = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &text))) {
        out = text;
    }
    CoTaskMemFree(text);
    return out;
}

class Process final : public Job {
  public:
    explicit Process(HANDLE handle) : handle_(handle) {}
    ~Process() override { CloseHandle(handle_); }
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    std::optional<int> exit_code() override {
        DWORD code = 1;
        if (WaitForSingleObject(handle_, 0) == WAIT_TIMEOUT) {
            return std::nullopt;
        }
        GetExitCodeProcess(handle_, &code);
        return static_cast<int>(code);
    }

  private:
    HANDLE handle_;
};

} // namespace

fs::path app_folder(const std::string& id) {
    const auto there = value(HKEY_CURRENT_USER, kUninstall + wide(id) + L"_is1", L"InstallLocation");
    return there.empty() ? known_folder(FOLDERID_LocalAppData) / L"Programs" / wide(id) : fs::path(there);
}

std::string installed_version(const std::string& id) {
    std::error_code ec;
    if (!fs::exists(app_folder(id) / L"oe-game.exe", ec)) {
        return {};
    }
    // The second key is the one of the NSIS installer, up to 0.1.4.
    for (const std::wstring& key : {kUninstall + wide(id) + L"_is1", kUninstall + wide(id)}) {
        const auto version = value(HKEY_CURRENT_USER, key, L"DisplayVersion");
        if (!version.empty()) {
            const auto utf8 = fs::path(version).u8string();
            return {utf8.begin(), utf8.end()};
        }
    }
    return {};
}

std::vector<fs::path> game_candidates(const std::string& id) {
    std::vector<fs::path> out;
    const auto add = [&](const std::wstring& folder) {
        if (!folder.empty()) {
            out.emplace_back(folder);
        }
    };
    add(value(HKEY_CURRENT_USER, L"Software\\" + wide(id), L"GameDirectory"));
    add(value(HKEY_CURRENT_USER, kUninstall + wide(id), L"GameDirectory"));
    // Every installed program: the one whose folder holds the game is it.
    struct Place {
        HKEY root;
        REGSAM access;
        DWORD view;
    };
    for (const Place& place : {Place{HKEY_CURRENT_USER, 0, 0},
                               Place{HKEY_LOCAL_MACHINE, KEY_WOW64_64KEY, RRF_SUBKEY_WOW6464KEY},
                               Place{HKEY_LOCAL_MACHINE, KEY_WOW64_32KEY, RRF_SUBKEY_WOW6432KEY}}) {
        HKEY list = nullptr;
        if (RegOpenKeyExW(place.root, kUninstall.c_str(), 0, KEY_READ | place.access, &list) != ERROR_SUCCESS) {
            continue;
        }
        std::array<wchar_t, 256> name{};
        for (DWORD i = 0;; ++i) {
            DWORD length = static_cast<DWORD>(name.size());
            const auto result = RegEnumKeyExW(list, i, name.data(), &length, nullptr, nullptr, nullptr, nullptr);
            if (result == ERROR_NO_MORE_ITEMS) {
                break;
            }
            if (result == ERROR_SUCCESS) {
                add(value(place.root, kUninstall + name.data(), L"InstallLocation", place.view));
            }
        }
        RegCloseKey(list);
    }
    const fs::path steam = value(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (!steam.empty()) {
        out.push_back(steam / L"steamapps/common/911 - First Responders");
        out.push_back(steam / L"steamapps/common/Emergency 4 Deluxe");
    }
    out.push_back(known_folder(FOLDERID_ProgramFilesX86) / L"sixteen tons entertainment/Emergency 4");
    out.push_back(known_folder(FOLDERID_Documents) / L"911 - First Responders");
    out.push_back(known_folder(FOLDERID_Documents) / L"Emergency 4");
    return out;
}

bool remember_game(const std::string& id, const fs::path& game) {
    const std::wstring key = L"Software\\" + wide(id), text = game.wstring();
    return RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"GameDirectory", REG_SZ, text.c_str(),
                           static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool in_use(const fs::path& folder) {
    for (const wchar_t* name : {L"oe-game.exe", L"oe-editor.exe", L"oe-online.exe", L"oe-bugsquasher.exe"}) {
        // Windows lets nobody write to a program that runs.
        const HANDLE file = CreateFileW((folder / name).c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, 0, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            CloseHandle(file);
        } else if (GetLastError() == ERROR_SHARING_VIOLATION) {
            return true;
        }
    }
    return false;
}

std::unique_ptr<Job> Job::start(const fs::path& program, const std::vector<std::string>& arguments) {
    // Setup reads its command line itself: a quote ends only at the next one, backslashes mean nothing.
    std::wstring line = L"\"" + program.wstring() + L"\"";
    for (const auto& a : arguments) {
        line += L" \"" + wide(a) + L"\"";
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup,
                        &process)) {
        return nullptr;
    }
    CloseHandle(process.hThread);
    return std::make_unique<Process>(process.hProcess);
}

} // namespace oe::setup
