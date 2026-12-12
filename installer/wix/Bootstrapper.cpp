#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <msi.h>
#include <msiquery.h>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <wrl/client.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "BootstrapperApplication.h"
#include "dutil.h"
#include "dictutil.h"
#include "BootstrapperApplicationBase.h"
#include "HudSetupConfig.hpp"
#include "install_location.hpp"
#include "maintenance_gate.hpp"
#include "setup_wizard.hpp"
#include "update_outcome.hpp"
#include "uninstall/hud_uninstall.hpp"

namespace hud::setup {
namespace {

constexpr wchar_t applicationPackage[] = L"Application";
constexpr wchar_t programName[] = L"WallpaperHUD.exe";
constexpr UINT startMessage = WM_APP + 1;
constexpr UINT detectMessage = WM_APP + 2;
constexpr UINT planMessage = WM_APP + 3;
constexpr UINT applyMessage = WM_APP + 4;
constexpr UINT progressMessage = WM_APP + 5;
constexpr UINT replacementMessage = WM_APP + 6;
constexpr DWORD handoffWait = 120000;

bool equalsInsensitive(std::wstring_view a, std::wstring_view b) {
    return equalSetupText(a, b);
}

bool canonicalGuid(std::wstring_view value) {
    if (value.size() != 38 || value.front() != L'{' || value.back() != L'}') return false;
    for (size_t i = 1; i < 37; ++i) {
        const bool dash = i == 9 || i == 14 || i == 19 || i == 24;
        if (dash ? value[i] != L'-' : std::wstring_view(L"0123456789ABCDEF").find(value[i]) == std::wstring_view::npos) return false;
    }
    return true;
}

bool canonicalSha256(std::wstring_view value) {
    return value.size() == 64 && value.find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos;
}

template<typename Number>
bool readDecimal(std::wstring_view value, Number& result) {
    if (value.empty() || (value.size() > 1 && value.front() == L'0')) return false;
    result = 0;
    for (wchar_t ch : value) {
        if (ch < L'0' || ch > L'9') return false;
        const auto digit = static_cast<Number>(ch - L'0');
        if (result > (std::numeric_limits<Number>::max() - digit) / 10) return false;
        result = result * 10 + digit;
    }
    return true;
}

std::optional<std::array<unsigned, 3>> versionParts(std::wstring_view version) {
    std::array<unsigned, 3> result{};
    for (size_t i = 0; i < result.size(); ++i) {
        const auto dot = version.find(L'.');
        if ((dot == std::wstring_view::npos) != (i == result.size() - 1) ||
            !readDecimal(version.substr(0, dot), result[i]) || result[i] > (i < 2 ? 255u : 65535u)) return {};
        version = dot == std::wstring_view::npos ? std::wstring_view{} : version.substr(dot + 1);
    }
    return result[0] >= 1 ? std::optional(result) : std::nullopt;
}

std::wstring readRegistry(HKEY root, const wchar_t* key, const wchar_t* name) {
    DWORD bytes{};
    constexpr DWORD flags = RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY;
    if (RegGetValueW(root, key, name, flags, nullptr, nullptr, &bytes) != ERROR_SUCCESS || bytes < sizeof(wchar_t) || bytes > 65536) return {};
    std::wstring result(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, key, name, flags, nullptr, result.data(), &bytes) != ERROR_SUCCESS) return {};
    result.resize(wcsnlen_s(result.c_str(), result.size()));
    return result;
}

std::filesystem::path installRoot() {
    PWSTR directory{};
    HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DONT_VERIFY, nullptr, &directory);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> local(directory, CoTaskMemFree);
    if (FAILED(hr) || !local) return {};
    return std::filesystem::path(local.get()) / L"Programs" / installFolderName;
}

std::filesystem::path maintenanceRoot() {
#if HUD_SETUP_TEST
    return installedUserProfilePaths(InstalledUserChannel::test).localRoot;
#else
    return installedUserProfilePaths(InstalledUserChannel::official).localRoot;
#endif
}

std::filesystem::path processImage(HANDLE process) {
    std::wstring name(32768, L'\0');
    DWORD size = static_cast<DWORD>(name.size());
    if (!QueryFullProcessImageNameW(process, 0, name.data(), &size)) return {};
    name.resize(size);
    return longSetupPath(std::filesystem::path(name));
}

std::vector<BYTE> processUser(HANDLE process) {
    HANDLE token{};
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return {};
    SetupHandle handle(token);
    DWORD size{};
    GetTokenInformation(handle.get(), TokenUser, nullptr, 0, &size);
    if (!size || size > 4096) return {};
    std::vector<BYTE> data(size);
    if (!GetTokenInformation(handle.get(), TokenUser, data.data(), size, &size)) return {};
    return data;
}

bool sameUser(HANDLE process) {
    auto source = processUser(process);
    auto own = processUser(GetCurrentProcess());
    return !source.empty() && !own.empty() && EqualSid(reinterpret_cast<TOKEN_USER*>(source.data())->User.Sid,
                                                     reinterpret_cast<TOKEN_USER*>(own.data())->User.Sid);
}

bool unelevatedUser() {
    HANDLE token{};
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    SetupHandle handle(token);
    TOKEN_ELEVATION elevation{};
    DWORD size{};
    return GetTokenInformation(handle.get(), TokenElevation, &elevation, sizeof(elevation), &size) && !elevation.TokenIsElevated;
}

bool supportedPlatform() {
    USHORT processMachine{};
    USHORT nativeMachine{};
    if (!IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine) ||
        nativeMachine != IMAGE_FILE_MACHINE_AMD64 || processMachine != IMAGE_FILE_MACHINE_UNKNOWN) return false;
    OSVERSIONINFOEXW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    version.dwMajorVersion = 10;
    version.dwBuildNumber = minimumWindowsBuild;
    const auto checks = VER_MAJORVERSION | VER_MINORVERSION | VER_BUILDNUMBER;
    DWORDLONG condition{};
    for (DWORD field : {VER_MAJORVERSION, VER_MINORVERSION, VER_BUILDNUMBER})
        condition = VerSetConditionMask(condition, field, VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&version, checks, condition) != FALSE;
}

struct ReadLease {
    std::vector<SetupHandle> directories;
    SetupHandle file;
};

