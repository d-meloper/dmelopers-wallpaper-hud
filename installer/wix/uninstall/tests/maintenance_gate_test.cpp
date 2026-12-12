#include "../../install_location.hpp"
#include "../../../../src/native/domains/settings/support_log.hpp"

#include <array>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>

namespace {
constexpr DWORD acquired = 0;
constexpr DWORD blocked = 10;
constexpr DWORD failed = 20;

DWORD childGateResult(const std::filesystem::path& root) {
    std::array<wchar_t, 32768> image{};
    const auto length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (!length || length == image.size()) return failed;
    auto command = L"\"" + std::wstring(image.data(), length) + L"\" --check-gate \"" + root.native() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(image.data(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process))
        return failed;
    const hud::setup::SetupHandle thread(process.hThread);
    const hud::setup::SetupHandle child(process.hProcess);
    DWORD result{};
    if (WaitForSingleObject(child.get(), 5000) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(), &result))
        return failed;
    return result;
}

bool sourcePathCheck(const std::filesystem::path& fixture) {
    using namespace hud::setup;
    auto parent = fixture / L"\uD55C\uAE00 \U0001F9EA setup";
    while (parent.native().size() < MAX_PATH) parent /= L"extended source path fixture";
    const auto directories = holdSetupDirectories(parent, true);
    if (directories.empty()) return false;
    const auto file = parent / L"setup.exe";
    const auto extended = extendedSetupPath(file);
    SetupHandle created(CreateFileW(extended.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!created) return false;
    created.reset();
    const auto plain = canonicalSetupSourcePath(file.native());
    const auto fromUpdater = canonicalSetupSourcePath(extended);
    if (plain.empty() || fromUpdater != plain || !IsPlainAbsolute(fromUpdater) ||
        holdSetupDirectories(fromUpdater.parent_path(), false).size() != directories.size()) return false;
    const SetupHandle verified(CreateFileW(extendedSetupPath(fromUpdater).c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!plainSetupHandle(verified, false)) return false;
    for (const auto input : {L"\\\\?\\UNC\\server\\share\\setup.exe", L"\\\\.\\C:\\Windows\\setup.exe",
        L"\\\\?\\GLOBALROOT\\Device\\setup.exe", L"C:setup.exe", L"\\\\?\\C:\\one\\..\\setup.exe",
        L"\\\\?\\C:\\path\\setup.exe:stream"}) {
        if (!canonicalSetupSourcePath(input).empty()) return false;
    }
    return true;
}

bool supportLogCheck(const std::filesystem::path& fixture) {
    using namespace hud::support_log;
    const auto folder = fixture / L"release" / L"logs";
    if (!recordFailure(folder, Operation::AppUpdate, "APP_UPDATE_HANDOFF_FAILED",
            {"1.0.0", "1.0.2", "setupExited", 1620}) ||
        !recordFailure(folder, Operation::AppUpdate, "APP_UPDATE_STAGING_FAILED",
            {"1.0.0", "1.0.2", "downloading", 5}) ||
        recordFailure(folder, Operation::AppUpdate, "APP_UPDATE_HANDOFF_FAILED\nprivate") ||
        !recordFailure(folder, Operation::PresetApply, "PRESET_PLAN_INVALID")) return false;
    std::ifstream update(folder / L"app-update.log");
    const std::string text{std::istreambuf_iterator<char>(update), {}};
    return text.size() <= 256 && text.find("result=APP_UPDATE_STAGING_FAILED\n") != std::string::npos &&
        text.find("nativeCode=5\n") != std::string::npos && text.find("APP_UPDATE_HANDOFF_FAILED") == std::string::npos &&
        std::filesystem::is_regular_file(folder / L"preset-apply.log") &&
        !std::filesystem::exists(fixture / L"test" / L"logs");
}
}

int wmain(int argc, wchar_t** argv) {
    using hud::setup::acquireMaintenanceGate;
    if (argc == 3 && std::wstring_view(argv[1]) == L"--check-gate")
        return acquireMaintenanceGate(argv[2]) ? acquired : blocked;
    if (argc != 2) return failed;

    const auto fixture = std::filesystem::absolute(argv[1]).lexically_normal();
    const auto official = fixture / L"release";
    const auto test = fixture / L"test";
    auto app = acquireMaintenanceGate(official);
    if (!app || childGateResult(official) != blocked || childGateResult(test) != acquired) return failed;
    app.reset();
    if (childGateResult(official) != acquired) return failed;

    auto installer = acquireMaintenanceGate(test);
    if (!installer || childGateResult(official) != acquired || childGateResult(test) != blocked) return failed;
    installer.reset();
    if (childGateResult(test) != acquired) return failed;
    if (!sourcePathCheck(fixture) || !supportLogCheck(fixture)) return failed;

    std::wcout << L"App/installer gate, extended source paths, and channel-owned support logs passed.\n";
    return acquired;
}
