#include "app_update.hpp"

#include "content/release_transport.hpp"
#include "native/profile_transaction.hpp"
#include "update_outcome.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

namespace hud::app_update {
namespace {

namespace release = hud::content::release;
using namespace std::chrono_literals;

class Handle {
public:
    explicit Handle(HANDLE handle = nullptr) noexcept : handle_(handle) {}
    ~Handle() { if (*this) CloseHandle(handle_); }
    Handle(Handle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        Handle previous(std::exchange(handle_, std::exchange(other.handle_, nullptr)));
        return *this;
    }
    explicit operator bool() const noexcept { return handle_ && handle_ != INVALID_HANDLE_VALUE; }
    HANDLE get() const noexcept { return handle_; }

private:
    HANDLE handle_;
};

[[noreturn]] void fail(Error error) { throw Failure{error}; }

[[noreturn]] void failHandoff(HandoffFailure stage, std::optional<std::uint32_t> nativeCode = {}) {
    throw Failure{Error::handoff, stage, nativeCode};
}

Error transportError(const release::Error& error) noexcept {
    switch (error.code()) {
    case release::ErrorCode::Cancelled: return Error::canceled;
    case release::ErrorCode::Integrity: return Error::integrity;
    case release::ErrorCode::FileSystem: return Error::staging;
    default: return Error::transport;
    }
}

void checkCanceled(const std::function<bool()>& canceled) {
    if (canceled && canceled()) fail(Error::canceled);
}

std::wstring nonce() {
    std::array<UCHAR, 16> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        fail(Error::handoff);
    constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring result;
    result.reserve(bytes.size() * 2);
    for (auto byte : bytes) {
        result.push_back(digits[byte >> 4]);
        result.push_back(digits[byte & 15]);
    }
    return result;
}

bool regularFile(HANDLE file) {
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    return GetFileType(file) == FILE_TYPE_DISK &&
        GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof(attributes)) &&
        !(attributes.FileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

Handle exclusiveFile(const std::filesystem::path& path, Error error) {
    Handle file(CreateFileW(profile_detail::ioPath(path).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        if (const auto reason = GetLastError(); reason == ERROR_SHARING_VIOLATION || reason == ERROR_LOCK_VIOLATION) fail(Error::busy);
        fail(error);
    }
    if (!regularFile(file.get())) fail(error);
    return file;
}

std::optional<std::string> readOwnedFile(const std::filesystem::path& path, std::size_t maximum) {
    Handle file(CreateFileW(profile_detail::ioPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return {};
        fail(Error::stateUnavailable);
    }
    LARGE_INTEGER size{};
    if (!regularFile(file.get()) || !GetFileSizeEx(file.get(), &size) || size.QuadPart < 1 ||
        size.QuadPart > static_cast<LONGLONG>(maximum)) fail(Error::stateUnavailable);
    std::string bytes(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD count{};
    if (!ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) || count != bytes.size())
        fail(Error::stateUnavailable);
    return bytes;
}

constexpr auto watermarkName = L"accepted-feed-github.json";

std::optional<Watermark> readWatermark(const Policy& policy, const std::filesystem::path& path) {
    auto bytes = readOwnedFile(path, maxFeedBytes);
    if (!bytes) return {};
    try {
        return Watermark{parseFeed(*bytes, policy), std::move(*bytes)};
    } catch (const Failure&) {
        fail(Error::stateUnavailable);
    }
}

void writeOwnedFile(const std::filesystem::path& path, std::string_view bytes) {
    const auto temporary = profile_detail::ioPath(path.parent_path() / (path.filename().wstring() + L'.' + nonce() + L".tmp"));
    bool written{};
    {
        Handle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file) fail(Error::stateUnavailable);
        DWORD count{};
        written = WriteFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr) &&
            count == bytes.size() && FlushFileBuffers(file.get());
    }
    if (!written || !MoveFileExW(temporary.c_str(), profile_detail::ioPath(path).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        fail(Error::stateUnavailable);
    }
}

std::filesystem::path registeredDirectory(Channel channel) {
    std::wstring value(32768, L'\0');
    DWORD count = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, installedRegistrationKey(channel), L"InstallLocation", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY,
        nullptr, value.data(), &count) != ERROR_SUCCESS || count < 2 * sizeof(wchar_t) || count % sizeof(wchar_t)) fail(Error::notInstalled);
    value.resize(count / sizeof(wchar_t) - 1);
    if (value.find(L'\0') != std::wstring::npos) fail(Error::notInstalled);
    return value;
}

std::wstring imagePath() {
    std::wstring path(32768, L'\0');
    DWORD count = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(GetCurrentProcess(), 0, path.data(), &count)) fail(Error::notInstalled);
    path.resize(count);
    return path;
}

bool samePath(const std::filesystem::path& left, const std::filesystem::path& right) {
    const auto a = profile_detail::normalized(left);
    const auto b = profile_detail::normalized(right);
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

void requireRunningInstalledApplication(Channel channel) {
    try {
        release::PinnedDirectory registration(registeredDirectory(channel));
        const auto executable = registration.path() / L"WallpaperHUD.exe";
        Handle file(CreateFileW(profile_detail::ioPath(executable).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!file || !regularFile(file.get()) || !samePath(executable, imagePath())) fail(Error::notInstalled);
    } catch (const release::Error&) {
        fail(Error::notInstalled);
    }
}

constexpr std::size_t stageNameBytes = 36;
constexpr std::size_t stageReceiptBytes = stageNameBytes + sizeof(FILE_ID_INFO);

bool stageName(std::string_view value) {
    return value.size() == stageNameBytes && value.ends_with(".exe") &&
        std::all_of(value.begin(), value.begin() + 32, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

FILE_ID_INFO fileIdentity(HANDLE file) {
    FILE_ID_INFO identity{};
    if (!regularFile(file) || !GetFileInformationByHandleEx(file, FileIdInfo, &identity, sizeof(identity))) fail(Error::staging);
    return identity;
}

void verifyAndRememberStage(const std::filesystem::path& receipt, const std::filesystem::path& staging,
    const std::filesystem::path& path, const Asset& asset, const Transfer& transfer) {
    auto name = path.filename().string();
    if (!stageName(name) || !samePath(staging, path.parent_path())) fail(Error::staging);
    const Handle file(CreateFileW(profile_detail::ioPath(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file) fail(Error::staging);
    const auto identity = fileIdentity(file.get());
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.get(), &size)) fail(Error::staging);
    if (size.QuadPart < 0 || static_cast<std::uint64_t>(size.QuadPart) != asset.sizeBytes) fail(Error::integrity);
    try {
        profile_detail::Digest digest;
        std::array<char, 64 * 1024> buffer{};
        auto remaining = asset.sizeBytes;
        while (remaining) {
            checkCanceled(transfer.canceled);
            const auto amount = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
            DWORD read{};
            if (!ReadFile(file.get(), buffer.data(), amount, &read, nullptr)) fail(Error::staging);
            if (read != amount) fail(Error::integrity);
            digest.add(buffer.data(), read);
            remaining -= read;
        }
        if (digest.finish() != asset.sha256) fail(Error::integrity);
    } catch (HRESULT) {
        fail(Error::integrity);
    }
    checkCanceled(transfer.canceled);
    name.append(reinterpret_cast<const char*>(&identity), sizeof(identity));
    writeOwnedFile(receipt, name);
}

// The app can exit while Burn still pins the source EXE. Retry deletion on the
// next check/attempt only for the recorded original, after obtaining write/delete
// exclusion. The source or an unexpected replacement is never deleted by name.
void collectPreviousStage(const std::filesystem::path& receipt, const std::filesystem::path& staging) {
    const auto stored = readOwnedFile(receipt, stageReceiptBytes);
    if (!stored) return;
    const auto name = std::string_view(*stored).substr(0, stageNameBytes);
    if (stored->size() != stageReceiptBytes || !stageName(name)) fail(Error::stateUnavailable);
    release::PinnedDirectory directory(staging, true);
    const auto path = profile_detail::ioPath(directory.path() / std::wstring(name.begin(), name.end()));
    const Handle file(CreateFileW(path.c_str(), DELETE | FILE_READ_ATTRIBUTES, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (file) {
        const auto identity = fileIdentity(file.get());
        if (std::memcmp(&identity, stored->data() + stageNameBytes, sizeof(identity)) == 0) {
            FILE_DISPOSITION_INFO removal{TRUE};
            if (!SetFileInformationByHandle(file.get(), FileDispositionInfo, &removal, sizeof(removal))) fail(Error::staging);
        }
    } else if (const auto error = GetLastError(); error != ERROR_FILE_NOT_FOUND) {
        fail(error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ? Error::busy : Error::staging);
    }
    if (!DeleteFileW(profile_detail::ioPath(receipt).c_str())) fail(Error::stateUnavailable);
}

class EventSecurity {
public:
    EventSecurity() {
        HANDLE token{};
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) fail(Error::handoff);
        Handle owner(token);
        DWORD bytes{};
        GetTokenInformation(owner.get(), TokenUser, nullptr, 0, &bytes);
        if (!bytes) fail(Error::handoff);
        std::vector<unsigned char> buffer(bytes);
        if (!GetTokenInformation(owner.get(), TokenUser, buffer.data(), bytes, &bytes)) fail(Error::handoff);
        const auto* account = reinterpret_cast<const TOKEN_USER*>(buffer.data());
        LPWSTR sid{};
        if (!ConvertSidToStringSidW(account->User.Sid, &sid)) fail(Error::handoff);
        const auto releaseLocal = [](void* pointer) { if (pointer) LocalFree(pointer); };
        const std::unique_ptr<wchar_t, decltype(releaseLocal)> ownedSid(sid, releaseLocal);
        const auto sddl = std::wstring(L"D:P(A;;GA;;;") + sid + L')';
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor_, nullptr))
            fail(Error::handoff);
    }
    ~EventSecurity() { if (descriptor_) LocalFree(descriptor_); }
    EventSecurity(const EventSecurity&) = delete;
    EventSecurity& operator=(const EventSecurity&) = delete;

    Handle event(const std::wstring& name) const {
        SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), descriptor_, FALSE};
        Handle handle(CreateEventW(&security, TRUE, FALSE, name.c_str()));
        if (!handle || GetLastError() == ERROR_ALREADY_EXISTS) fail(Error::handoff);
        return handle;
    }

private:
    PSECURITY_DESCRIPTOR descriptor_{};
};

std::uint64_t creationTime() {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) fail(Error::handoff);
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

} // namespace

bool isRunningInstalledApplication(Channel channel) noexcept {
    try {
        requireRunningInstalledApplication(channel);
        return true;
    } catch (...) { return false; }
}

struct StagedUpdate::Impl {
    Watermark watermark;
    release::VerifiedDownload download;
};

struct Handoff::Impl {
    Impl(release::PinnedDirectory directory, Handle attemptLock, Handle watermarkLock, release::VerifiedDownload download,
         std::wstring request, std::wstring version)
        : directory(std::move(directory)), attemptLock(std::move(attemptLock)), watermarkLock(std::move(watermarkLock)),
          download(std::move(download)), localRoot(this->directory.path().parent_path()), request(std::move(request)),
          version(std::move(version)) {}