ReadLease pinFile(const std::filesystem::path& source) {
    ReadLease result;
    if (!source.is_absolute() || source != source.lexically_normal() || source.filename().native().find(L':') != std::wstring::npos) return {};
    result.directories = holdSetupDirectories(source.parent_path(), false);
    if (result.directories.empty()) return {};
    const auto path = extendedSetupPath(source);
    result.file = SetupHandle(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION identity{};
    if (!plainSetupHandle(result.file, false) || !GetFileInformationByHandle(result.file.get(), &identity) || identity.nNumberOfLinks != 1) return {};
    return result;
}

struct ShortcutOptions {
    bool desktop{};
    bool startMenu{true};
    bool operator==(const ShortcutOptions&) const = default;
};

struct RegisteredProduct {
    InstalledApplication application;
    ShortcutOptions shortcuts;
    bool present{};
    bool brandedShortcuts{};
};

std::optional<RegisteredProduct> registeredProduct(InstalledExecutable executable = InstalledExecutable::Required) {
    HKEY registry{};
    const auto opened = RegOpenKeyExW(HKEY_CURRENT_USER, installRegistry, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &registry);
    if (opened == ERROR_FILE_NOT_FOUND || opened == ERROR_PATH_NOT_FOUND) return RegisteredProduct{};
    if (opened != ERROR_SUCCESS) return {};
    bool hasProduct = false;
    for (const auto name : {L"MsiProductCode", L"ProductVersion", L"InstallLocation"}) {
        const auto status = RegQueryValueExW(registry, name, nullptr, nullptr, nullptr, nullptr);
        hasProduct |= status != ERROR_FILE_NOT_FOUND;
    }
    RegCloseKey(registry);
    if (!hasProduct) return RegisteredProduct{};
    const auto app = InspectInstalledApplication(executable);
    if (!app || !canonicalGuid(app->productCode) || !canonicalGuid(app->packageCode) || !versionParts(app->version)) return {};
    return RegisteredProduct{*app, {
        readRegistry(HKEY_CURRENT_USER, installRegistry, L"DesktopShortcut") == L"1",
        readRegistry(HKEY_CURRENT_USER, installRegistry, L"StartMenuShortcut") != L"0"
    }, true, readRegistry(HKEY_CURRENT_USER, installRegistry, L"ShortcutDisplayName") == setupTitle};
}

bool sameApplication(const RegisteredProduct& left, const RegisteredProduct& right) {
    return left.present == right.present && (!left.present ||
        (left.application.productCode == right.application.productCode &&
         left.application.packageCode == right.application.packageCode &&
         left.application.version == right.application.version && left.shortcuts == right.shortcuts &&
         left.brandedShortcuts == right.brandedShortcuts &&
         equalsInsensitive(left.application.root.native(), right.application.root.native())));
}

bool msiAbsent(std::wstring_view code) {
    for (const auto context : {MSIINSTALLCONTEXT_MACHINE, MSIINSTALLCONTEXT_USERMANAGED, MSIINSTALLCONTEXT_USERUNMANAGED}) {
        DWORD length{};
        if (MsiGetProductInfoExW(code.data(), nullptr, context, INSTALLPROPERTY_PRODUCTSTATE, nullptr, &length) != ERROR_UNKNOWN_PRODUCT)
            return false;
    }
    return true;
}

bool applicationAbsent(const std::filesystem::path& root) {
    if (GetFileAttributesW(extendedSetupPath(root / programName).c_str()) != INVALID_FILE_ATTRIBUTES) return false;
    const auto error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

bool safeProgramSlot(const std::filesystem::path& root, bool registered, bool allowMissingExecutable = false) {
    const auto path = extendedSetupPath(root);
    SetupHandle directory(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (directory) {
        if (!plainSetupHandle(directory, true)) return false;
        if (registered) {
            const auto app = root / programName;
            if (pinFile(app).file) return true;
            return allowMissingExecutable && GetFileAttributesW(extendedSetupPath(app).c_str()) == INVALID_FILE_ATTRIBUTES &&
                GetLastError() == ERROR_FILE_NOT_FOUND;
        }
        std::error_code error;
        const std::filesystem::directory_iterator entries(path, error);
        return !error && entries == std::filesystem::directory_iterator{};
    }
    const auto error = GetLastError();
    return !registered && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND);
}

bool writableSetupDirectory(const std::filesystem::path& root) {
    GUID guid{};
    wchar_t name[39]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, name, 39)) return false;
    const auto probe = extendedSetupPath(root / (std::wstring(L".hud-setup-") + name));
    SetupHandle file(CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    return plainSetupHandle(file, false);
}

bool pinnedMsiIdentity(const std::filesystem::path& path, std::wstring_view product, std::wstring_view package) {
    MSIHANDLE summary{}, database{}, view{}, row{};
    wchar_t packageId[39]{}, productId[39]{};
    DWORD packageLength = 39, productLength = 39;
    UINT type{};
    const bool matches = MsiGetSummaryInformationW(0, path.c_str(), 0, &summary) == ERROR_SUCCESS &&
        MsiSummaryInfoGetPropertyW(summary, 9, &type, nullptr, nullptr, packageId, &packageLength) == ERROR_SUCCESS &&
        type == VT_LPSTR && equalsInsensitive(packageId, package) &&
        MsiOpenDatabaseW(path.c_str(), MSIDBOPEN_READONLY, &database) == ERROR_SUCCESS &&
        MsiDatabaseOpenViewW(database, L"SELECT `Value` FROM `Property` WHERE `Property`='ProductCode'", &view) == ERROR_SUCCESS &&
        MsiViewExecute(view, 0) == ERROR_SUCCESS && MsiViewFetch(view, &row) == ERROR_SUCCESS &&
        MsiRecordGetStringW(row, 1, productId, &productLength) == ERROR_SUCCESS && equalsInsensitive(productId, product);
    for (const auto handle : {row, view, database, summary}) if (handle) MsiCloseHandle(handle);
    return matches;
}

bool applicationRunning(const std::filesystem::path& executable) {
    SetupHandle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (!snapshot || !Process32FirstW(snapshot.get(), &entry)) return true;
    do {
        if (!equalsInsensitive(entry.szExeFile, programName)) continue;
        SetupHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ProcessID));
        if (!process || WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) continue;
        if (equalsInsensitive(processImage(process.get()).native(), executable.native())) return true;
    } while (Process32NextW(snapshot.get(), &entry));
    return GetLastError() != ERROR_NO_MORE_FILES;
}

struct UpdateAttempt {
    DWORD pid{};
    std::uint64_t created{};
    std::wstring nonce;
};

struct SetupCommand {
    std::optional<UpdateAttempt> update;
    bool valid{true};
};

SetupCommand parseCommand(const wchar_t* raw) {
    int argc{};
    auto input = std::wstring(L"WallpaperHUDSetup ") + (raw ? raw : L"");
    auto argv = CommandLineToArgvW(input.c_str(), &argc);
    if (!argv) return {{}, false};
    const auto release = [](wchar_t** value) { LocalFree(value); };
    const std::unique_ptr<wchar_t*, decltype(release)> args(argv, release);
    bool hasUpdateArgument = false;
    for (int i = 1; i < argc; ++i) hasUpdateArgument |= std::wstring_view(argv[i]).starts_with(L"--hud-");
    if (!hasUpdateArgument) return {};
    if (argc != 8 || std::wstring_view(argv[1]) != L"--hud-update" || std::wstring_view(argv[2]) != L"--hud-parent-pid" ||
        std::wstring_view(argv[4]) != L"--hud-parent-created" || std::wstring_view(argv[6]) != L"--hud-attempt") return {{}, false};
    UpdateAttempt attempt{};
    attempt.nonce = argv[7];
    if (!readDecimal<DWORD>(argv[3], attempt.pid) || !attempt.pid || !readDecimal<std::uint64_t>(argv[5], attempt.created) || !attempt.created ||
        attempt.nonce.size() != 32 || attempt.nonce.find_first_not_of(L"0123456789abcdef") != std::wstring::npos) return {{}, false};
    return {std::move(attempt), true};
}

enum class UpdateShutdown { notPermitted, failedAfterPermit, ready };

UpdateShutdown waitForUpdate(const UpdateAttempt& attempt, const std::filesystem::path& executable) {
    SetupHandle parent(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, attempt.pid));
    if (!parent || !sameUser(parent.get()) || !equalsInsensitive(processImage(parent.get()).native(), executable.native()))
        return UpdateShutdown::notPermitted;
    FILETIME created{}, exited{}, kernel{}, user{};
    DWORD parentSession{}, ownSession{};
    if (!GetProcessTimes(parent.get(), &created, &exited, &kernel, &user) ||
        ((static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime) != attempt.created ||
        !ProcessIdToSessionId(attempt.pid, &parentSession) || !ProcessIdToSessionId(GetCurrentProcessId(), &ownSession) || ownSession != parentSession)
        return UpdateShutdown::notPermitted;
    const auto base = L"Local\\DMeloper.WallpaperHUD.Update.v1." + std::to_wstring(attempt.pid) + L"." +
                      std::to_wstring(attempt.created) + L"." + attempt.nonce;
    SetupHandle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, (base + L".Ready").c_str()));
    SetupHandle permit(OpenEventW(SYNCHRONIZE, FALSE, (base + L".Permit").c_str()));
    SetupHandle cancel(OpenEventW(SYNCHRONIZE, FALSE, (base + L".Cancel").c_str()));
    if (!ready || !permit || !cancel || WaitForSingleObject(parent.get(), 0) != WAIT_TIMEOUT || !SetEvent(ready.get()))
        return UpdateShutdown::notPermitted;
    const HANDLE decision[]{cancel.get(), permit.get(), parent.get()};
    const auto decisionResult = WaitForMultipleObjects(static_cast<DWORD>(std::size(decision)), decision, FALSE, handoffWait);
    if (decisionResult != WAIT_OBJECT_0 + 1) return UpdateShutdown::notPermitted;
    const HANDLE closure[]{cancel.get(), parent.get()};
    DWORD exitCode{};
    return WaitForMultipleObjects(static_cast<DWORD>(std::size(closure)), closure, FALSE, handoffWait) == WAIT_OBJECT_0 + 1 &&
           WaitForSingleObject(cancel.get(), 0) == WAIT_TIMEOUT && GetExitCodeProcess(parent.get(), &exitCode) && !exitCode
           ? UpdateShutdown::ready : UpdateShutdown::failedAfterPermit;
}

bool webViewAvailable() {
    constexpr wchar_t client[] = L"Software\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    for (const auto registry : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        DWORD length = 128 * sizeof(wchar_t);
        wchar_t version[128]{};
        const DWORD view = registry == HKEY_LOCAL_MACHINE ? RRF_SUBKEY_WOW6432KEY : 0;
        if (RegGetValueW(registry, client, L"pv", RRF_RT_REG_SZ | view, nullptr, version, &length) != ERROR_SUCCESS) continue;
        const std::wstring_view value(version);
        const auto dot = value.find(L'.');
        unsigned major{};
        if (dot != std::wstring_view::npos && readDecimal(value.substr(0, dot), major) && major >= minimumWebViewMajor) return true;
    }
    return false;
}

