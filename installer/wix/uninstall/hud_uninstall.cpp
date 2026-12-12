#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include "hud_uninstall.hpp"
#include "burn_cache_image.hpp"
#include "HudSetupConfig.hpp"
#include "../install_location.hpp"
#include "../../../src/native/profile_transaction.hpp"

#include <bcrypt.h>
#include <msi.h>
#include <msiquery.h>
#include <objbase.h>
#include <sddl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace hud::setup {
namespace {
using Path = std::filesystem::path;

#if !defined(HUD_SETUP_TEST)
#error Define HUD_SETUP_TEST to 0 for official setup or 1 for test setup.
#endif

constexpr wchar_t kApp[] = L"WallpaperHUD.exe";
constexpr wchar_t kLauncher[] = L"WallpaperHUDUninstall.exe";
constexpr DWORD kRegString = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
constexpr std::uint64_t kMaxSetupSize = 512ull * 1024 * 1024;
constexpr size_t kMaxProfileEntries = 100000;
constexpr unsigned kMaxProfileDepth = 128;

struct CloseHandleDeleter {
    void operator()(void* value) const { if (value) CloseHandle(value); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

bool Equal(std::wstring_view left, std::wstring_view right) {
    return left.size() == right.size() &&
        CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
            right.data(), static_cast<int>(right.size()), TRUE) == CSTR_EQUAL;
}

std::wstring RegString(const std::wstring& key, const wchar_t* name,
    DWORD flags = kRegString) {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, flags, nullptr,
            nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > 65536 || bytes % sizeof(wchar_t)) return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, flags, nullptr,
            value.data(), &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t) || bytes > value.size() * sizeof(wchar_t) ||
        bytes % sizeof(wchar_t)) return {};
    value.resize(bytes / sizeof(wchar_t));
    if (value.back() != L'\0') return {};
    const auto end = value.find(L'\0');
    if (std::any_of(value.begin() + end, value.end(), [](wchar_t ch) { return ch != L'\0'; }))
        return {};
    value.resize(end);
    return value;
}

bool RegNumber(const std::wstring& key, const wchar_t* name, DWORD expected) {
    DWORD actual = 0, bytes = sizeof(actual);
    return RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name,
        RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY, nullptr, &actual, &bytes)
        == ERROR_SUCCESS && actual == expected;
}

bool Guid(std::wstring_view text) {
    if (text.size() != 38 || text.front() != L'{' || text.back() != L'}') return false;
    GUID value{};
    wchar_t formatted[39]{};
    return SUCCEEDED(CLSIDFromString(std::wstring(text).c_str(), &value)) &&
        StringFromGUID2(value, formatted, 39) == 39 && Equal(text, formatted);
}

bool Version(std::wstring_view version) {
    for (unsigned part = 0; part < 3; ++part) {
        const auto split = version.find(L'.');
        if ((split == std::wstring_view::npos) != (part == 2)) return false;
        const auto digits = version.substr(0, split);
        if (digits.empty() || digits.size() > 5 ||
            (digits.size() > 1 && digits.front() == L'0')) return false;
        unsigned value = 0;
        for (const auto digit : digits) {
            if (digit < L'0' || digit > L'9') return false;
            value = value * 10 + static_cast<unsigned>(digit - L'0');
        }
        if ((part == 0 && !value) || value > (part == 2 ? 65535u : 255u)) return false;
        if (split != std::wstring_view::npos) version.remove_prefix(split + 1);
    }
    return true;
}

std::wstring IoPath(const Path& path) { return L"\\\\?\\" + path.native(); }

bool Missing(DWORD error) { return error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND; }

