#include <windows.h>
#include <shellapi.h>
#include <filesystem>
#include <fstream>
#include <string>
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count{};
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return 1;
    int result = 1;
    if (count >= 3 && std::wstring(args[1]) == L"--capture") {
        std::ofstream file(std::filesystem::path(args[2]), std::ios::binary);
        for (int i = 3; i < count; ++i) {
            std::wstring line = std::wstring(args[i]) + L"\n";
            file.write(reinterpret_cast<const char*>(line.data()), line.size()*sizeof(wchar_t));
        }
        file.flush();
        result = file ? 0 : 1;
    }
    LocalFree(args);
    return result;
}