DWORD installerError(HRESULT error) {
    return HRESULT_FACILITY(error) == FACILITY_WIN32 ? HRESULT_CODE(error) : ERROR_INSTALL_FAILURE;
}

class WallpaperHudBootstrapper final : public CBootstrapperApplicationBase {
public:
    STDMETHODIMP OnCreate(IBootstrapperEngine* engine, BOOTSTRAPPER_COMMAND* command) override {
        const HRESULT hr = CBootstrapperApplicationBase::OnCreate(engine, command);
        if (FAILED(hr)) return hr;
        candidateCode_ = engineString(L"ApplicationProductCode");
        candidatePackage_ = engineString(L"ApplicationPackageCode");
        if (!canonicalGuid(candidateCode_) || !canonicalGuid(candidatePackage_)) return E_INVALIDARG;
        candidateExeHash_ = engineString(L"ApplicationExeSha256");
        candidateMsiHash_ = engineString(L"ApplicationMsiSha256");
        if (!canonicalSha256(candidateExeHash_) || !canonicalSha256(candidateMsiHash_)) return E_INVALIDARG;
        if (!readDecimal(engineString(L"ApplicationInstalledBytes"), installedBytes_) ||
            !installedBytes_ || installedBytes_ > 512ull * 1024 * 1024) return E_INVALIDARG;
        const auto args = parseCommand(command->wzCommandLine);
        if (!args.valid) return E_INVALIDARG;
        update_ = std::move(args.update);
        removing_ = command->action == BOOTSTRAPPER_ACTION_UNINSTALL;
        repairRequested_ = command->action == BOOTSTRAPPER_ACTION_REPAIR;
        related_ = command->relationType == BOOTSTRAPPER_RELATION_UPGRADE;
        interactive_ = command->display == BOOTSTRAPPER_DISPLAY_FULL && !update_ && !related_;
        if ((!removing_ && !repairRequested_ && command->action != BOOTSTRAPPER_ACTION_INSTALL) ||
            (update_ && (removing_ || related_ || repairRequested_)) ||
            (command->relationType != BOOTSTRAPPER_RELATION_NONE && !related_) || (related_ && !removing_)) return E_INVALIDARG;
        ready_ = SetupHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        return ready_ ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }

    STDMETHODIMP OnStartup() override {
        thread_ = SetupHandle(CreateThread(nullptr, 0, &runWindow, this, 0, nullptr));
        if (!thread_) return HRESULT_FROM_WIN32(GetLastError());
        return WaitForSingleObject(ready_.get(), INFINITE) == WAIT_OBJECT_0 && window_ ? S_OK : E_FAIL;
    }

    STDMETHODIMP OnDestroy(BOOL) override {
        if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
        if (thread_) WaitForSingleObject(thread_.get(), INFINITE);
        return S_OK;
    }

    STDMETHODIMP OnDetectPackageComplete(LPCWSTR package, HRESULT hr, BOOTSTRAPPER_PACKAGE_STATE state, BOOL) override {
        if (package && std::wstring_view(package) == applicationPackage) detectedPresent_ = SUCCEEDED(hr) && state == BOOTSTRAPPER_PACKAGE_STATE_PRESENT;
        return S_OK;
    }

    STDMETHODIMP OnDetectRelatedBundle(LPCWSTR, BOOTSTRAPPER_RELATION_TYPE relation, LPCWSTR, BOOL machine, LPCWSTR version, BOOL, BOOL* cancel) override {
        if (relation == BOOTSTRAPPER_RELATION_UPGRADE && !removing_) {
            int compare{};
            if (machine || !version || FAILED(m_pEngine->CompareVersions(version, setupVersion, &compare)) || compare > 0) {
                *cancel = TRUE;
                return HRESULT_FROM_WIN32(ERROR_PRODUCT_VERSION);
            }
        }
        return S_OK;
    }

    STDMETHODIMP OnDetectComplete(HRESULT hr, BOOL eligible) override {
        successfulDetect_ = SUCCEEDED(hr);
        eligibleCleanup_ = eligible != FALSE;
        PostMessageW(window_, detectMessage, 0, static_cast<LPARAM>(hr));
        return S_OK;
    }

    STDMETHODIMP OnPlanPackageBegin(LPCWSTR package, BOOTSTRAPPER_PACKAGE_STATE state, BOOL cached,
        BOOTSTRAPPER_PACKAGE_CONDITION_RESULT installCondition, BOOTSTRAPPER_PACKAGE_CONDITION_RESULT repairCondition,
        BOOTSTRAPPER_REQUEST_STATE recommendation, BOOTSTRAPPER_CACHE_TYPE cacheRecommendation,
        BOOTSTRAPPER_REQUEST_STATE* requested, BOOTSTRAPPER_CACHE_TYPE* cache, BOOL* cancel) override {
        const auto result = CBootstrapperApplicationBase::OnPlanPackageBegin(package, state, cached, installCondition,
            repairCondition, recommendation, cacheRecommendation, requested, cache, cancel);
        if (preparingReplacement_ && package && std::wstring_view(package) == applicationPackage) {
            *requested = BOOTSTRAPPER_REQUEST_STATE_CACHE;
            *cache = BOOTSTRAPPER_CACHE_TYPE_FORCE;
        }
        return result;
    }

    STDMETHODIMP OnPlanRelatedBundle(LPCWSTR code, BOOTSTRAPPER_REQUEST_STATE recommendation,
        BOOTSTRAPPER_REQUEST_STATE* requested, BOOL* cancel) override {
        if (preparingReplacement_) *requested = BOOTSTRAPPER_REQUEST_STATE_NONE;
        return CBootstrapperApplicationBase::OnPlanRelatedBundle(code, recommendation, requested, cancel);
    }

    STDMETHODIMP OnPlannedPackage(LPCWSTR package, BOOTSTRAPPER_ACTION_STATE execution, BOOTSTRAPPER_ACTION_STATE, BOOL, BOOL) override {
        if (package && std::wstring_view(package) == applicationPackage) planned_ = execution;
        return S_OK;
    }

    STDMETHODIMP OnPlanComplete(HRESULT hr) override {
        PostMessageW(window_, planMessage, 0, static_cast<LPARAM>(hr));
        return S_OK;
    }

    STDMETHODIMP OnApplyComplete(HRESULT hr, BOOTSTRAPPER_APPLY_RESTART restart, BOOTSTRAPPER_APPLYCOMPLETE_ACTION,
                                 BOOTSTRAPPER_APPLYCOMPLETE_ACTION* action) override {
        *action = BOOTSTRAPPER_APPLYCOMPLETE_ACTION_NONE;
        PostMessageW(window_, applyMessage, restart, static_cast<LPARAM>(hr));
        return S_OK;
    }

    STDMETHODIMP OnProgress(DWORD, DWORD overall, BOOL* cancel) override {
        if (!IsRollingBack() && cancellationRequested_) *cancel = TRUE;
        PostMessageW(window_, progressMessage, overall, 0);
        return S_OK;
    }

    STDMETHODIMP OnExecutePackageBegin(LPCWSTR package, BOOL execute, BOOTSTRAPPER_ACTION_STATE action,
                                       INSTALLUILEVEL ui, BOOL disableExternalUi, BOOL* cancel) override {
        const auto hr = CBootstrapperApplicationBase::OnExecutePackageBegin(package, execute, action, ui, disableExternalUi, cancel);
        if (execute && cancellationRequested_) *cancel = TRUE;
        return hr;
    }

    STDMETHODIMP OnExecuteFilesInUse(LPCWSTR, DWORD, LPCWSTR*, int, BOOTSTRAPPER_FILES_IN_USE_TYPE, int* result) override {
        *result = IDCANCEL;
        return S_OK;
    }