Handle OpenExact(const Path& path, DWORD access, DWORD share, bool directory, bool* absent = nullptr,
                 DWORD* openError = nullptr) {
    if (absent) *absent = false;
    if (openError) *openError = ERROR_SUCCESS;
    const auto raw = CreateFileW(IoPath(path).c_str(), access,
        share, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    if (raw == INVALID_HANDLE_VALUE) {
        const auto error = GetLastError();
        if (absent) *absent = Missing(error);
        if (openError) *openError = error;
        return {};
    }
    Handle result(raw);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(raw, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        static_cast<bool>(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) return {};
    const auto length = GetFinalPathNameByHandleW(raw, nullptr, 0, FILE_NAME_NORMALIZED);
    if (length == 0 || length > 32768) return {};
    std::wstring finalPath(length, L'\0');
    const auto written = GetFinalPathNameByHandleW(raw, finalPath.data(), length, FILE_NAME_NORMALIZED);
    if (!written || written >= length) return {};
    finalPath.resize(written);
    if (!Equal(finalPath, IoPath(path))) return {};
    return result;
}

std::optional<std::vector<Handle>> GuardDirectories(const Path& path, bool* absent = nullptr) {
    if (absent) *absent = false;
    if (!IsPlainAbsolute(path)) return std::nullopt;
    std::vector<Handle> guards;
    auto prefix = path.root_path();
    for (const auto& component : path.relative_path()) {
        prefix /= component;
        auto handle = OpenExact(prefix, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, true, absent);
        if (!handle) return std::nullopt;
        guards.push_back(std::move(handle));
    }
    return guards;
}

bool Below(const Path& directory, const Path& path) {
    const auto& parent = directory.native();
    const auto& child = path.native();
    return child.size() > parent.size() + 1 && child[parent.size()] == L'\\' &&
        Equal(std::wstring_view(child).substr(0, parent.size()), parent);
}

Path Folder(REFKNOWNFOLDERID id) {
    PWSTR buffer = nullptr;
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &buffer);
    const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(buffer, CoTaskMemFree);
    return SUCCEEDED(result) && owned ? Path(owned.get()) : Path{};
}

std::wstring StandardUserSid() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return {};
    const Handle token(raw);
    DWORD bytes = 0;
    TOKEN_ELEVATION elevation{};
    if (!GetTokenInformation(raw, TokenElevation, &elevation, sizeof(elevation), &bytes) ||
        elevation.TokenIsElevated) return {};
    GetTokenInformation(raw, TokenUser, nullptr, 0, &bytes);
    if (!bytes || bytes > 65536) return {};
    std::vector<unsigned char> data(bytes);
    if (!GetTokenInformation(raw, TokenUser, data.data(), bytes, &bytes)) return {};
    const auto sid = reinterpret_cast<const TOKEN_USER*>(data.data())->User.Sid;
    if (!IsValidSid(sid) || IsWellKnownSid(sid, WinLocalSystemSid) ||
        IsWellKnownSid(sid, WinLocalServiceSid) || IsWellKnownSid(sid, WinNetworkServiceSid)) return {};
    PWSTR text = nullptr;
    const auto converted = ConvertSidToStringSidW(sid, &text);
    const std::unique_ptr<wchar_t, decltype(&LocalFree)> owned(text, LocalFree);
    return converted && owned ? std::wstring(owned.get()) : std::wstring{};
}

std::wstring MsiString(const std::wstring& product, const std::wstring& sid, const wchar_t* key) {
    DWORD length = 0;
    const auto sizeResult = MsiGetProductInfoExW(product.c_str(), sid.c_str(), MSIINSTALLCONTEXT_USERUNMANAGED,
        key, nullptr, &length);
    // The size-only query can succeed directly. The State property can still report ERROR_MORE_DATA.
    if ((sizeResult != ERROR_SUCCESS && sizeResult != ERROR_MORE_DATA) || length > 32760) return {};
    std::wstring value(length + 1, L'\0');
    ++length;
    if (MsiGetProductInfoExW(product.c_str(), sid.c_str(), MSIINSTALLCONTEXT_USERUNMANAGED,
            key, value.data(), &length) != ERROR_SUCCESS || length >= value.size()) return {};
    value.resize(length);
    return value;
}

bool MsiAbsentIn(const std::wstring& product, const wchar_t* sid, MSIINSTALLCONTEXT context) {
    DWORD length = 0;
    return MsiGetProductInfoExW(product.c_str(), sid, context,
        INSTALLPROPERTY_PRODUCTSTATE, nullptr, &length) == ERROR_UNKNOWN_PRODUCT;
}

bool NoOtherMsiContext(const std::wstring& product, const std::wstring& sid) {
    return MsiAbsentIn(product, nullptr, MSIINSTALLCONTEXT_MACHINE) &&
        MsiAbsentIn(product, sid.c_str(), MSIINSTALLCONTEXT_USERMANAGED);
}

bool MsiAbsent(const std::wstring& product, const std::wstring& sid) {
    return MsiAbsentIn(product, sid.c_str(), MSIINSTALLCONTEXT_USERUNMANAGED) &&
        NoOtherMsiContext(product, sid);
}

