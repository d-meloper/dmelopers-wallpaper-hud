#pragma once

#include "maintenance_gate.hpp"

#include <shlobj.h>

#include <algorithm>
#include <array>
#include <memory>
#include <string_view>

namespace hud::setup {

inline bool equalSetupText(std::wstring_view left, std::wstring_view right) {
    return left.size() == right.size() &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                             static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

inline std::filesystem::path setupKnownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw{};
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> value(raw, CoTaskMemFree);
    return SUCCEEDED(result) && value ? std::filesystem::path(value.get()) : std::filesystem::path{};
}

inline std::filesystem::path longSetupPath(const std::filesystem::path& path) {
    if (path.empty()) return {};
    const auto needed = GetLongPathNameW(path.c_str(), nullptr, 0);
    if (!needed || needed > 32768) return {};
    std::wstring text(needed, L'\0');
    const auto size = GetLongPathNameW(path.c_str(), text.data(), needed);
    if (!size || size >= needed) return {};
    text.resize(size);
    return std::filesystem::path(text);
}

inline bool IsPlainAbsolute(const std::filesystem::path& path) {
    const auto& value = path.native();
    if (value.size() <= 3 || value.size() > 32760 || value[1] != L':' ||
        value[2] != L'\\' || !((value[0] >= L'A' && value[0] <= L'Z') ||
        (value[0] >= L'a' && value[0] <= L'z')) ||
        value.find_first_of(L":/<>\"|?*", 3) != std::wstring::npos ||
        path.lexically_normal().native() != value || !path.has_filename()) return false;
    for (const auto& component : path.relative_path()) {
        if (component.empty() || component.native().back() == L'.' ||
            component.native().back() == L' ' ||
            std::any_of(component.native().begin(), component.native().end(),
                [](wchar_t ch) { return ch < L' '; })) return false;
    }
    return true;
}

inline std::filesystem::path canonicalSetupSourcePath(std::wstring_view source) {
    // The updater supplies an extended DOS path to CreateProcessW. MSVC's
    // filesystem decomposes this namespace prefix separately from the drive.
    // Keep the logical path in the ordinary drive form used by both verifiers.
    constexpr std::wstring_view extended = L"\\\\?\\";
    if (source.starts_with(extended)) source.remove_prefix(extended.size());
    const std::filesystem::path logical(source);
    if (!IsPlainAbsolute(logical)) return {};
    const auto expanded = longSetupPath(extendedSetupPath(logical));
    auto text = std::wstring_view(expanded.native());
    if (text.starts_with(extended)) text.remove_prefix(extended.size());
    const std::filesystem::path canonical(text);
    return IsPlainAbsolute(canonical) ? canonical : std::filesystem::path{};
}

inline bool withinSetupDirectory(const std::filesystem::path& path, const std::filesystem::path& parent) {
    if (parent.empty()) return false;
    auto entry = path.begin();
    for (const auto& part : parent) {
        if (entry == path.end() || !equalSetupText(entry->native(), part.native())) return false;
        ++entry;
    }
    return true;
}

inline bool safeInstallLocation(const std::filesystem::path& path, const std::filesystem::path& localState) {
    const auto& text = path.native();
    if (text.size() < 4 || text.size() > 200 || text[1] != L':' || text[2] != L'\\' ||
        !path.is_absolute() || path != path.lexically_normal() || path.filename().empty() ||
        GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED) return false;
    wchar_t volume[MAX_PATH]{};
    if (!GetVolumePathNameW(path.root_path().c_str(), volume, MAX_PATH) ||
        !equalSetupText(path.root_path().native(), volume)) return false;
    const auto drive = extendedSetupPath(path.root_path());
    const SetupHandle driveHandle(CreateFileW(drive.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    wchar_t finalDrive[MAX_PATH]{};
    const auto driveLength = driveHandle ? GetFinalPathNameByHandleW(driveHandle.get(), finalDrive, MAX_PATH, FILE_NAME_NORMALIZED) : 0;
    if (!driveLength || driveLength >= MAX_PATH || !equalSetupText(drive, finalDrive)) return false;
    auto existing = path.root_path();
    bool missing = false;
    for (const auto& part : path.relative_path()) {
        const auto& name = part.native();
        if (name.empty() || name.back() == L'.' || name.back() == L' ' ||
            name.find_first_of(L"<>:\"/|?*") != std::wstring::npos ||
            name.find_first_of(std::wstring_view(L"\x01\x02\x03\x04\x05\x06\x07\x08\t\n\x0b\x0c\r\x0e\x0f"
                                                  L"\x10\x11\x12\x13\x14\x15\x16\x17\x18\x19\x1a\x1b\x1c\x1d\x1e\x1f")) != std::wstring::npos)
            return false;
        const auto stem = std::wstring_view(name).substr(0, name.find(L'.'));
        for (const auto device : {L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"})
            if (equalSetupText(stem, device)) return false;
        if (stem.size() == 4 && (equalSetupText(stem.substr(0, 3), L"COM") || equalSetupText(stem.substr(0, 3), L"LPT")) &&
            std::wstring_view(L"123456789¹²³").find(stem.back()) != std::wstring_view::npos) return false;
        existing /= part;
        if (missing) continue;
        const DWORD attrs = GetFileAttributesW(existing.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;
            missing = true;
            continue;
        }
        wchar_t longName[MAX_PATH]{};
        const auto length = GetLongPathNameW(existing.c_str(), longName, MAX_PATH);
        if (!(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !length || length >= MAX_PATH || !equalSetupText(existing.native(), longName)) return false;
    }
    for (const auto* folder : {&FOLDERID_Windows, &FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86,
                              &FOLDERID_ProgramData, &FOLDERID_SavedGames, &FOLDERID_Startup})
        if (withinSetupDirectory(path, setupKnownFolder(*folder))) return false;
    const auto local = setupKnownFolder(FOLDERID_LocalAppData);
    const auto profile = setupKnownFolder(FOLDERID_Profile);
    const auto profiles = setupKnownFolder(FOLDERID_UserProfiles);
    if (withinSetupDirectory(path, profiles) && !withinSetupDirectory(path, profile)) return false;
    return !local.empty() && !profile.empty() &&
        !withinSetupDirectory(path, path.root_path() / L"$Recycle.Bin") &&
        !withinSetupDirectory(path, path.root_path() / L"System Volume Information") &&
        !withinSetupDirectory(path, local / L"Package Cache") &&
        !withinSetupDirectory(path, local / L"DMeloper") &&
        !withinSetupDirectory(path, localState) &&
        !withinSetupDirectory(localState, path) &&
        !withinSetupDirectory(local, path) &&
        !withinSetupDirectory(profile, path);
}

} // namespace hud::setup