    STDMETHODIMP OnShutdown(BOOTSTRAPPER_SHUTDOWN_ACTION* action) override {
        *action = !everApplied_ && successfulDetect_ && detectedPresent_ && eligibleCleanup_ && !related_
            ? BOOTSTRAPPER_SHUTDOWN_ACTION_SKIP_CLEANUP : BOOTSTRAPPER_SHUTDOWN_ACTION_NONE;
        return S_OK;
    }

private:
    using OutcomePhase = update_outcome::Phase;
    using OutcomeState = update_outcome::State;
    SetupHandle ready_, thread_, previousRemovalThread_, previousRemovalProcess_;
    HWND window_{};
    std::atomic<bool> detectedPresent_{}, successfulDetect_{}, eligibleCleanup_{}, applyStarted_{}, everApplied_{}, cancellationRequested_{};
    std::atomic<bool> preparingReplacement_{};
    std::atomic<BOOTSTRAPPER_ACTION_STATE> planned_{BOOTSTRAPPER_ACTION_STATE_NONE};
    std::filesystem::path root_, originalBundle_;
    std::wstring candidateCode_, candidatePackage_, candidateMsiHash_, candidateExeHash_, previousExeHash_;
    std::optional<UpdateAttempt> update_;
    std::optional<InstalledRemoval> removal_;
    RegisteredProduct before_;
    MaintenanceGate gate_;
    ReadLease source_, staged_;
    std::vector<SetupHandle> programParents_;
    SetupWizard wizard_;
    WizardPage page_{WizardPage::welcome};
    OutcomePhase outcomePhase_{OutcomePhase::planning};
    bool removing_{}, interactive_{}, related_{}, purge_{}, orderlyUpdateShutdown_{}, korean_{};
    bool updatePermitted_{};
    ShortcutOptions shortcuts_;
    bool offerRecommendedAssets_{};
    bool engineBusy_{}, replacing_{}, oldRemoved_{}, repairing_{}, retry_{};
    bool finished_{}, successful_{}, allowRun_{}, restoreStartup_{}, repairRequested_{}, installVerified_{};
    unsigned long long installedBytes_{};
    DWORD status_{ERROR_INSTALL_FAILURE};

    const wchar_t* tr(const wchar_t* ko, const wchar_t* en) const { return korean_ ? ko : en; }

    bool recordOutcome(OutcomeState state, OutcomePhase phase) const noexcept try {
        return !update_ || update_outcome::recordResult(maintenanceRoot(), update_->nonce, setupVersion, state, phase);
    } catch (...) { return false; }

    bool recordFailure(DWORD result) const {
        return recordOutcome(result == ERROR_INSTALL_USEREXIT ? OutcomeState::canceled : OutcomeState::failed, outcomePhase_);
    }

    bool sameCandidatePackage(const InstalledApplication& app) const {
        return app.productCode == candidateCode_ && app.packageCode == candidatePackage_;
    }

    bool requiresShortcutReinstall() const {
        return before_.present && sameCandidatePackage(before_.application) && shortcuts_ != before_.shortcuts;
    }

    std::wstring engineString(const wchar_t* name) {
        std::wstring value(32768, L'\0');
        SIZE_T length = value.size();
        if (FAILED(m_pEngine->GetVariableString(name, value.data(), &length))) return {};
        value.resize(wcsnlen_s(value.c_str(), value.size()));
        return value;
    }

    void report(DWORD result, const wchar_t* message, std::optional<bool> outcomeRecorded = std::nullopt) {
        status_ = result;
        const bool success = result == ERROR_SUCCESS || result == ERROR_SUCCESS_REBOOT_REQUIRED;
        if (updatePermitted_ && !success && !outcomeRecorded.has_value()) outcomeRecorded = recordFailure(result);
        const bool missingOutcome = outcomeRecorded == false;
        std::wstring detailWithOutcome;
        if (missingOutcome) {
            if (message) detailWithOutcome = std::wstring(message) + L"\r\n\r\n";
            detailWithOutcome += tr(L"업데이트 결과를 저장하지 못해 DMeloper's Wallpaper HUD를 자동으로 다시 열지 않았습니다.",
                                    L"Setup could not save the update result. It did not reopen DMeloper's Wallpaper HUD automatically.");
            message = detailWithOutcome.c_str();
        }
        if (message) m_pEngine->Log(BOOTSTRAPPER_LOG_LEVEL_STANDARD, message);
        gate_.reset();
        source_ = {};
        staged_ = {};
        programParents_.clear();
        applyStarted_ = false;
        engineBusy_ = false;
        if (interactive_ && result != ERROR_INSTALL_USEREXIT) {
            std::wstring detail = message ? message : L"";
            if (oldRemoved_ && !success) {
                detail += tr(L"\r\n\r\n이전 앱은 제거됐습니다. 개인 데이터는 그대로 있습니다. 다시 시도해 설치를 마치세요.",
                             L"\r\n\r\nThe previous app was removed. Your personal data was kept. Retry setup to finish installing.");
            }
            if (!success) {
                detail += tr(L"\r\n오류 코드: ", L"\r\nError code: ") + std::to_wstring(result);
                const auto log = engineString(L"WixBundleLog");
                if (!log.empty()) detail += tr(L"\r\n설치 로그: ", L"\r\nSetup log: ") + log;
            }
            const bool needsWebView = success && installVerified_ && !removing_ && !webViewAvailable();
            if (needsWebView) {
                if (detail.empty()) detail = tr(L"설치를 마쳤습니다.", L"Installation is complete.");
                detail += tr(L"\r\n환경 설정을 열려면 Microsoft Edge WebView2 Evergreen이 필요합니다.",
                             L"\r\nMicrosoft Edge WebView2 Evergreen is needed to open Settings.");
            }
            finished_ = true;
            successful_ = success && (removing_ || installVerified_);
            retry_ = !success && result != ERROR_PRODUCT_VERSION &&
                (!removing_ || result == ERROR_INSTALL_ALREADY_RUNNING || result == ERROR_INSTALL_PACKAGE_REJECTED);
            wizard_.setRunAvailable(allowRun_);
            wizard_.setWebViewDownloadAvailable(needsWebView);
            wizard_.setFinish(successful_, detail, retry_);
            wizard_.setBusy(false);
            showPage(WizardPage::finish);
            return;
        }
        if (updatePermitted_ && (!success || result == ERROR_SUCCESS_REBOOT_REQUIRED || missingOutcome) && message)
            MessageBoxW(window_, message, setupTitle, MB_OK | (success ? MB_ICONINFORMATION : MB_ICONWARNING));
        DestroyWindow(window_);
    }

    bool finishRecommendedAssets() {
        if (!successful_ || !offerRecommendedAssets_ || recordRecommendedAssets(wizard_.recommendedAssetsSelected())) return true;
        offerRecommendedAssets_ = false;
        wizard_.setRecommendedAssetsOption(false, false);
        report(status_, status_ == ERROR_SUCCESS_REBOOT_REQUIRED
            ? tr(L"앱을 열기 전에 Windows를 다시 시작하세요.\r\n추천 에셋 선택을 저장하지 못했습니다. 앱 설정의 에셋 탐색에서 직접 설치하세요.",
                 L"Restart Windows before opening the app.\r\nSetup could not save your recommended assets choice. Install them from the app's asset explorer.")
            : tr(L"설치는 완료됐지만 추천 에셋 선택을 저장하지 못했습니다. 앱 설정의 에셋 탐색에서 직접 설치하세요.",
                 L"Setup completed, but the recommended assets choice could not be saved. Install them from the app's asset explorer."));
        return false;
    }