bool MsiUpgradeMatches(const Path& package) {
    if (!IsPlainAbsolute(package)) return false;
    const auto directories = GuardDirectories(package.parent_path());
    const auto file = OpenExact(package, GENERIC_READ, FILE_SHARE_READ, false);
    if (!directories || !file) return false;
    MSIHANDLE database{}, view{}, row{};
    wchar_t value[39]{};
    DWORD length = 39;
    const bool valid =
        MsiOpenDatabaseW(package.c_str(), MSIDBOPEN_READONLY, &database) == ERROR_SUCCESS &&
        MsiDatabaseOpenViewW(database,
            L"SELECT `Value` FROM `Property` WHERE `Property`='UpgradeCode'", &view) == ERROR_SUCCESS &&
        MsiViewExecute(view, 0) == ERROR_SUCCESS &&
        MsiViewFetch(view, &row) == ERROR_SUCCESS &&
        MsiRecordGetStringW(row, 1, value, &length) == ERROR_SUCCESS &&
        Equal(value, msiUpgrade);
    if (row) MsiCloseHandle(row);
    if (view) MsiCloseHandle(view);
    if (database) MsiCloseHandle(database);
    return valid;
}

struct Registration {
    std::wstring sid;
    std::wstring product;
    std::wstring version;
    Path root;
};

std::optional<Registration> CurrentInstallation(InstalledExecutable executable = InstalledExecutable::Required) {
    Registration installed{
        StandardUserSid(),
        RegString(installRegistry, L"MsiProductCode"),
        RegString(installRegistry, L"ProductVersion"),
        Path(RegString(installRegistry, L"InstallLocation"))
    };
    if (installed.sid.empty() || !Guid(installed.product) || !Version(installed.version) ||
        RegString(installRegistry, L"DeliveryMode") != deliveryMode ||
        !Equal(RegString(installRegistry, L"MsiUpgradeCode"), msiUpgrade) ||
        !Equal(RegString(installRegistry, L"BundleUpgradeCode"), bundleUpgrade)) return std::nullopt;
    if (installed.root.filename().empty()) installed.root = installed.root.parent_path();
    const auto profile = ResolveInstalledSetupProfile();
    const auto guards = GuardDirectories(installed.root);
    if (!profile || !safeInstallLocation(installed.root, profile->localRoot) || !guards) return std::nullopt;
    DWORD openError{};
    if (!OpenExact(installed.root / kApp, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, false, nullptr, &openError) &&
        (executable == InstalledExecutable::Required || openError != ERROR_FILE_NOT_FOUND)) return std::nullopt;
    auto msiRoot = Path(MsiString(installed.product, installed.sid, INSTALLPROPERTY_INSTALLLOCATION));
    if (msiRoot.filename().empty()) msiRoot = msiRoot.parent_path();
    if (!Equal(msiRoot.native(), installed.root.native()) ||
        MsiString(installed.product, installed.sid, INSTALLPROPERTY_PRODUCTSTATE) != L"5" ||
        MsiString(installed.product, installed.sid, INSTALLPROPERTY_VERSIONSTRING) != installed.version ||
        !NoOtherMsiContext(installed.product, installed.sid) ||
        !MsiUpgradeMatches(Path(MsiString(installed.product, installed.sid, INSTALLPROPERTY_LOCALPACKAGE))))
        return std::nullopt;
    return installed;
}

Path BurnCache(const Registration& installed, std::wstring_view bundleCode) {
    if (!Guid(bundleCode)) return {};
    const auto key = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" +
        std::wstring(bundleCode);
    const auto local = Folder(FOLDERID_LocalAppData);
    if (!IsPlainAbsolute(local)) return {};
    const auto cacheDir = local / L"Package Cache" / bundleCode;
    const Path cache(RegString(key, L"BundleCachePath"));
    if (!RegNumber(key, L"Installed", 1) || !RegNumber(key, L"BundleScope", 2) ||
        RegString(key, L"DisplayName") != setupTitle || RegString(key, L"Publisher") != L"DMeloper" ||
        RegString(key, L"DisplayVersion") != installed.version ||
        !Equal(RegString(key, L"BundleProviderKey"), bundleCode) ||
        !Equal(RegString(key, L"BundleUpgradeCode",
            kRegString | RRF_RT_REG_MULTI_SZ), bundleUpgrade) ||
        !IsPlainAbsolute(cache) || !Equal(cache.parent_path().native(), cacheDir.native()) ||
        !Equal(cache.extension().native(), L".exe")) return {};
    return cache;
}

