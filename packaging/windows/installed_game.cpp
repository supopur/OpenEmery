#include "installed_game.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace oe::windows {

std::filesystem::path installed_game() {
    constexpr auto key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\OpenEmery";
    wchar_t folder[1024]{};
    DWORD size = sizeof(folder);
    const auto result =
        RegGetValueW(HKEY_CURRENT_USER, key, L"GameDirectory", RRF_RT_REG_SZ, nullptr, folder, &size);
    if (result != ERROR_SUCCESS || !folder[0])
        return {};
    std::error_code ec;
    std::filesystem::path data(folder);
    if (std::filesystem::is_directory(data / "Data", ec))
        data /= "Data";
    if (!std::filesystem::is_regular_file(data / "UI/Game/MainMenu/mainmenu.xml", ec))
        return {};
    return data;
}

} // namespace oe::windows