    void requestCancellation() {
        if (finished_) {
            if (!finishRecommendedAssets()) return;
            DestroyWindow(window_);
            return;
        }
        if (oldRemoved_ || previousRemovalProcess_) return;
        if (!engineBusy_ && !applyStarted_) { report(ERROR_INSTALL_USEREXIT, nullptr); return; }
        if (interactive_ && !cancellationRequested_ &&
            MessageBoxW(window_, tr(L"설치를 취소할까요?", L"Cancel this setup operation?"), setupTitle,
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            cancellationRequested_ = true;
            wizard_.setCancelEnabled(false);
        }
    }

    void showPage(WizardPage page) {
        page_ = page;
        wizard_.show(page);
        ShowWindow(window_, SW_SHOW);
    }

    void setProgress(unsigned value) {
        if (!interactive_ || page_ != WizardPage::progress) return;
        const auto activity = previousRemovalProcess_ ? tr(L"이전 설치 제거 중…", L"Removing the previous installation…") :
            preparingReplacement_ ? tr(L"새 설치 파일 검증 중…", L"Verifying the new installation files…") :
            removing_ ? tr(L"DMeloper's Wallpaper HUD 제거 중…", L"Removing DMeloper's Wallpaper HUD…") :
            repairing_ ? tr(L"DMeloper's Wallpaper HUD 복구 중…", L"Repairing DMeloper's Wallpaper HUD…") :
            tr(L"DMeloper's Wallpaper HUD 설치 중…", L"Installing DMeloper's Wallpaper HUD…");
        wizard_.setProgress(replacing_ && !oldRemoved_ ? value / 3 : replacing_ ? 66 + value / 3 : value, activity);
    }

    bool readLocation() {
        auto value = std::filesystem::path(wizard_.installPath());
        if (value.filename().empty()) value = value.parent_path();
        const bool current = before_.present && equalsInsensitive(value.native(), before_.application.root.native());
        if (!safeInstallLocation(value, maintenanceRoot()) ||
            !safeProgramSlot(value, current, current && sameCandidatePackage(before_.application)) ||
            (before_.present && !current && (withinSetupDirectory(value, before_.application.root) ||
                                            withinSetupDirectory(before_.application.root, value)))) {
            MessageBoxW(window_, tr(L"설치할 드라이브의 비어 있는 폴더를 지정하세요. Windows, 프로필 및 현재 설치 폴더와 겹치는 곳은 선택할 수 없습니다.",
                                   L"Choose an empty folder on a local drive. Windows, profile and overlapping application folders cannot be used."),
                        setupTitle, MB_OK | MB_ICONWARNING);
            return false;
        }
        root_ = std::move(value);
        wizard_.setInstallPath(root_.native());
        return true;
    }

    void browseLocation() {
        Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
        if (FAILED(dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST)) ||
            FAILED(dialog->SetTitle(tr(L"설치 폴더 선택", L"Choose the installation folder"))) || FAILED(dialog->Show(window_))) return;
        Microsoft::WRL::ComPtr<IShellItem> item;
        PWSTR chosen{};
        if (FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &chosen))) return;
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> path(chosen, CoTaskMemFree);
        auto folder = std::filesystem::path(path.get());
        const bool current = before_.present && equalsInsensitive(folder.native(), before_.application.root.native());
        if (!current && !safeProgramSlot(folder, false)) folder /= installFolderName;
        wizard_.setInstallPath(folder.native());
        setAvailableSpace();
    }

    void setAvailableSpace() {
        const auto value = std::filesystem::path(wizard_.installPath());
        ULARGE_INTEGER available{};
        if (!safeInstallLocation(value, maintenanceRoot()) || !GetDiskFreeSpaceExW(value.root_path().c_str(), &available, nullptr, nullptr)) {
            wizard_.setDiskSpace(L"");
            return;
        }
        auto text = std::to_wstring(available.QuadPart / (1024 * 1024));
        text += tr(L" MB 사용 가능", L" MB available");
        text += tr(L"  ·  필요 공간 ", L"  ·  Required: ");
        text += std::to_wstring((installedBytes_ + 1024 * 1024 - 1) / (1024 * 1024));
        text += L" MB";
        wizard_.setDiskSpace(text);
    }

    void advance() {
        switch (page_) {
        case WizardPage::welcome:
            showPage(WizardPage::location);
            setAvailableSpace();
            break;
        case WizardPage::location:
            if (readLocation()) showPage(WizardPage::shortcuts);
            break;
        case WizardPage::shortcuts: {
            shortcuts_ = {wizard_.desktopSelected(), wizard_.menuSelected()};
            const bool changingFolder = before_.present && !equalsInsensitive(before_.application.root.native(), root_.native());
            if (changingFolder &&
                MessageBoxW(window_,
                    tr(L"새 설치 파일을 검증한 뒤 앱을 선택한 폴더로 옮깁니다. 장면, 설정 및 다운로드는 보존됩니다. 계속할까요?",
                       L"Setup will verify the package and move the app to the selected folder. Your scenes, settings, and downloads will be kept. Continue?"),
                    setupTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
            if (!changingFolder && requiresShortcutReinstall() && MessageBoxW(window_,
                    tr(L"바로가기 변경을 적용하려면 앱을 다시 설치합니다. 장면, 설정 및 다운로드는 보존됩니다. 계속할까요?",
                       L"Setup will reinstall the app to apply your shortcut choices. Your scenes, settings, and downloads will be kept. Continue?"),
                    setupTitle, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return;
            startPlan();
            break;
        }
        case WizardPage::data:
            purge_ = wizard_.purgeSelected();
            showPage(WizardPage::confirmRemoval);
            break;
        case WizardPage::confirmRemoval:
            startPlan();
            break;
        case WizardPage::finish:
            if (retry_) {
                finished_ = false;
                cancellationRequested_ = false;
                wizard_.setCancelEnabled(!oldRemoved_);
                if (const auto installed = registeredProduct(); oldRemoved_ && installed && installed->present &&
                    installed->application.productCode == candidateCode_ && installed->application.packageCode == candidatePackage_ &&
                    equalsInsensitive(installed->application.root.native(), root_.native())) oldRemoved_ = false;
                beginDetection(true);
            }
            else {
                if (!finishRecommendedAssets()) return;
                if (successful_ && allowRun_ && wizard_.runSelected()) {
                    const auto app = pinFile(root_ / programName);
                    if (!app.file || HashSetupFile(app.file.get()) != candidateExeHash_ || !launchApp(app)) {
                        allowRun_ = false;
                        report(ERROR_INSTALL_FAILURE, tr(L"설치는 완료됐지만 앱을 열 수 없습니다.", L"Setup completed, but DMeloper's Wallpaper HUD could not open."));
                        return;
                    }
                }
                DestroyWindow(window_);
            }
            break;
        case WizardPage::progress:
            break;
        }
    }

    void back() {
        if (page_ == WizardPage::location) showPage(WizardPage::welcome);
        else if (page_ == WizardPage::shortcuts) showPage(WizardPage::location);
        else if (page_ == WizardPage::confirmRemoval) showPage(WizardPage::data);
    }

    void beginDetection(bool reuseSelection = false) {
        if (!supportedPlatform() || !unelevatedUser()) {
            report(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"Windows 10 22H2 x64 이상의 표준 사용자 바탕 화면에서 설치 프로그램을 실행하세요.",
                                                     L"Run setup from a standard Windows 10 22H2 x64 or newer desktop session."));
            return;
        }
        if (!reuseSelection) root_ = installRoot();
        if (root_.empty()) { report(ERROR_INVALID_DATA, tr(L"설치 폴더를 확인할 수 없습니다.", L"Could not find the installation folder.")); return; }
        engineBusy_ = true;
        const HRESULT hr = m_pEngine->Detect(window_);
        if (FAILED(hr)) report(installerError(hr), tr(L"기존 설치를 확인할 수 없습니다.", L"Could not check the installed application."));
    }

    void detected(HRESULT result) {
        engineBusy_ = false;
        if (cancellationRequested_) { report(ERROR_INSTALL_USEREXIT, nullptr); return; }
        if (FAILED(result)) { report(installerError(result), tr(L"기존 설치를 확인할 수 없습니다.", L"Could not verify the installed application.")); return; }
        bool missingExecutable = false;
        if (!related_) {
            auto installed = registeredProduct();
            // The same MSI can repair or remove an installation whose app file is absent.
            if (!installed && !update_) {
                auto registered = registeredProduct(InstalledExecutable::AllowMissing);
                if (registered && registered->present && sameCandidatePackage(registered->application)) {
                    installed = std::move(registered);
                    missingExecutable = true;
                }
            }
            if (!installed || (removing_ && (!installed->present || !sameCandidatePackage(installed->application) || !detectedPresent_)) ||
                (repairRequested_ && (!installed->present || !sameCandidatePackage(installed->application))) ||
                (update_ && !installed->present) || (oldRemoved_ && installed->present)) {
                report(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"이 패키지가 현재 사용자의 설치와 일치하지 않습니다.",
                                                          L"This package does not match the current user's installation."));
                return;
            }
            before_ = std::move(*installed);
            if (before_.present) root_ = before_.application.root;
            if (!removing_ && before_.present && (versionParts(before_.application.version) > versionParts(setupVersion) ||
                (update_ && versionParts(before_.application.version) == versionParts(setupVersion)))) {
                report(ERROR_PRODUCT_VERSION, tr(L"이 설치 프로그램으로 현재 버전을 업데이트할 수 없습니다.",
                                                 L"This setup cannot update the installed version."));
                return;
            }
        }
        if (oldRemoved_) { preparingReplacement_ = false; startPlan(); return; }
        shortcuts_ = before_.present ? before_.shortcuts : ShortcutOptions{interactive_, true};
        offerRecommendedAssets_ = interactive_ && setupCanRecommendAssets && !before_.present && !removing_;
        if (interactive_) {
            wizard_.setInstallPath(root_.native());
            wizard_.setShortcutOptions(shortcuts_.desktop, shortcuts_.startMenu);
            wizard_.setRecommendedAssetsOption(offerRecommendedAssets_, true);
            wizard_.setShortcutOptionsEditable(!repairRequested_ && !missingExecutable);
            wizard_.setLocationEditable(!repairRequested_);
            wizard_.setRunSelected(!removing_);
            wizard_.setPurgeSelected(false);
            wizard_.setBusy(false);
            showPage(removing_ ? WizardPage::data : WizardPage::welcome);
            return;
        }
        startPlan();
    }

    void startPlan() {
        if (interactive_) {
            wizard_.setBusy(true);
            showPage(WizardPage::progress);
        }
        if (!oldRemoved_) replacing_ = !removing_ && before_.present &&
            ((before_.application.productCode == candidateCode_ && before_.application.packageCode != candidatePackage_) ||
             !equalsInsensitive(before_.application.root.native(), root_.native()) || requiresShortcutReinstall());
        repairing_ = !removing_ && before_.present && !replacing_ && before_.application.productCode == candidateCode_;
        preparingReplacement_ = replacing_ && !oldRemoved_;
        if (update_ && replacing_) {
            report(ERROR_INSTALL_PACKAGE_REJECTED, L"An in-app update must use the installed folder and a newer version.");
            return;
        }
        if (!removing_) {
            originalBundle_ = canonicalSetupSourcePath(engineString(L"WixBundleOriginalSource"));
            if (!source_.file) source_ = pinFile(originalBundle_);
            if (!source_.file) {
                report(ERROR_INSTALL_PACKAGE_INVALID, tr(L"원본 설치 파일을 검증할 수 없습니다.", L"Could not verify the original setup file."));
                return;
            }
        }
        if (update_) {
            const auto previous = pinFile(root_ / programName);
            if (previous.file) previousExeHash_ = HashSetupFile(previous.file.get());
            if (!canonicalSha256(previousExeHash_)) { report(ERROR_INSTALL_PACKAGE_REJECTED, L"Could not verify the previous installation."); return; }
        }
        HRESULT hr = related_ ? S_OK : m_pEngine->SetVariableString(L"InstallFolder", root_.c_str(), FALSE);
        if (SUCCEEDED(hr) && !related_) hr = m_pEngine->SetVariableString(L"DesktopShortcut", shortcuts_.desktop ? L"1" : L"0", FALSE);
        if (SUCCEEDED(hr) && !related_) hr = m_pEngine->SetVariableString(L"StartMenuShortcut", shortcuts_.startMenu ? L"1" : L"0", FALSE);
        planned_ = BOOTSTRAPPER_ACTION_STATE_NONE;
        engineBusy_ = true;
        const auto action = removing_ ? BOOTSTRAPPER_ACTION_UNINSTALL : preparingReplacement_ ? BOOTSTRAPPER_ACTION_CACHE :
            repairing_ ? BOOTSTRAPPER_ACTION_REPAIR : BOOTSTRAPPER_ACTION_INSTALL;
        if (SUCCEEDED(hr)) hr = m_pEngine->Plan(action, BOOTSTRAPPER_SCOPE_PER_USER);
        if (FAILED(hr)) report(installerError(hr), tr(L"작업을 준비할 수 없습니다.", L"Could not prepare the package operation."));
    }

    void beginApply(HRESULT result) {
        engineBusy_ = false;
        if (cancellationRequested_ && !oldRemoved_) { report(ERROR_INSTALL_USEREXIT, nullptr); return; }
        const auto expected = removing_ ? BOOTSTRAPPER_ACTION_STATE_UNINSTALL : preparingReplacement_ ? BOOTSTRAPPER_ACTION_STATE_NONE :
            repairing_ ? BOOTSTRAPPER_ACTION_STATE_REPAIR : BOOTSTRAPPER_ACTION_STATE_INSTALL;
        if (FAILED(result) || (planned_ != expected && !(related_ && removing_ && planned_ == BOOTSTRAPPER_ACTION_STATE_NONE))) {
            report(FAILED(result) ? installerError(result) : ERROR_INSTALL_PACKAGE_REJECTED,
                   tr(L"요청한 작업을 시작할 수 없습니다.", L"Setup did not plan the requested operation."));
            return;
        }
        if (update_) {
            const auto shutdown = waitForUpdate(*update_, root_ / programName);
            updatePermitted_ = shutdown != UpdateShutdown::notPermitted;
            if (shutdown != UpdateShutdown::ready) {
                report(updatePermitted_ ? ERROR_INSTALL_FAILURE : ERROR_INSTALL_USEREXIT,
                       tr(L"실행 중인 DMeloper's Wallpaper HUD가 저장 후 정상 종료하지 않았습니다.",
                          L"The running DMeloper's Wallpaper HUD did not confirm a saved, normal shutdown."));
                return;
            }
        }
        orderlyUpdateShutdown_ = update_.has_value();
        if (!related_) {
            if (!gate_) gate_ = acquireMaintenanceGate(maintenanceRoot());
            const bool allowMissingExecutable = !update_ && (removing_ || repairing_);
            const auto now = registeredProduct(allowMissingExecutable ? InstalledExecutable::AllowMissing : InstalledExecutable::Required);
            if (!gate_ || !now || !sameApplication(*now, before_) || applicationRunning(root_ / programName) ||
                (before_.present && applicationRunning(before_.application.root / programName))) {
                report(ERROR_INSTALL_ALREADY_RUNNING, tr(L"DMeloper's Wallpaper HUD 또는 다른 설치 프로그램이 실행 중이거나 설치 상태가 변경됐습니다. 앱을 종료한 뒤 다시 시도하세요.",
                    L"DMeloper's Wallpaper HUD or another setup is running, or the installation changed. Close the app and try again."));
                return;
            }
            const bool atInstalledLocation = before_.present && equalsInsensitive(before_.application.root.native(), root_.native());
            if (!safeInstallLocation(root_, maintenanceRoot())) {
                failApply(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"선택한 설치 폴더를 사용할 수 없습니다.", L"The selected installation folder cannot be used."));
                return;
            }
            programParents_ = holdSetupDirectories(root_.parent_path(), !removing_);
            if ((root_.parent_path() != root_.root_path() && programParents_.empty()) ||
                !safeProgramSlot(root_, atInstalledLocation, allowMissingExecutable) || (!removing_ && !targetWritable())) {
                failApply(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"선택한 설치 폴더를 사용할 수 없습니다.",
                                                            L"The selected installation folder cannot be used."));
                return;
            }
            if (!safeShortcuts()) {
                failApply(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"같은 이름의 바로가기 위치나 소유권을 확인할 수 없습니다. 해당 바로가기를 확인한 뒤 다시 시도하세요.",
                    L"Setup could not verify the location or ownership of a shortcut with the same name. Check the shortcut and try again."));
                return;
            }
            if (removing_) {
                removal_ = CaptureInstalledRemoval();
                if (!removal_) {
                    report(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"이 설치의 사용자 프로필을 확인할 수 없습니다.", L"Could not verify which profile this installation owns."));
                    return;
                }
            }
        }
        if (!preparingReplacement_) staged_ = {};
        outcomePhase_ = OutcomePhase::applying;
        static_cast<void>(recordOutcome(OutcomeState::pending, outcomePhase_));
        applyStarted_ = true;
        everApplied_ = true;
        setProgress(0);
        const HRESULT hr = m_pEngine->Apply(window_);
        if (FAILED(hr)) failApply(installerError(hr), tr(L"설치 트랜잭션을 시작할 수 없습니다.", L"Could not start the installation transaction."));
    }

    bool targetWritable() {
        ULARGE_INTEGER available{};
        if (!GetDiskFreeSpaceExW(root_.root_path().c_str(), &available, nullptr, nullptr) || available.QuadPart < installedBytes_)
            return false;
        const auto probe = holdSetupDirectories(root_, true);
        return !probe.empty() && writableSetupDirectory(root_);
    }

    bool safeShortcut(const std::filesystem::path& shortcut, const wchar_t* name) {
        if (shortcut.empty() || !safeInstallLocation(shortcut.parent_path(), maintenanceRoot())) return false;
        const auto attributes = GetFileAttributesW(extendedSetupPath(shortcut).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
        }
        if (!before_.present || !pinFile(shortcut).file) return false;
        Microsoft::WRL::ComPtr<IShellLinkW> link;
        Microsoft::WRL::ComPtr<IPersistFile> file;
        wchar_t target[MAX_PATH]{}, arguments[MAX_PATH]{};
        return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
            SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Load(shortcut.c_str(), STGM_READ)) &&
            SUCCEEDED(link->GetPath(target, MAX_PATH, nullptr, SLGP_RAWPATH)) &&
            SUCCEEDED(link->GetArguments(arguments, MAX_PATH)) && arguments[0] == L'\0' &&
            equalsInsensitive(target, (before_.application.root / name).native());
    }

    bool safeShortcuts() {
        const auto desktop = setupKnownFolder(FOLDERID_Desktop);
        const auto programs = setupKnownFolder(FOLDERID_Programs);
        const std::wstring displayName = setupTitle;
        const bool hadDesktop = before_.present && before_.shortcuts.desktop;
        const bool hadMenu = before_.present && before_.shortcuts.startMenu;
        const bool brandedDesktop = (!removing_ && shortcuts_.desktop) || (hadDesktop && before_.brandedShortcuts);
        const bool brandedMenu = (!removing_ && shortcuts_.startMenu) || (hadMenu && before_.brandedShortcuts);
        const auto checkDesktop = [&](const std::wstring& label) {
            return !desktop.empty() && safeShortcut(desktop / (label + L".lnk"), programName);
        };
        const auto checkMenu = [&](const wchar_t* folder, const std::wstring& label) {
            const auto menu = programs / folder;
            return !programs.empty() && safeShortcut(menu / (label + L".lnk"), programName) &&
                safeShortcut(menu / (L"Uninstall " + label + L".lnk"), L"WallpaperHUDUninstall.exe");
        };
        if (hadDesktop && !before_.brandedShortcuts && !checkDesktop(installFolderName)) return false;
        if (hadMenu && !before_.brandedShortcuts && !checkMenu(installFolderName, L"Wallpaper HUD")) return false;
        if (brandedDesktop && !checkDesktop(displayName)) return false;
        return !brandedMenu || checkMenu(setupTitle, displayName);
    }

    static DWORD WINAPI waitForPreviousRemoval(void* context) {
        auto& self = *static_cast<WallpaperHudBootstrapper*>(context);
        DWORD result = ERROR_INSTALL_FAILURE;
        if (WaitForSingleObject(self.previousRemovalProcess_.get(), INFINITE) == WAIT_OBJECT_0)
            GetExitCodeProcess(self.previousRemovalProcess_.get(), &result);
        PostMessageW(self.window_, replacementMessage, result, 0);
        return 0;
    }

    void removePrevious() {
        const auto local = setupKnownFolder(FOLDERID_LocalAppData);
        const auto cached = local / L"Package Cache" / (L"HUD-" + candidatePackage_) / L"application.msi";
        const auto installed = registeredProduct();
        staged_ = pinFile(cached);
        if (local.empty() || !gate_ || !staged_.file || HashSetupFile(staged_.file.get()) != candidateMsiHash_ ||
            !pinnedMsiIdentity(cached, candidateCode_, candidatePackage_) ||
            !installed || !sameApplication(*installed, before_) || !targetWritable() ||
            applicationRunning(before_.application.root / programName)) {
            report(ERROR_INSTALL_PACKAGE_REJECTED, tr(L"새 설치 파일 또는 이전 설치를 확인할 수 없습니다. 이전 설치는 보존했습니다.",
                L"The new package or previous installation could not be verified. The previous installation was kept."));
            return;
        }
        // The verified cached Burn executable acquires the same gate while removing its own MSI.
        restoreStartup_ = HasInstalledStartupShortcut(before_.application);
        // The original bundle still pins the MSI bytes during a move of this exact package.
        // Its uninstaller may remove that package's cache entry.
        if (before_.application.packageCode == candidatePackage_) staged_ = {};
        gate_.reset();
        HANDLE process{};
        const DWORD result = StartInstalledUninstallerForReplacement(before_.application, &process);
        if (result != ERROR_SUCCESS) {
            report(result, tr(L"이전 설치의 검증된 제거 프로그램을 열 수 없습니다.", L"Could not open the verified previous installer."));
            return;
        }
        previousRemovalProcess_ = SetupHandle(process);
        wizard_.setCancelEnabled(false);
        if (interactive_) wizard_.setProgress(40, tr(L"이전 설치 제거 중…", L"Removing the previous installation…"));
        previousRemovalThread_ = SetupHandle(CreateThread(nullptr, 0, waitForPreviousRemoval, this, 0, nullptr));
        if (!previousRemovalThread_) {
            WaitForSingleObject(process, INFINITE);
            DWORD removalResult = ERROR_INSTALL_FAILURE;
            GetExitCodeProcess(process, &removalResult);
            previousRemoved(removalResult);
        }
    }

    void previousRemoved(DWORD result) {
        previousRemovalProcess_.reset();
        previousRemovalThread_.reset();
        gate_ = acquireMaintenanceGate(maintenanceRoot());
        const auto now = registeredProduct();
        oldRemoved_ = now && !now->present && msiAbsent(before_.application.productCode) &&
            applicationAbsent(before_.application.root);
        if (result == ERROR_SUCCESS_REBOOT_REQUIRED) {
            report(result, tr(L"이전 설치를 제거했습니다. Windows를 다시 시작한 뒤 설치 프로그램을 실행하세요. 개인 데이터는 그대로 있습니다.",
                L"The previous installation was removed. Restart Windows, then run setup again. Your personal data was kept."));
            return;
        }
        if (result != ERROR_SUCCESS || !gate_ || !oldRemoved_) {
            report(result == ERROR_SUCCESS ? ERROR_INSTALL_FAILURE : result,
                   tr(L"이전 설치의 제거를 확인하지 못했습니다.", L"Setup could not confirm removal of the previous installation."));
            return;
        }
        if (interactive_) wizard_.setProgress(66, tr(L"새 설치 준비 중…", L"Preparing the new installation…"));
        beginDetection(true);
    }

    static bool recordRecommendedAssets(bool selected) {
        HKEY key{};
        if (RegCreateKeyExW(HKEY_CURRENT_USER, installRegistry, 0, nullptr, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS) return false;
        const wchar_t* value = selected ? L"1" : L"0";
        const bool written = RegSetValueExW(key, L"RecommendedAssets", 0, REG_SZ, reinterpret_cast<const BYTE*>(value), 2 * sizeof(wchar_t)) == ERROR_SUCCESS;
        RegCloseKey(key);
        return written;
    }

    static void clearRecommendedAssets() {
        HKEY key{};
        if (RegOpenKeyExW(HKEY_CURRENT_USER, installRegistry, 0, KEY_SET_VALUE | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return;
        RegDeleteValueW(key, L"RecommendedAssets");
        RegCloseKey(key);
    }

    bool launchApp(const ReadLease& verified) {
        if (!verified.file) return false;
        const auto app = root_ / programName;
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        const BOOL started = CreateProcessW(app.c_str(), nullptr, nullptr, nullptr, FALSE, 0, nullptr, root_.c_str(), &startup, &process);
        if (started) { CloseHandle(process.hThread); CloseHandle(process.hProcess); }
        return started != FALSE;
    }

    void failApply(DWORD status, const wchar_t* message) {
        if (orderlyUpdateShutdown_ && gate_) {
            const auto installed = registeredProduct();
            const auto previous = pinFile(root_ / programName);
            if (installed && sameApplication(*installed, before_) &&
                previous.file && HashSetupFile(previous.file.get()) == previousExeHash_) {
                const bool recorded = recordFailure(status);
                if (recorded) {
                    gate_.reset();
                    if (launchApp(previous))
                        message = tr(L"업데이트를 완료하지 못해 검증된 이전 버전을 다시 열었습니다.",
                                     L"The update did not complete. The verified previous version was reopened.");
                }
                report(status, message, recorded);
                return;
            }
        }
        report(status, message);
    }

    void complete(HRESULT result, bool restart) {
        applyStarted_ = false;
        if (FAILED(result)) {
            failApply(installerError(result), tr(L"작업을 완료하지 못했습니다. 자세한 내용은 설치 로그를 확인하세요.",
                                               L"Setup did not complete. Check the setup log for details."));
            return;
        }
        if (preparingReplacement_) {
            if (cancellationRequested_) { report(ERROR_INSTALL_USEREXIT, nullptr); return; }
            if (restart) {
                report(ERROR_SUCCESS_REBOOT_REQUIRED, tr(L"Windows를 다시 시작한 뒤 설치 프로그램을 실행하세요. 이전 설치는 보존했습니다.",
                    L"Restart Windows, then run setup again. The previous installation was kept."));
                return;
            }
            removePrevious();
            return;
        }
        if (related_) { report(restart ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS, nullptr); return; }
        const auto installed = registeredProduct();
        if (removing_) {
            if (!installed || installed->present || !msiAbsent(before_.application.productCode) || !applicationAbsent(root_)) {
                report(ERROR_INSTALL_FAILURE, tr(L"DMeloper's Wallpaper HUD 제거를 확인하지 못했습니다. 프로필은 보존했습니다.",
                                                 L"Setup could not confirm removal of DMeloper's Wallpaper HUD. Your profile was kept."));
                return;
            }
            clearRecommendedAssets();
            const auto gateHeld = [&] { return static_cast<bool>(gate_); };
            const bool startupClean = !removal_ || restart || RemoveInstalledStartupShortcut(*removal_, gateHeld);
            if (removal_ && purge_ && !restart) {
                const auto purgeStatus = PurgeRemovedInstalledProfile(*removal_, true, ResolveInstalledSetupProfile, gateHeld);
                if (purgeStatus != PurgeStatus::Removed) {
                    report(ERROR_INSTALL_FAILURE, tr(L"DMeloper's Wallpaper HUD는 제거됐지만 프로필을 모두 삭제하지 못했습니다.",
                                                     L"DMeloper's Wallpaper HUD was removed. Setup could not finish deleting the profile."));
                    return;
                }
            }
            if (!startupClean) {
                report(ERROR_SUCCESS, tr(L"DMeloper's Wallpaper HUD는 제거됐지만 Windows 시작 바로가기를 정리하지 못했습니다.",
                                         L"DMeloper's Wallpaper HUD was removed. Setup could not clear its Windows startup shortcut."));
                return;
            }
            report(restart ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS,
                   restart ? tr(L"제거를 완료하려면 Windows를 다시 시작하세요. 프로필은 보존했습니다.",
                                L"Restart Windows to finish removal. Your DMeloper's Wallpaper HUD profile was kept.") :
                   purge_ ? tr(L"DMeloper's Wallpaper HUD와 선택한 사용자 프로필을 삭제했습니다.", L"DMeloper's Wallpaper HUD and the selected profile were removed.") :
                            tr(L"DMeloper's Wallpaper HUD를 제거했습니다. 사용자 프로필은 보존했습니다.", L"DMeloper's Wallpaper HUD was removed. Your profile was kept."));
            return;
        }
        outcomePhase_ = OutcomePhase::registration;
        static_cast<void>(recordOutcome(OutcomeState::pending, outcomePhase_));
        const auto app = pinFile(root_ / programName);
        if (!installed || !installed->present || installed->application.productCode != candidateCode_ ||
            installed->application.packageCode != candidatePackage_ || installed->application.version != setupVersion ||
            !equalsInsensitive(installed->application.root.native(), root_.native()) || installed->shortcuts != shortcuts_ ||
            !app.file || HashSetupFile(app.file.get()) != candidateExeHash_) {
            failApply(ERROR_INSTALL_FAILURE, tr(L"새 설치를 검증할 수 없습니다.", L"Setup could not verify the new installation."));
            return;
        }
        if (RememberInstalledUninstaller(engineString(L"WixBundleProviderKey"), originalBundle_) != ERROR_SUCCESS) {
            failApply(ERROR_INSTALL_FAILURE, tr(L"설치는 끝났지만 제거 바로가기에 연결된 설치 파일을 확인하지 못했습니다.",
                                                L"Setup installed DMeloper's Wallpaper HUD but could not verify the cached uninstaller."));
            return;
        }
        installVerified_ = true;
        const bool startupRestored = !restoreStartup_ || RestoreRelocatedStartupShortcut(root_);
        const bool recorded = recordOutcome(OutcomeState::succeeded, OutcomePhase::complete);
        gate_.reset();
        if (restart) {
            wizard_.setRunSelected(false);
            report(ERROR_SUCCESS_REBOOT_REQUIRED, tr(L"DMeloper's Wallpaper HUD를 설치했습니다. Windows를 다시 시작한 뒤 앱을 여세요.",
                                                     L"DMeloper's Wallpaper HUD was installed. Restart Windows before opening it."), recorded);
            return;
        }
        if (!recorded) {
            report(ERROR_SUCCESS, tr(L"DMeloper's Wallpaper HUD를 설치했습니다. 앱을 직접 여세요.",
                                     L"DMeloper's Wallpaper HUD was installed. Open the app manually."), recorded);
            return;
        }
        if (update_ && !launchApp(app)) {
            outcomePhase_ = OutcomePhase::restart;
            report(ERROR_INSTALL_FAILURE, tr(L"DMeloper's Wallpaper HUD를 설치했습니다. 설치 폴더에서 WallpaperHUD.exe를 직접 실행하세요.",
                                              L"DMeloper's Wallpaper HUD was installed. Open WallpaperHUD.exe in the installation folder."));
            return;
        }
        allowRun_ = true;
        report(ERROR_SUCCESS, startupRestored ? nullptr :
            tr(L"설치를 마쳤습니다. Windows 자동 실행 바로가기는 환경 설정에서 다시 만들어 주세요.",
               L"Setup completed. Turn Windows startup on again in DMeloper's Wallpaper HUD Settings to restore its shortcut."));
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            const auto data = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data->lpCreateParams));
        }
        const auto self = reinterpret_cast<WallpaperHudBootstrapper*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        try {
            LRESULT handled{};
            if (self->interactive_ && self->wizard_.handleMessage(message, wParam, lParam, handled)) return handled;
            switch (message) {
            case startMessage: self->beginDetection(); return 0;
            case detectMessage: self->detected(static_cast<HRESULT>(lParam)); return 0;
            case planMessage: self->beginApply(static_cast<HRESULT>(lParam)); return 0;
            case applyMessage: self->complete(static_cast<HRESULT>(lParam), wParam != BOOTSTRAPPER_APPLY_RESTART_NONE); return 0;
            case progressMessage: self->setProgress(static_cast<unsigned>(wParam)); return 0;
            case replacementMessage: self->previousRemoved(static_cast<DWORD>(wParam)); return 0;
            case WM_COMMAND:
                if (!self->interactive_) return 0;
                if (LOWORD(wParam) == SetupWizard::webViewId && self->page_ == WizardPage::finish) {
                    if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open",
                        L"https://developer.microsoft.com/microsoft-edge/webview2/#download-section",
                        nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                        MessageBoxW(window, self->tr(L"Microsoft 다운로드 페이지를 열 수 없습니다.",
                                                   L"Could not open Microsoft's download page."), setupTitle, MB_OK | MB_ICONWARNING);
                    return 0;
                }
                if (LOWORD(wParam) == SetupWizard::cancelId) { self->requestCancellation(); return 0; }
                if (LOWORD(wParam) == SetupWizard::nextId) { self->advance(); return 0; }
                if (LOWORD(wParam) == SetupWizard::backId) { self->back(); return 0; }
                if (LOWORD(wParam) == SetupWizard::browseId) { self->browseLocation(); return 0; }
                if (LOWORD(wParam) == SetupWizard::pathId && HIWORD(wParam) == EN_CHANGE &&
                    self->page_ == WizardPage::location) self->setAvailableSpace();
                return DefWindowProcW(window, message, wParam, lParam);
            case WM_CLOSE: self->requestCancellation(); return 0;
            case WM_DESTROY: PostQuitMessage(0); return 0;
            default: return DefWindowProcW(window, message, wParam, lParam);
            }
        } catch (...) {
            self->report(ERROR_INSTALL_FAILURE, self->tr(L"현재 사용자의 설치 상태를 확인할 수 없습니다.",
                                                        L"Setup could not read the current user's installation state."));
            return 0;
        }
    }

    static DWORD WINAPI runWindow(void* context) {
        auto& self = *static_cast<WallpaperHudBootstrapper*>(context);
        const auto instance = GetModuleHandleW(nullptr);
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        self.korean_ = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
        WNDCLASSW layout{};
        layout.hInstance = instance;
        layout.lpfnWndProc = windowProc;
        layout.lpszClassName = L"DMeloper.WallpaperHUD.Setup.Window";
        layout.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        layout.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        constexpr DWORD exStyle = WS_EX_CONTROLPARENT;
        const UINT dpi = GetDpiForSystem();
        RECT frame{0, 0, MulDiv(SetupWizard::widthDip, static_cast<int>(dpi), 96),
                        MulDiv(SetupWizard::heightDip, static_cast<int>(dpi), 96)};
        RECT workArea{};
        AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, dpi);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        const int width = frame.right - frame.left;
        const int height = frame.bottom - frame.top;
        if (SUCCEEDED(com) && RegisterClassW(&layout))
            self.window_ = CreateWindowExW(exStyle, layout.lpszClassName, setupTitle, style,
                (workArea.left + workArea.right - width) / 2, (workArea.top + workArea.bottom - height) / 2,
                width, height, nullptr, nullptr, instance, &self);
        if (self.window_ && self.interactive_ && !self.wizard_.create(self.window_, self.removing_, self.korean_)) {
            DestroyWindow(self.window_);
            self.window_ = nullptr;
        }
        SetEvent(self.ready_.get());
        if (!self.window_) {
            if (SUCCEEDED(com)) CoUninitialize();
            return 0;
        }
        PostMessageW(self.window_, startMessage, 0, 0);
        MSG message{};
        while (GetMessageW(&message, nullptr, 0, 0) > 0) {
            if (self.interactive_ && self.wizard_.dialogMessage(message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        CoUninitialize();
        self.m_pEngine->Quit(self.status_);
        return 0;
    }
};

} // namespace
} // namespace hud::setup

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    auto* app = new hud::setup::WallpaperHudBootstrapper();
    const HRESULT hr = BootstrapperApplicationRun(app);
    app->Release();
    return FAILED(hr) ? static_cast<int>(hr) : 0;
}