    ~Impl() {
        if (cancel && !permitted) SetEvent(cancel.get());
    }

    release::PinnedDirectory directory;
    Handle attemptLock, watermarkLock;
    release::VerifiedDownload download;
    std::filesystem::path localRoot;
    std::wstring request, version;
    Handle ready, permit, cancel, child;
    std::mutex mutex;
    bool receivedReady{}, permitted{};
};

Candidate::Candidate(Watermark watermark) : watermark_(std::move(watermark)) {}
StagedUpdate::StagedUpdate(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
StagedUpdate::~StagedUpdate() = default;
StagedUpdate::StagedUpdate(StagedUpdate&&) noexcept = default;
StagedUpdate& StagedUpdate::operator=(StagedUpdate&&) noexcept = default;
Handoff::Handoff(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Handoff::~Handoff() = default;
Handoff::Handoff(Handoff&&) noexcept = default;
Handoff& Handoff::operator=(Handoff&&) noexcept = default;

void Handoff::waitReady(std::chrono::milliseconds timeout, const std::function<bool()>& canceled) {
    if (!impl_ || timeout <= 0ms || timeout > 2min) fail(Error::handoff);
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    HANDLE waits[]{impl_->cancel.get(), impl_->child.get(), impl_->ready.get()};
    for (;;) {
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (canceled && canceled()) { cancel(); fail(Error::canceled); }
        if (remaining <= 0ms) { cancel(); failHandoff(HandoffFailure::readyTimeout); }
        const auto result = WaitForMultipleObjects(3, waits, FALSE, static_cast<DWORD>(std::min(remaining, 100ms).count()));
        if (result == WAIT_TIMEOUT) continue;
        if (result == WAIT_OBJECT_0) fail(Error::canceled);
        if (result == WAIT_OBJECT_0 + 1) {
            DWORD exitCode{};
            const bool readExitCode = GetExitCodeProcess(impl_->child.get(), &exitCode) != FALSE;
            cancel();
            failHandoff(HandoffFailure::setupExited, readExitCode ? std::optional<std::uint32_t>{exitCode} : std::nullopt);
        }
        if (result != WAIT_OBJECT_0 + 2) {
            const auto error = GetLastError();
            cancel();
            failHandoff(HandoffFailure::waitError, error);
        }
        std::lock_guard lock(impl_->mutex);
        if (WaitForSingleObject(impl_->cancel.get(), 0) != WAIT_TIMEOUT) fail(Error::canceled);
        impl_->receivedReady = true;
        return;
    }
}

bool Handoff::permitAfterDurableSave() noexcept {
    if (!impl_) return false;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->receivedReady || impl_->permitted || WaitForSingleObject(impl_->cancel.get(), 0) != WAIT_TIMEOUT ||
        WaitForSingleObject(impl_->child.get(), 0) != WAIT_TIMEOUT) return false;
    if (!update_outcome::markPending(impl_->localRoot, impl_->request, impl_->version)) return false;
    if (WaitForSingleObject(impl_->cancel.get(), 0) != WAIT_TIMEOUT || WaitForSingleObject(impl_->child.get(), 0) != WAIT_TIMEOUT ||
        !SetEvent(impl_->permit.get())) {
        static_cast<void>(update_outcome::recordResult(impl_->localRoot, impl_->request, impl_->version,
            update_outcome::State::canceled, update_outcome::Phase::planning));
        return false;
    }
    impl_->permitted = true;
    return true;
}

bool Handoff::canceled() const noexcept {
    return impl_ && WaitForSingleObject(impl_->cancel.get(), 0) == WAIT_OBJECT_0;
}

void Handoff::cancel() noexcept {
    if (!impl_) return;
    std::lock_guard lock(impl_->mutex);
    if (!impl_->permitted) SetEvent(impl_->cancel.get());
}

Service::Service(Policy policy, Version installed, std::filesystem::path releaseRoot, std::filesystem::path cacheRoot)
    : policy_(std::move(policy)), installed_(installed) {
    const auto name = policy_.channel == Channel::stable ? L"app-update" : L"app-update-test";
    root_ = std::move(releaseRoot) / name;
    cache_ = std::move(cacheRoot) / name;
}

void Service::requireInstalled() const {
    if (!configured(policy_)) fail(Error::disabled);
    if (!parseVersion(versionText(installed_)) || !root_.is_absolute() || !cache_.is_absolute()) fail(Error::notInstalled);
    requireRunningInstalledApplication(policy_.channel);
}

Watermark Service::refresh(const Transfer& transfer) const try {
    requireInstalled();
    checkCanceled(transfer.canceled);
    auto payload = release::fetchGitHubAppUpdate(policy_.repositoryId, {}, {maxFeedBytes, feedTransferTimeout, transfer.canceled});
    const Watermark current{parseFeed(payload, policy_), std::move(payload)};
    if (!current.feed.withdrawn) {
        const auto metadata = release::fetchGitHubAppUpdate(policy_.repositoryId, current.feed.tag,
            {maxReleaseMetadataBytes, feedTransferTimeout, transfer.canceled});
        verifyGitHubRelease(metadata, policy_, current.feed);
    }
    checkCanceled(transfer.canceled);
    release::PinnedDirectory directory(root_, true);
    const auto lock = exclusiveFile(directory.path() / L"accepted-feed.lock", Error::stateUnavailable);
    const auto path = directory.path() / watermarkName;
    const auto previous = readWatermark(policy_, path);
    if (advanceWatermark(previous ? &*previous : nullptr, current)) writeOwnedFile(path, current.payload);
    return current;
} catch (const release::Error& error) {
    fail(transportError(error));
}

std::optional<Candidate> Service::check(const Transfer& transfer) const {
    auto current = refresh(transfer);
    try {
        const release::PinnedDirectory directory(root_);
        const auto attempt = exclusiveFile(directory.path() / L"handoff.lock", Error::handoff);
        collectPreviousStage(directory.path() / L"handoff-stage.bin", cache_ / L"staging");
    } catch (const Failure&) {
        // Stage cleanup is retried before dispatching the next installer.
    } catch (const release::Error&) {
        // A missing, busy or invalid cache must not suppress availability.
    }
    if (current.feed.withdrawn || current.feed.version <= installed_) return {};
    return Candidate(std::move(current));
}

StagedUpdate Service::stage(const Candidate& candidate, const Transfer& transfer) const try {
    auto current = refresh(transfer);
    if (current.feed.withdrawn || current.feed.version <= installed_ || current.payload != candidate.watermark_.payload)
        fail(Error::candidateChanged);
    const release::PinnedDirectory staging(cache_ / L"staging", true);
    auto download = release::downloadGitHubRelease(policy_.repository, candidateUrl(policy_, current.feed), staging.path(),
        ".exe", current.feed.asset.sizeBytes, current.feed.asset.sha256,
        {maxInstallerBytes, installerTransferTimeout, transfer.canceled, transfer.progress});
    checkCanceled(transfer.canceled);
    return StagedUpdate(std::make_unique<StagedUpdate::Impl>(std::move(current), std::move(download)));
} catch (const release::Error& error) {
    fail(transportError(error));
}

Handoff Service::prepareHandoff(StagedUpdate&& staged, const Transfer& transfer) const try {
    requireInstalled();
    if (!staged.impl_) fail(Error::staging);
    release::PinnedDirectory directory(root_, true);
    auto attempt = exclusiveFile(directory.path() / L"handoff.lock", Error::handoff);
    const auto receipt = directory.path() / L"handoff-stage.bin";
    const auto staging = cache_ / L"staging";
    collectPreviousStage(receipt, staging);
    const auto current = refresh(transfer);
    if (current.feed.withdrawn || current.feed.version <= installed_ || current.payload != staged.impl_->watermark.payload)
        fail(Error::candidateChanged);
    if (staged.impl_->download.size() != current.feed.asset.sizeBytes) fail(Error::integrity);
    // Keep acceptance serialized from this final validation through the decision
    // to permit normal exit. A racing check cannot publish a newer local
    // watermark or withdrawal while an older candidate is being handed off.
    auto watermarkLock = exclusiveFile(directory.path() / L"accepted-feed.lock", Error::stateUnavailable);
    const auto accepted = readWatermark(policy_, directory.path() / watermarkName);
    if (!accepted || accepted->payload != current.payload) fail(Error::candidateChanged);
    checkCanceled(transfer.canceled);
    verifyAndRememberStage(receipt, staging, staged.impl_->download.path(), current.feed.asset, transfer);

    const auto request = nonce();
    const auto version = versionText(current.feed.version);
    auto impl = std::make_unique<Handoff::Impl>(std::move(directory), std::move(attempt), std::move(watermarkLock),
        std::move(staged.impl_->download), request, std::wstring(version.begin(), version.end()));
    staged.impl_.reset();
    const auto pid = std::to_wstring(GetCurrentProcessId());
    const auto created = std::to_wstring(creationTime());
    const auto prefix = L"Local\\DMeloper.WallpaperHUD.Update.v1." + pid + L'.' + created + L'.' + request;
    const EventSecurity security;
    impl->ready = security.event(prefix + L".Ready");
    impl->permit = security.event(prefix + L".Permit");
    impl->cancel = security.event(prefix + L".Cancel");

    const auto executable = profile_detail::ioPath(impl->download.path());
    auto arguments = L'"' + executable.native() + L"\" --hud-update --hud-parent-pid " + pid +
        L" --hud-parent-created " + created + L" --hud-attempt " + request;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    checkCanceled(transfer.canceled);
    if (transfer.startingInstaller) transfer.startingInstaller();
    if (!CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
        executable.parent_path().c_str(), &startup, &process)) failHandoff(HandoffFailure::launch, GetLastError());
    const Handle thread(process.hThread);
    impl->child = Handle(process.hProcess);
    return Handoff(std::move(impl));
} catch (const release::Error& error) {
    fail(transportError(error));
}

} // namespace hud::app_update
