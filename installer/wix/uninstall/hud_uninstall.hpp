#pragma once

#include <windows.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "../../../src/native/user_profile_paths.hpp"

namespace hud::setup {

class InstalledRemoval;
using InstalledProfileResolver = std::optional<InstalledUserProfilePaths>(*)();
using MaintenanceGateHeld = std::function<bool()>;

enum class PurgeStatus {
    Preserved,
    Removed,
    Rejected,
    Incomplete,
};

struct InstalledApplication {
    std::filesystem::path root;
    std::wstring productCode;
    std::wstring packageCode;
    std::wstring version;
};

enum class InstalledExecutable { Required, AllowMissing };

std::optional<InstalledApplication> InspectInstalledApplication(InstalledExecutable executable = InstalledExecutable::Required);
std::optional<InstalledRemoval> CaptureInstalledRemoval();
std::optional<InstalledUserProfilePaths> ResolveInstalledSetupProfile();

// Invoke in the BA only after a successful, explicitly confirmed
// interactive uninstall. The caller holds the maintenance gate throughout.
PurgeStatus PurgeRemovedInstalledProfile(
    const InstalledRemoval& installed, bool interactiveConsent,
    InstalledProfileResolver resolve, MaintenanceGateHeld gateHeld);
bool RemoveInstalledStartupShortcut(const InstalledRemoval& installed, MaintenanceGateHeld gateHeld);
bool HasInstalledStartupShortcut(const InstalledApplication& expected);
bool RestoreRelocatedStartupShortcut(const std::filesystem::path& newRoot);

DWORD RememberInstalledUninstaller(std::wstring_view bundleCode,
    const std::filesystem::path& originalBundle);
DWORD LaunchInstalledUninstaller(const std::filesystem::path& ownExecutable);
DWORD StartInstalledUninstallerForReplacement(const InstalledApplication& expected, HANDLE* process);
std::wstring HashSetupFile(HANDLE file);

class InstalledRemoval {
    friend std::optional<InstalledRemoval> CaptureInstalledRemoval();
    friend PurgeStatus PurgeRemovedInstalledProfile(
        const InstalledRemoval&, bool, InstalledProfileResolver, MaintenanceGateHeld);
    friend bool RemoveInstalledStartupShortcut(const InstalledRemoval&, MaintenanceGateHeld);

    InstalledRemoval() = default;
    std::wstring sid_;
    std::wstring product_;
    std::filesystem::path root_;
};

} // namespace hud::setup