std::wstring Sha256(HANDLE file) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 ||
        static_cast<std::uint64_t>(length.QuadPart) > kMaxSetupSize ||
        !SetFilePointerEx(file, LARGE_INTEGER{}, nullptr, FILE_BEGIN)) return {};
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    BCRYPT_HASH_HANDLE hash{};
    std::array<UCHAR, 32> digest{};
    bool valid = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
    std::array<UCHAR, 64 * 1024> buffer{};
    std::uint64_t total = 0;
    while (valid) {
        DWORD bytes{};
        valid = ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &bytes, nullptr);
        if (!valid || !bytes) break;
        total += bytes;
        valid = total <= static_cast<std::uint64_t>(length.QuadPart) &&
            BCryptHashData(hash, buffer.data(), bytes, 0) >= 0;
    }
    valid = valid && total == static_cast<std::uint64_t>(length.QuadPart) &&
        BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) >= 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!valid) return {};
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring result;
    for (const auto byte : digest) {
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}

struct FileViewDeleter {
    void operator()(const std::byte* bytes) const { if (bytes) UnmapViewOfFile(bytes); }
};

struct FileImage {
    std::unique_ptr<const std::byte, FileViewDeleter> view;
    size_t length{};
    std::span<const std::byte> bytes() const { return {view.get(), length}; }
};

FileImage MapImage(HANDLE file) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 ||
        static_cast<std::uint64_t>(length.QuadPart) > kMaxSetupSize) return {};
    const Handle mapping(CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr));
    if (!mapping) return {};
    const auto bytes = static_cast<const std::byte*>(MapViewOfFile(mapping.get(), FILE_MAP_READ, 0, 0, 0));
    if (!bytes) return {};
    return {std::unique_ptr<const std::byte, FileViewDeleter>(bytes), static_cast<size_t>(length.QuadPart)};
}

std::wstring RemovalReceiptKey() { return std::wstring(installRegistry) + L"\\Removal"; }

bool Disposition(HANDLE handle) {
    FILE_DISPOSITION_INFO remove{TRUE};
    return SetFileInformationByHandle(handle, FileDispositionInfo, &remove, sizeof(remove)) != FALSE;
}

bool CanRemoveUserState(const std::wstring& sid, const std::wstring& product, const Path& app,
    const MaintenanceGateHeld& gateHeld) {
    return gateHeld && gateHeld() && StandardUserSid() == sid && MsiAbsent(product, sid) &&
        GetFileAttributesW(IoPath(app).c_str()) == INVALID_FILE_ATTRIBUTES && Missing(GetLastError());
}

bool OwnedStartupTarget(HANDLE file, const Path& installedApp) {
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart <= 0 || length.QuadPart > 1024 * 1024)
        return false;
    std::vector<unsigned char> bytes(static_cast<size_t>(length.QuadPart));
    DWORD read{};
    if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) ||
        read != bytes.size()) return false;

    struct ComScope {
        HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~ComScope() { if (SUCCEEDED(result)) CoUninitialize(); }
    } com;
    if (FAILED(com.result) && com.result != RPC_E_CHANGED_MODE) return false;
    Microsoft::WRL::ComPtr<IStream> stream;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistStream> persistence;
    ULONG written{};
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) ||
        FAILED(stream->Write(bytes.data(), read, &written)) || written != read ||
        FAILED(stream->Seek(LARGE_INTEGER{}, STREAM_SEEK_SET, nullptr)) ||
        FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&persistence)) || FAILED(persistence->Load(stream.Get()))) return false;
    std::array<wchar_t, 32768> target{}, directory{};
    wchar_t arguments[2]{};
    int show{};
    return link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, SLGP_RAWPATH) == S_OK &&
        link->GetArguments(arguments, static_cast<int>(std::size(arguments))) == S_OK && !arguments[0] &&
        link->GetWorkingDirectory(directory.data(), static_cast<int>(directory.size())) == S_OK &&
        link->GetShowCmd(&show) == S_OK && show == SW_SHOWNORMAL &&
        Equal(target.data(), installedApp.native()) && Equal(directory.data(), installedApp.parent_path().native());
}

