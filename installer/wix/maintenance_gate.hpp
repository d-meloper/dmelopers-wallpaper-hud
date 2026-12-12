#pragma once

#include <windows.h>

#include <filesystem>
#include <utility>
#include <vector>

namespace hud::setup {

class SetupHandle {
public:
    SetupHandle() = default;
    explicit SetupHandle(HANDLE value) : value_(value == INVALID_HANDLE_VALUE ? nullptr : value) {}
    SetupHandle(const SetupHandle&) = delete;
    SetupHandle& operator=(const SetupHandle&) = delete;
    SetupHandle(SetupHandle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
    SetupHandle& operator=(SetupHandle&& other) noexcept {
        if (this != &other) {
            reset();
            value_ = std::exchange(other.value_, nullptr);
        }
        return *this;
    }
    ~SetupHandle() { reset(); }
    HANDLE get() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }
    void reset() noexcept { if (auto handle = std::exchange(value_, nullptr)) CloseHandle(handle); }

private:
    HANDLE value_{};
};

inline std::wstring extendedSetupPath(const std::filesystem::path& path) {
    const auto& value = path.native();
    if (value.starts_with(L"\\\\?\\")) return value;
    if (value.starts_with(L"\\\\.\\")) return {};
    if (value.starts_with(L"\\\\")) return L"\\\\?\\UNC\\" + value.substr(2);
    return L"\\\\?\\" + value;
}

inline bool plainSetupHandle(const SetupHandle& handle, bool directory) {
    FILE_ATTRIBUTE_TAG_INFO info{};
    return handle && GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &info, sizeof(info)) &&
           !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           ((info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory;
}

inline std::vector<SetupHandle> holdSetupDirectories(const std::filesystem::path& path, bool create) {
    std::vector<SetupHandle> directories;
    if (!path.is_absolute() || path != path.lexically_normal() || path.relative_path().empty()) return directories;
    auto current = path.root_path();
    for (const auto& component : path.relative_path()) {
        if (component.empty() || component == L"." || component == L".." || component.native().find(L':') != std::wstring::npos) return {};
        current /= component;
        const auto wide = extendedSetupPath(current);
        if (wide.empty()) return {};
        auto open = [&] {
            return SetupHandle(CreateFileW(wide.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        };
        auto handle = open();
        if (!handle && create && GetLastError() == ERROR_FILE_NOT_FOUND) {
            if (!CreateDirectoryW(wide.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return {};
            handle = open();
        }
        if (!plainSetupHandle(handle, true)) return {};
        directories.push_back(std::move(handle));
    }
    return directories;
}

class MaintenanceGate {
public:
    explicit operator bool() const noexcept { return static_cast<bool>(file_); }
    void reset() noexcept {
        file_.reset();
        directories_.clear();
    }

private:
    friend MaintenanceGate acquireMaintenanceGate(const std::filesystem::path& localRoot);
    std::vector<SetupHandle> directories_;
    SetupHandle file_;
};

// The installed USER startup and setup both retain this lease for the lifetime
// of their operation. The file persists so no delete-and-recreate can bypass it.
inline MaintenanceGate acquireMaintenanceGate(const std::filesystem::path& localRoot) {
    MaintenanceGate gate;
    gate.directories_ = holdSetupDirectories(localRoot, true);
    if (gate.directories_.empty()) return {};
    const auto path = extendedSetupPath(localRoot / L"app-install.lock");
    gate.file_ = SetupHandle(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!plainSetupHandle(gate.file_, false)) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(gate.file_.get(), &info) || info.nNumberOfLinks != 1) return {};
    return gate;
}

} // namespace hud::setup
