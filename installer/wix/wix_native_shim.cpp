// Forward the WiX native CLI without redirecting its process streams.
#include <windows.h>

#include <array>
#include <cstdlib>
#include <cwchar>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

// Preserve each argument through the receiving Windows command-line parser.
std::wstring quote(std::wstring_view input) {
    std::wstring result(1, L'"');
    size_t backslashes = 0;
    for (wchar_t character : input) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        result.append(character == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        result.push_back(character);
        backslashes = 0;
    }
    result.append(backslashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

std::wstring absoluteSetting(const wchar_t* name) {
    size_t length{};
    if (_wgetenv_s(&length, nullptr, 0, name) || length < 2 || length > 32768) return {};
    std::wstring path(length, L'\0');
    if (_wgetenv_s(&length, path.data(), path.size(), name)) return {};
    path.resize(length - 1);
    if (!std::filesystem::path(path).is_absolute()) {
        std::fwprintf(stderr, L"Missing absolute WiX bridge setting: %ls\n", name);
        return {};
    }
    return path;
}

std::wstring windowsDirectory(UINT (WINAPI* getDirectory)(LPWSTR, UINT)) {
    std::wstring directory(32768, L'\0');
    const auto length = getDirectory(directory.data(), static_cast<UINT>(directory.size()));
    if (length == 0 || length >= directory.size()) return {};
    directory.resize(length);
    if (!std::filesystem::path(directory).is_absolute()) return {};
    return directory;
}

int launchFailure(const wchar_t* operation) {
    std::fwprintf(stderr, L"WiX cabinet adapter could not %ls (Windows error %lu).\n", operation, GetLastError());
    return 1;
}

struct ProcessHandles {
    std::array<HANDLE, 3> streams{};
    PROCESS_INFORMATION child{};

    ~ProcessHandles() {
        for (HANDLE stream : streams) if (stream) CloseHandle(stream);
        if (child.hThread) CloseHandle(child.hThread);
        if (child.hProcess) CloseHandle(child.hProcess);
    }
};

struct StartupAttributes {
    std::vector<unsigned char> storage;
    LPPROC_THREAD_ATTRIBUTE_LIST list{};

    bool prepare() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!size) return false;
        storage.resize(size);
        auto* candidate = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(candidate, 1, 0, &size)) return false;
        list = candidate;
        return true;
    }

    ~StartupAttributes() {
        if (list) DeleteProcThreadAttributeList(list);
    }
};

int spawn(const std::wstring& executable, const std::vector<std::wstring>& arguments,
          const std::vector<std::wstring>& environment) {
    std::wstring command = arguments.front();
    for (size_t i = 1; i < arguments.size(); ++i) {
        command += L' ';
        command += arguments[i];
    }
    std::wstring block;
    for (const auto& variable : environment) {
        block += variable;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');

    ProcessHandles handles;
    const DWORD streams[] = {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE};
    HANDLE current = GetCurrentProcess();
    for (size_t i = 0; i < handles.streams.size(); ++i) {
        if (!DuplicateHandle(current, GetStdHandle(streams[i]), current, &handles.streams[i], 0, TRUE, DUPLICATE_SAME_ACCESS)) {
            return launchFailure(L"open the WiX pipe");
        }
    }

    StartupAttributes attributes;
    if (!attributes.prepare() || !UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            handles.streams.data(), handles.streams.size() * sizeof(HANDLE), nullptr, nullptr)) {
        return launchFailure(L"prepare the allowed handles");
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = handles.streams[0];
    startup.StartupInfo.hStdOutput = handles.streams[1];
    startup.StartupInfo.hStdError = handles.streams[2];
    startup.lpAttributeList = attributes.list;
    constexpr DWORD flags = EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW;
    if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE, flags, block.data(), nullptr,
                        &startup.StartupInfo, &handles.child)) {
        return launchFailure(L"start the selected tool");
    }
    DWORD status = 1;
    if (WaitForSingleObject(handles.child.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(handles.child.hProcess, &status)) {
        return launchFailure(L"read the tool exit status");
    }
    return static_cast<int>(status);
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    try {
        const bool smartcab = argc >= 2 && std::wstring_view(argv[1]) == L"smartcab";
        const auto executable = absoluteSetting(smartcab ? L"HUD_WIX_PYTHON" : L"HUD_WIX_NATIVE");
        if (executable.empty()) return 1;
        const auto windows = windowsDirectory(GetSystemWindowsDirectoryW);
        const auto system = windowsDirectory(GetSystemDirectoryW);
        if (windows.empty() || system.empty()) return 1;
        std::vector<std::wstring> environment;
        std::vector<std::wstring> arguments{quote(executable)};
        if (smartcab) {
            const auto bridge = absoluteSetting(L"HUD_WIX_BRIDGE");
            const auto makecab = absoluteSetting(L"HUD_WIX_MAKECAB");
            if (bridge.empty() || makecab.empty()) return 1;
            environment.emplace_back(L"HUD_WIX_MAKECAB=" + makecab);
            arguments.emplace_back(L"-I");
            arguments.emplace_back(L"-S");
            arguments.emplace_back(L"-B");
            arguments.push_back(quote(bridge));
        }
        environment.emplace_back(L"PATH=" + system);
        environment.emplace_back(L"SystemDrive=" + std::filesystem::path(windows).root_name().wstring());
        environment.emplace_back(L"SystemRoot=" + windows);
        environment.emplace_back(L"TEMP=.");
        environment.emplace_back(L"TMP=.");
        environment.emplace_back(L"WINDIR=" + windows);
        for (int i = 1; i < argc; ++i) arguments.push_back(quote(argv[i]));
        return spawn(executable, arguments, environment);
    } catch (...) {
        std::fwprintf(stderr, L"Could not prepare the selected WiX bridge process.\n");
    }
    return 1;
}