// Validate the complete tree before deleting anything, then open every child again
// with no write/delete sharing and the no-follow flag immediately before deletion.
bool ProfileTree(const Path& root, HANDLE rootHandle, bool remove, unsigned depth, size_t& visits) {
    if (++visits > kMaxProfileEntries || depth > kMaxProfileDepth) return false;
    WIN32_FIND_DATAW entry{};
    HANDLE search = FindFirstFileW((IoPath(root) + L"\\*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE)
        return GetLastError() == ERROR_FILE_NOT_FOUND && (!remove || Disposition(rootHandle));

    // Enumeration is finished and its handle closed before children are removed.
    std::vector<std::pair<Path, bool>> children;
    bool valid = true;
    do {
        const std::wstring_view name(entry.cFileName);
        if (name == L"." || name == L"..") continue;
        const auto path = root / name;
        if (!IsPlainAbsolute(path) || (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            children.size() >= kMaxProfileEntries - visits) {
            valid = false;
            break;
        }
        children.emplace_back(path, (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (FindNextFileW(search, &entry));
    const auto result = GetLastError();
    FindClose(search);
    if (!valid || result != ERROR_NO_MORE_FILES) return false;

    for (const auto& [child, directory] : children) {
        const auto handle = OpenExact(child, DELETE | FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ, directory);
        if (!handle) return false;
        if (directory) {
            if (!ProfileTree(child, handle.get(), remove, depth + 1, visits)) return false;
        } else if (++visits > kMaxProfileEntries || (remove && !Disposition(handle.get()))) {
            return false;
        }
    }
    return !remove || Disposition(rootHandle);
}
} // namespace

std::wstring HashSetupFile(HANDLE file) {
    try {
        return Sha256(file);
    } catch (...) {
        return {};
    }
}

std::optional<InstalledApplication> InspectInstalledApplication(InstalledExecutable executable) {
    const auto installed = CurrentInstallation(executable);
    if (!installed) return std::nullopt;
    const auto package = MsiString(installed->product, installed->sid, INSTALLPROPERTY_PACKAGECODE);
    if (!Guid(package)) return std::nullopt;
    return InstalledApplication{installed->root, installed->product, package, installed->version};
}

std::optional<InstalledRemoval> CaptureInstalledRemoval() {
    const auto installed = CurrentInstallation(InstalledExecutable::AllowMissing);
    if (!installed) return std::nullopt;
    InstalledRemoval removal;
    removal.sid_ = installed->sid;
    removal.product_ = installed->product;
    removal.root_ = installed->root;
    return removal;
}

std::optional<InstalledUserProfilePaths> ResolveInstalledSetupProfile() {
    try {
        return installedUserProfilePaths(
            HUD_SETUP_TEST ? InstalledUserChannel::test : InstalledUserChannel::official);
    } catch (...) {
        return std::nullopt;
    }
}

static Path startupShortcutPath() {
    const auto profile = ResolveInstalledSetupProfile();
    const auto startup = Folder(FOLDERID_Startup);
    if (!profile || !IsPlainAbsolute(profile->durableRoot) || !IsPlainAbsolute(startup)) return {};
    const auto identity = profile_detail::utf8(profile->durableRoot.lexically_normal().native());
    profile_detail::Digest digest;
    digest.add(identity.data(), identity.size());
    const auto hash = digest.finish();
    return startup / (L"DMeloper's Wallpaper HUD " + std::wstring(hash.begin(), hash.end()) + L".lnk");
}

bool RemoveInstalledStartupShortcut(const InstalledRemoval& installed, MaintenanceGateHeld gateHeld) {
    try {
        const auto app = installed.root_ / kApp;
        if (!CanRemoveUserState(installed.sid_, installed.product_, app, gateHeld)) return false;
        const auto shortcut = startupShortcutPath();
        bool absent{};
        const auto guards = GuardDirectories(shortcut.parent_path(), &absent);
        if (!guards) return absent;
        const auto attributes = GetFileAttributesW(IoPath(shortcut).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) return Missing(GetLastError());
        if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) return true;
        const auto file = OpenExact(shortcut, GENERIC_READ | DELETE, FILE_SHARE_READ, false);
        if (!file) return false;
        if (!OwnedStartupTarget(file.get(), app)) return true;
        return CanRemoveUserState(installed.sid_, installed.product_, app, gateHeld) && Disposition(file.get());
    } catch (...) {
        return false;
    }
}

bool HasInstalledStartupShortcut(const InstalledApplication& expected) {
    const auto shortcut = startupShortcutPath();
    const auto guards = GuardDirectories(shortcut.parent_path());
    const auto file = guards ? OpenExact(shortcut, GENERIC_READ, FILE_SHARE_READ, false) : Handle{};
    return file && OwnedStartupTarget(file.get(), expected.root / kApp);
}

bool RestoreRelocatedStartupShortcut(const Path& newRoot) {
    const auto app = newRoot / kApp;
    const auto shortcut = startupShortcutPath();
    const auto dirs = GuardDirectories(shortcut.parent_path());
    if (!dirs) return false;
    if (const auto existing = OpenExact(shortcut, GENERIC_READ, FILE_SHARE_READ, false))
        return OwnedStartupTarget(existing.get(), app);
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)) || FAILED(link->SetPath(app.c_str())) ||
        FAILED(link->SetWorkingDirectory(newRoot.c_str())) || FAILED(link->SetShowCmd(SW_SHOWNORMAL))) return false;
    GUID id{};
    wchar_t name[39]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, 39)) return false;
    const auto temporary = shortcut.parent_path() / (std::wstring(name) + L".tmp");
    if (GetFileAttributesW(IoPath(temporary).c_str()) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND ||
        FAILED(file->Save(IoPath(temporary).c_str(), TRUE))) return false;
    const bool moved = MoveFileExW(IoPath(temporary).c_str(), IoPath(shortcut).c_str(), MOVEFILE_WRITE_THROUGH) != FALSE;
    if (!moved) DeleteFileW(IoPath(temporary).c_str());
    return moved;
}

