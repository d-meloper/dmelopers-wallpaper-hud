#pragma once

#include "maintenance_gate.hpp"

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

namespace hud::support_log {

enum class Operation { AppUpdate, PresetApply };

struct FailureDetails {
    std::string_view appVersion;
    std::string_view targetVersion;
    std::string_view stage;
    std::optional<std::uint32_t> nativeCode;
};

inline bool stableField(std::string_view value, std::size_t limit) {
    return value.size() <= limit && value.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == std::string_view::npos;
}

// Each operation retains one bounded, local failure record. Callers provide
// only stable fields and never pass a path, resource name, or error message.
inline bool recordFailure(const std::filesystem::path& folder, Operation operation,
    std::string_view code, FailureDetails details = {}) noexcept try {
    if (code.empty() || !stableField(code, 80) || !stableField(details.appVersion, 24) ||
        !stableField(details.targetVersion, 24) || !stableField(details.stage, 40)) return false;
    const auto directories = setup::holdSetupDirectories(folder, true);
    if (directories.empty()) return false;
    const auto name = operation == Operation::AppUpdate ? L"app-update.log" : L"preset-apply.log";
    const auto destination = setup::extendedSetupPath(folder / name);
    setup::SetupHandle previous(CreateFileW(destination.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!previous && GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    BY_HANDLE_FILE_INFORMATION identity{};
    if (previous && (!setup::plainSetupHandle(previous, false) ||
        !GetFileInformationByHandle(previous.get(), &identity) || identity.nNumberOfLinks != 1)) return false;

    SYSTEMTIME time{};
    GetSystemTime(&time);
    char timestamp[32]{};
    const auto length = std::snprintf(timestamp, sizeof(timestamp), "%04u-%02u-%02uT%02u:%02u:%02uZ",
        static_cast<unsigned>(time.wYear), static_cast<unsigned>(time.wMonth), static_cast<unsigned>(time.wDay),
        static_cast<unsigned>(time.wHour), static_cast<unsigned>(time.wMinute), static_cast<unsigned>(time.wSecond));
    if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(timestamp)) return false;
    std::string text = "timestamp=";
    text += timestamp;
    text += "\nresult=";
    text += code;
    const auto append = [&](std::string_view key, std::string_view value) {
        if (value.empty()) return;
        text += '\n';
        text += key;
        text += '=';
        text += value;
    };
    append("appVersion", details.appVersion);
    append("targetVersion", details.targetVersion);
    append("stage", details.stage);
    if (details.nativeCode) append("nativeCode", std::to_string(*details.nativeCode));
    text += '\n';

    const auto temporary = setup::extendedSetupPath(folder / (std::wstring(name) + L'.' +
        std::to_wstring(GetCurrentProcessId()) + L'.' + std::to_wstring(GetTickCount64()) + L".tmp"));
    setup::SetupHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) return false;
    const auto size = static_cast<DWORD>(text.size());
    DWORD written{};
    const bool saved = WriteFile(file.get(), text.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file.get());
    file.reset();
    previous.reset();
    if (saved && MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary.c_str());
    return false;
} catch (...) { return false; }

} // namespace hud::support_log
