#include "hud_uninstall.hpp"

#include <shellapi.h>
#include <vector>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count = 0;
    auto arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!arguments || count != 1) {
        if (arguments) LocalFree(arguments);
        return ERROR_INVALID_PARAMETER;
    }
    LocalFree(arguments);

    DWORD error = ERROR_INVALID_DATA;
    try {
        std::vector<wchar_t> file(32768);
        const DWORD size = GetModuleFileNameW(nullptr, file.data(), static_cast<DWORD>(file.size()));
        if (size && size < file.size()) {
            error = hud::setup::LaunchInstalledUninstaller(
                std::filesystem::path(std::wstring(file.data(), size)));
        }
    } catch (...) {
        error = ERROR_INVALID_DATA;
    }
    if (error == ERROR_SUCCESS) return 0;

    const bool korean = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
    const auto message = std::wstring(korean ?
        L"설치된 DMeloper's Wallpaper HUD 제거 프로그램을 열지 못했습니다. Windows 설정의 설치된 앱에서 제거해 주세요.\r\n\r\n오류 코드: " :
        L"Could not open the installed DMeloper's Wallpaper HUD uninstaller. Try uninstalling through Windows Settings > Installed apps.\r\n\r\nError code: ") +
        std::to_wstring(error);
    MessageBoxW(nullptr, message.c_str(),
        korean ? L"DMeloper's Wallpaper HUD 제거" : L"Uninstall DMeloper's Wallpaper HUD",
        MB_ICONERROR | MB_OK | MB_SETFOREGROUND);
    return static_cast<int>(error);
}