PurgeStatus PurgeRemovedInstalledProfile(const InstalledRemoval& installed, bool interactiveConsent,
    InstalledProfileResolver resolve, MaintenanceGateHeld gateHeld) {
    if (!interactiveConsent) return PurgeStatus::Preserved;
    bool deleting = false;
    try {
        const auto app = installed.root_ / kApp;
        if (resolve != ResolveInstalledSetupProfile ||
            !CanRemoveUserState(installed.sid_, installed.product_, app, gateHeld)) return PurgeStatus::Rejected;
        const auto profile = resolve();
        const auto savedGames = Folder(FOLDERID_SavedGames);
        const auto local = Folder(FOLDERID_LocalAppData);
        if (!profile || !IsPlainAbsolute(savedGames) || !IsPlainAbsolute(local) ||
            !IsPlainAbsolute(profile->localRoot) || !Below(local, profile->localRoot) ||
            !IsPlainAbsolute(profile->durableRoot) || !Below(savedGames, profile->durableRoot))
            return PurgeStatus::Rejected;

        for (const auto& path : {profile->cacheRoot, profile->logRoot, profile->webViewRoot}) {
            // App-maintenance lock remains in localRoot. Only the profile
            // resolver's direct child storage trees are eligible for cleanup.
            if (!IsPlainAbsolute(path) || !Equal(path.parent_path().native(), profile->localRoot.native()))
                return PurgeStatus::Rejected;
        }
        struct HeldTree {
            Path path;
            std::vector<Handle> ancestorGuards;
            Handle rootHandle;
        };
        std::vector<HeldTree> trees;
        size_t visits = 0;
        for (const auto& path : {profile->durableRoot, profile->cacheRoot,
                profile->logRoot, profile->webViewRoot}) {
            bool absent{};
            auto guards = GuardDirectories(path.parent_path(), &absent);
            if (!guards && absent) continue;
            if (!guards) return PurgeStatus::Rejected;
            auto handle = OpenExact(path, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, true, &absent);
            if (!handle && absent) continue;
            if (!handle || !ProfileTree(path, handle.get(), false, 0, visits))
                return PurgeStatus::Rejected;
            trees.push_back({path, std::move(*guards), std::move(handle)});
        }
        if (!CanRemoveUserState(installed.sid_, installed.product_, app, gateHeld))
            return PurgeStatus::Rejected;
        visits = 0;
        deleting = true;
        for (const auto& tree : trees) {
            if (!ProfileTree(tree.path, tree.rootHandle.get(), true, 0, visits))
                return PurgeStatus::Incomplete;
        }
        return PurgeStatus::Removed;
    } catch (...) {
        return deleting ? PurgeStatus::Incomplete : PurgeStatus::Rejected;
    }
}

DWORD RememberInstalledUninstaller(std::wstring_view bundleCode, const Path& originalBundle) {
    const auto installed = CurrentInstallation();
    if (!installed || !IsPlainAbsolute(originalBundle)) return ERROR_INVALID_DATA;
    const auto cache = BurnCache(*installed, bundleCode);
    if (cache.empty()) return ERROR_INVALID_DATA;
    const auto cacheDirs = GuardDirectories(cache.parent_path());
    const auto originalDirs = GuardDirectories(originalBundle.parent_path());
    if (!cacheDirs || !originalDirs) return ERROR_ACCESS_DENIED;
    const auto cached = OpenExact(cache, GENERIC_READ, FILE_SHARE_READ, false);
    const auto source = OpenExact(originalBundle, GENERIC_READ, FILE_SHARE_READ, false);
    if (!cached || !source) return ERROR_ACCESS_DENIED;
    GUID id{};
    const auto originalImage = MapImage(source.get());
    const auto cachedImage = MapImage(cached.get());
    if (FAILED(CLSIDFromString(std::wstring(bundleCode).c_str(), &id)) ||
        !originalImage.view || !cachedImage.view ||
        !MatchesBurnCache(originalImage.bytes(), cachedImage.bytes(), id)) return ERROR_INVALID_DATA;
    const auto digest = Sha256(cached.get());
    if (digest.empty()) return ERROR_INVALID_DATA;
    // Persist both fields in one registry value so a failed update cannot pair
    // one bundle's GUID with another bundle's digest.
    const std::wstring value = std::wstring(bundleCode) + L":" + digest;
    HKEY key{};
    const auto created = RegCreateKeyExW(HKEY_CURRENT_USER, RemovalReceiptKey().c_str(), 0,
        nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr);
    if (created != ERROR_SUCCESS) return created;
    const auto result = RegSetValueExW(key, L"BurnCacheIdentity", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    return result;
}

static DWORD startInstalledUninstaller(const Path& ownExecutable, const InstalledApplication* expected, HANDLE* child) {
    const auto installed = CurrentInstallation(expected ? InstalledExecutable::Required : InstalledExecutable::AllowMissing);
    const auto executable = longSetupPath(ownExecutable);
    if (!installed || !Equal(executable.native(), (installed->root / kLauncher).native()))
        return ERROR_INVALID_DATA;
    if (expected && (!Equal(expected->root.native(), installed->root.native()) ||
        !Equal(expected->productCode, installed->product) || expected->version != installed->version ||
        !Equal(expected->packageCode, MsiString(installed->product, installed->sid, INSTALLPROPERTY_PACKAGECODE))))
        return ERROR_INVALID_DATA;
    const auto installedDirs = GuardDirectories(installed->root);
    if (!installedDirs ||
        !OpenExact(executable, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, false))
        return ERROR_ACCESS_DENIED;
    const auto identity = RegString(RemovalReceiptKey(), L"BurnCacheIdentity");
    if (identity.size() != 103 || identity[38] != L':') return ERROR_INVALID_DATA;
    const auto cache = BurnCache(*installed, std::wstring_view(identity).substr(0, 38));
    if (cache.empty()) return ERROR_INVALID_DATA;
    const auto cacheDirs = GuardDirectories(cache.parent_path());
    if (!cacheDirs) return ERROR_ACCESS_DENIED;
    const auto file = OpenExact(cache, GENERIC_READ, FILE_SHARE_READ, false);
    if (!file) return ERROR_ACCESS_DENIED;
    const auto digest = Sha256(file.get());
    if (digest.empty() || digest != identity.substr(39)) return ERROR_INVALID_DATA;

    auto args = L"\"" + cache.native() + (child ? L"\" /uninstall /quiet" : L"\" /uninstall");
    if (args.size() >= 32767) return ERROR_FILENAME_EXCED_RANGE;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(IoPath(cache).c_str(), args.data(), nullptr, nullptr, FALSE, 0,
            nullptr, IoPath(cache.parent_path()).c_str(), &startup, &process)) return GetLastError();
    CloseHandle(process.hThread);
    if (child) *child = process.hProcess;
    else CloseHandle(process.hProcess);
    return ERROR_SUCCESS;
}

DWORD LaunchInstalledUninstaller(const Path& ownExecutable) {
    return startInstalledUninstaller(ownExecutable, nullptr, nullptr);
}

DWORD StartInstalledUninstallerForReplacement(const InstalledApplication& expected, HANDLE* process) {
    if (!process) return ERROR_INVALID_PARAMETER;
    *process = nullptr;
    return startInstalledUninstaller(expected.root / kLauncher, &expected, process);
}

} // namespace hud::setup
