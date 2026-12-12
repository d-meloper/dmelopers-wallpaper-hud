#include "content/release_transport.hpp"

#include "native/domains/persistence/profile_paths.hpp"
#include "third_party/nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <vector>

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

extern "C" int hud_minisign_verify_bytes(const char*, std::size_t, const char*, std::size_t, const char*, std::size_t);
extern "C" int hud_minisign_verify_stream(const char*, std::size_t, const char*, std::size_t,
    void*, std::intptr_t (*)(void*, unsigned char*, std::size_t));

namespace hud::content::release {
namespace {

using Path = std::filesystem::path;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr std::size_t readBlockSize = 64 * 1024;
constexpr std::size_t maxTextBytes = 16 * 1024 * 1024;
constexpr std::uint64_t maxReleaseBytes = 2ull * 1024 * 1024 * 1024 - 1;
constexpr std::size_t maxUrlBytes = 8 * 1024;
constexpr unsigned maxRedirects = 3;

struct CloseFile {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using FileHandle = std::unique_ptr<void, CloseFile>;

struct CloseHttp {
    void operator()(HINTERNET handle) const noexcept { WinHttpCloseHandle(handle); }
};
using HttpHandle = std::unique_ptr<void, CloseHttp>;

void checkFile(BOOL success, const char* message) {
    if (!success) throw Error(ErrorCode::FileSystem, message, GetLastError());
}

[[noreturn]] void networkError(DWORD code) {
    if (code == ERROR_WINHTTP_TIMEOUT) throw Error(ErrorCode::Timeout, "HTTPS transfer timed out.", code);
    throw Error(ErrorCode::Network, "HTTPS transfer failed.", code);
}

void checkHttp(BOOL success) {
    if (!success) networkError(GetLastError());
}

bool asciiAlphaNumeric(char value) noexcept {
    return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9');
}

bool safeUrlSegment(std::string_view value) {
    return !value.empty() && value.size() <= 255 && value != "." && value != ".." &&
        std::ranges::all_of(value, [](char character) {
            return asciiAlphaNumeric(character) || character == '-' || character == '_' || character == '.' || character == '+';
        });
}

bool safeUrlPath(std::string_view path) {
    for (;;) {
        const auto separator = path.find('/');
        if (!safeUrlSegment(path.substr(0, separator))) return false;
        if (separator == std::string_view::npos) return true;
        path.remove_prefix(separator + 1);
    }
}

struct Url {
    std::wstring host;
    std::wstring target;
};

Url checkedUrl(std::string_view repository, GitHubEndpoint endpoint, std::string_view input, bool redirect) {
    const auto error = redirect ? ErrorCode::UntrustedRedirect : ErrorCode::InvalidRequest;
    if (!input.starts_with("https://") || input.size() > maxUrlBytes ||
        !std::ranges::all_of(input, [](unsigned char c) { return c > 0x20 && c < 0x7f && c != '\\' && c != '#'; }))
        throw Error(error, "Release URL must use the expected HTTPS location.");
    input.remove_prefix(8);
    const auto slash = input.find('/');
    if (slash == std::string_view::npos) throw Error(error, "Release URL path is missing.");
    const auto host = input.substr(0, slash);
    const auto target = input.substr(slash);
    const auto path = target.substr(0, target.find('?'));
    const auto repositoryPrefix = "/" + std::string(repository);
    if (endpoint == GitHubEndpoint::AppUpdateMetadata) {
        const auto prefix = "/repositories/" + std::string(repository);
        const auto releases = prefix + "/releases/tags/";
        if (redirect || host != "api.github.com" ||
            (target != prefix + "/contents/updates/app-v1.json?ref=main" &&
                (target != path || !path.starts_with(releases) || !safeUrlSegment(path.substr(releases.size())))))
            throw Error(error, "App update metadata URL is outside the pinned GitHub repository.");
    } else if (endpoint == GitHubEndpoint::RawRepository) {
        const auto shortPrefix = repositoryPrefix + "/main/";
        const auto fullPrefix = repositoryPrefix + "/refs/heads/main/";
        const bool shortPath = path.starts_with(shortPrefix) && safeUrlPath(path.substr(shortPrefix.size()));
        const bool fullPath = path.starts_with(fullPrefix) && safeUrlPath(path.substr(fullPrefix.size()));
        if (host != "raw.githubusercontent.com" || target != path || !(shortPath || fullPath))
            throw Error(error, "Metadata URL is outside the configured repository.");
    } else if (redirect && (host == "release-assets.githubusercontent.com" || host == "objects.githubusercontent.com")) {
        const bool providerPath = path.starts_with("/github-production-release-asset/") ||
            path.starts_with("/github-production-release-asset-2e65be/");
        if (!providerPath || !safeUrlPath(path.substr(1)))
            throw Error(error, "Release redirect is outside the GitHub asset service.");
    } else {
        const auto prefix = repositoryPrefix + "/releases/download/";
        if (host != "github.com" || target != path || !path.starts_with(prefix))
            throw Error(error, "Release URL is outside the configured repository.");
        const auto versionPath = path.substr(prefix.size());
        const auto separator = versionPath.find('/');
        if (separator == std::string_view::npos || !safeUrlSegment(versionPath.substr(0, separator)) ||
            !safeUrlSegment(versionPath.substr(separator + 1)))
            throw Error(error, "Release URL must identify one exact tag and file.");
    }
    return {std::wstring(host.begin(), host.end()), std::wstring(target.begin(), target.end())};
}

void validateLimits(const TransferOptions& options) {
    if (options.maxBytes == 0 || options.maxBytes > maxReleaseBytes || options.timeout <= 0ms || options.timeout > 10min)
        throw Error(ErrorCode::InvalidRequest, "Invalid release transfer limits.");
}

void validateTransfer(std::string_view repository, const TransferOptions& options) {
    const auto slash = repository.find('/');
    if (slash == std::string_view::npos || !safeUrlSegment(repository.substr(0, slash)) ||
        !safeUrlSegment(repository.substr(slash + 1)) || repository.size() > 256)
        throw Error(ErrorCode::InvalidRequest, "Invalid release repository.");
    validateLimits(options);
}

void validateArtifact(std::string_view extension, std::uint64_t bytes, std::string_view sha256,
    const TransferOptions& options) {
    if (bytes == 0 || bytes > options.maxBytes || sha256.size() != 64 ||
        !std::ranges::all_of(sha256, [](char ch) { return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'); }) ||
        extension.size() < 2 || extension.size() > 17 || extension.front() != '.' ||
        !std::ranges::all_of(extension.substr(1), asciiAlphaNumeric))
        throw Error(ErrorCode::InvalidRequest, "Invalid expected release file identity.");
    if (options.cancelled && options.cancelled()) throw Error(ErrorCode::Cancelled, "Transfer cancelled.");
}

class Deadline {
public:
    explicit Deadline(const TransferOptions& options) : options_(options), deadline_(Clock::now() + options.timeout) {}

    [[nodiscard]] DWORD waitPeriod() const {
        if (options_.cancelled && options_.cancelled()) throw Error(ErrorCode::Cancelled, "Transfer cancelled.");
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline_ - Clock::now());
        if (remaining <= 0ms) throw Error(ErrorCode::Timeout, "Transfer timed out.");
        return static_cast<DWORD>(std::min(remaining, 100ms).count());
    }

private:
    const TransferOptions& options_;
    Clock::time_point deadline_;
};

struct RequestState {
    FileHandle completed{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    std::atomic<std::uint64_t> notification{};
    std::array<char, readBlockSize> buffer;
};

void CALLBACK requestCallback(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD length) noexcept {
    if (context == 0) return;
    const auto retained = reinterpret_cast<std::shared_ptr<RequestState>*>(context);
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        // WinHTTP may still use the context and buffer after closing the request.
        delete retained;
        return;
    }
    DWORD result{};
    if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
        result = info && length == sizeof(WINHTTP_ASYNC_RESULT) ?
            static_cast<const WINHTTP_ASYNC_RESULT*>(info)->dwError : ERROR_WINHTTP_INTERNAL_ERROR;
    } else if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) {
        result = length;
    } else if (status != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE && status != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE) {
        return;
    }
    const auto state = *retained;
    const auto message = (static_cast<std::uint64_t>(status) << 32) | result;
    state->notification.store(message, std::memory_order_release);
    SetEvent(state->completed.get());
}

class Request {
public:
    Request(HINTERNET connection, const std::wstring& target) :
        handle_(WinHttpOpenRequest(connection, L"GET", target.c_str(), nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE)) {
        if (!handle_) networkError(GetLastError());
        state_ = std::make_shared<RequestState>();
        if (!state_->completed) networkError(GetLastError());
        DWORD disabled = WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_KEEP_ALIVE;
        checkHttp(WinHttpSetOption(get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)));
        DWORD autoLogon = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
        checkHttp(WinHttpSetOption(get(), WINHTTP_OPTION_AUTOLOGON_POLICY, &autoLogon, sizeof(autoLogon)));
        DWORD headerLimit = 32 * 1024;
        checkHttp(WinHttpSetOption(get(), WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, &headerLimit, sizeof(headerLimit)));
        DWORD tlsFeatures = WINHTTP_ENABLE_SSL_REVOCATION;
        checkHttp(WinHttpSetOption(get(), WINHTTP_OPTION_ENABLE_FEATURE, &tlsFeatures, sizeof(tlsFeatures)));
        auto retained = std::make_unique<std::shared_ptr<RequestState>>(state_);
        auto context = reinterpret_cast<DWORD_PTR>(retained.get());
        checkHttp(WinHttpSetOption(get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)));
        if (WinHttpSetStatusCallback(get(), requestCallback, WINHTTP_CALLBACK_FLAG_HANDLES |
            WINHTTP_CALLBACK_FLAG_REQUEST_ERROR | WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE |
            WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE | WINHTTP_CALLBACK_FLAG_READ_COMPLETE, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
            networkError(GetLastError());
        context_ = context;
        static_cast<void>(retained.release());
    }

    [[nodiscard]] HINTERNET get() const noexcept { return handle_.get(); }

    void receive(const Deadline& deadline, std::wstring_view headers) const {
        static_cast<void>(deadline.waitPeriod());
        started(WinHttpSendRequest(get(), headers.data(), static_cast<DWORD>(headers.size()),
            WINHTTP_NO_REQUEST_DATA, 0, 0, context_));
        static_cast<void>(wait(WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE, deadline));
        started(WinHttpReceiveResponse(get(), nullptr));
        static_cast<void>(wait(WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE, deadline));
    }

    [[nodiscard]] std::string_view read(const Deadline& deadline) const {
        static_cast<void>(deadline.waitPeriod());
        started(WinHttpReadData(get(), state_->buffer.data(), static_cast<DWORD>(state_->buffer.size()), nullptr));
        const auto count = wait(WINHTTP_CALLBACK_STATUS_READ_COMPLETE, deadline);
        if (count > state_->buffer.size()) throw Error(ErrorCode::InvalidResponse, "Invalid HTTPS read count.");
        return {state_->buffer.data(), count};
    }

private:
    static void started(BOOL ok) {
        if (ok) return;
        const auto code = GetLastError();
        if (code != ERROR_IO_PENDING) networkError(code);
    }

    [[nodiscard]] DWORD wait(DWORD expected, const Deadline& deadline) const {
        for (;;) {
            const auto wake = WaitForSingleObject(state_->completed.get(), deadline.waitPeriod());
            if (wake == WAIT_TIMEOUT) continue;
            if (wake != WAIT_OBJECT_0) networkError(GetLastError());
            const auto message = state_->notification.exchange(0, std::memory_order_acq_rel);
            const auto status = static_cast<DWORD>(message >> 32);
            const auto result = static_cast<DWORD>(message);
            if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) networkError(result);
            if (status != expected) throw Error(ErrorCode::InvalidResponse, "Unexpected HTTPS transfer completion.");
            return result;
        }
    }

    HttpHandle handle_;
    std::shared_ptr<RequestState> state_;
    DWORD_PTR context_{};
};

std::optional<std::wstring> singleHeader(HINTERNET request, DWORD query) {
    DWORD bytes{}, index{};
    if (WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, &index))
        throw Error(ErrorCode::InvalidResponse, "Invalid HTTPS response header.");
    const auto code = GetLastError();
    if (code == ERROR_WINHTTP_HEADER_NOT_FOUND) return std::nullopt;
    if (code != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(wchar_t) || bytes > 32 * 1024 || bytes % sizeof(wchar_t))
        throw Error(ErrorCode::InvalidResponse, "Invalid HTTPS response header size.", code);
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    index = 0;
    checkHttp(WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, value.data(), &bytes, &index));
    value.resize(bytes / sizeof(wchar_t));
    bytes = 0;
    if (WinHttpQueryHeaders(request, query, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &bytes, &index) ||
        GetLastError() != ERROR_WINHTTP_HEADER_NOT_FOUND || value.find(L'\0') != std::wstring::npos)
        throw Error(ErrorCode::InvalidResponse, "Ambiguous HTTPS response header.");
    return value;
}

std::optional<std::uint64_t> responseLength(HINTERNET request) {
    const auto length = singleHeader(request, WINHTTP_QUERY_CONTENT_LENGTH);
    if (!length) return std::nullopt;
    if (length->empty() || length->size() > 20) throw Error(ErrorCode::InvalidResponse, "Invalid Content-Length.");
    std::uint64_t value{};
    for (const auto ch : *length) {
        if (ch < L'0' || ch > L'9') throw Error(ErrorCode::InvalidResponse, "Invalid Content-Length.");
        const auto digits = static_cast<unsigned>(ch - L'0');
        if (value > (UINT64_MAX - digits) / 10) throw Error(ErrorCode::InvalidResponse, "Content-Length overflow.");
        value = value * 10 + digits;
    }
    return value;
}

template<class Consume>
void streamGitHub(std::string_view repository, GitHubEndpoint endpoint, std::string_view source,
    const TransferOptions& options, std::optional<std::uint64_t> expected, Consume consume) {
    if (endpoint == GitHubEndpoint::AppUpdateMetadata) validateLimits(options);
    else validateTransfer(repository, options);
    auto url = checkedUrl(repository, endpoint, source, false);
    const Deadline deadline(options);
    static_cast<void>(deadline.waitPeriod());
    const HttpHandle session{WinHttpOpen(L"WallpaperHUD", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_SECURE_DEFAULTS)};
    if (!session) networkError(GetLastError());
    const auto phaseTimeout = static_cast<int>(options.timeout.count());
    checkHttp(WinHttpSetTimeouts(session.get(), phaseTimeout, phaseTimeout, phaseTimeout, phaseTimeout));
    for (unsigned redirect = 0; ; ++redirect) {
        const HttpHandle connection{WinHttpConnect(session.get(), url.host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0)};
        if (!connection) networkError(GetLastError());
        const Request request(connection.get(), url.target);
        std::wstring_view headers = L"Accept-Encoding: identity\r\nCache-Control: no-cache\r\n";
        if (endpoint == GitHubEndpoint::AppUpdateMetadata) {
            headers = url.target.ends_with(L"?ref=main")
                ? L"Accept-Encoding: identity\r\nCache-Control: no-cache\r\nAccept: application/vnd.github.raw+json\r\nX-GitHub-Api-Version: 2026-03-10\r\n"
                : L"Accept-Encoding: identity\r\nCache-Control: no-cache\r\nAccept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2026-03-10\r\n";
        }
        request.receive(deadline, headers);
        DWORD status{}, bytes = sizeof(status);
        checkHttp(WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &bytes, WINHTTP_NO_HEADER_INDEX));
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            const auto location = singleHeader(request.get(), WINHTTP_QUERY_LOCATION);
            if (redirect >= maxRedirects || !location ||
                !std::ranges::all_of(*location, [](wchar_t ch) { return ch <= 0x7f; }))
                throw Error(ErrorCode::UntrustedRedirect, "Invalid or excessive release redirects.");
            std::string destination;
            destination.reserve(location->size());
            for (const auto ch : *location) destination.push_back(static_cast<char>(ch));
            url = checkedUrl(repository, endpoint, destination, true);
            continue;
        }
        if (status != 200) throw Error(ErrorCode::HttpStatus, "The release service returned an unsuccessful response.", status);
        const auto encoding = singleHeader(request.get(), WINHTTP_QUERY_CONTENT_ENCODING);
        if (encoding && _wcsicmp(encoding->c_str(), L"identity") != 0)
            throw Error(ErrorCode::InvalidResponse, "Encoded HTTPS bodies are unsupported.");
        const auto declared = responseLength(request.get());
        const auto limit = expected.value_or(options.maxBytes);
        if (declared && *declared > options.maxBytes) throw Error(ErrorCode::TooLarge, "Release response is too large.");
        if (expected && declared && *declared != *expected) throw Error(ErrorCode::Integrity, "Release file size does not match.");
        std::uint64_t received{};
        for (;;) {
            const auto chunk = request.read(deadline);
            if (chunk.empty()) break;
            if (chunk.size() > limit - received)
                throw Error(expected ? ErrorCode::Integrity : ErrorCode::TooLarge, "Release response exceeded its byte limit.");
            consume(chunk);
            received += chunk.size();
            if (options.progress) options.progress(received);
        }
        static_cast<void>(deadline.waitPeriod());
        if ((expected && received != *expected) || (declared && received != *declared))
            throw Error(expected ? ErrorCode::Integrity : ErrorCode::InvalidResponse, "Release response ended at the wrong size.");
        return;
    }
}

FileHandle openFile(const Path& path, DWORD access, DWORD share, DWORD disposition, DWORD flags) {
    const auto io = profile_detail::ioPath(path);
    const auto raw = CreateFileW(io.c_str(), access, share, nullptr, disposition, flags, nullptr);
    return FileHandle(raw == INVALID_HANDLE_VALUE ? nullptr : raw);
}

FILE_ID_INFO fileIdentity(HANDLE handle) {
    FILE_ID_INFO identity{};
    checkFile(GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity)), "Cannot identify staged release file.");
    return identity;
}

bool sameFile(const FILE_ID_INFO& a, const FILE_ID_INFO& b) noexcept {
    return a.VolumeSerialNumber == b.VolumeSerialNumber &&
        std::memcmp(a.FileId.Identifier, b.FileId.Identifier, sizeof(a.FileId.Identifier)) == 0;
}

void validateFile(HANDLE handle) {
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    FILE_STANDARD_INFO info{};
    checkFile(GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)), "Cannot inspect staged release file.");
    checkFile(GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info)), "Cannot inspect staged release size.");
    if ((attributes.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || info.NumberOfLinks != 1)
        throw Error(ErrorCode::FileSystem, "Invalid staged release file.");
}

void markDelete(HANDLE handle) noexcept {
    FILE_DISPOSITION_INFO disposition{TRUE};
    SetFileInformationByHandle(handle, FileDispositionInfo, &disposition, sizeof(disposition));
}

std::string hex(const unsigned char* data, std::size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(size * 2);
    for (std::size_t index = 0; index < size; ++index) {
        result.push_back(digits[data[index] >> 4]);
        result.push_back(digits[data[index] & 15]);
    }
    return result;
}

struct CloseAlgorithm {
    void operator()(BCRYPT_ALG_HANDLE value) const noexcept { BCryptCloseAlgorithmProvider(value, 0); }
};
struct CloseHash {
    void operator()(BCRYPT_HASH_HANDLE value) const noexcept { BCryptDestroyHash(value); }
};

std::string hashFile(HANDLE file, const TransferOptions& options) {
    BCRYPT_ALG_HANDLE rawAlgorithm{};
    if (BCryptOpenAlgorithmProvider(&rawAlgorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw Error(ErrorCode::Integrity, "Cannot initialize SHA-256.");
    const std::unique_ptr<void, CloseAlgorithm> algorithm(rawAlgorithm);
    BCRYPT_HASH_HANDLE rawHash{};
    if (BCryptCreateHash(algorithm.get(), &rawHash, nullptr, 0, nullptr, 0, 0) < 0)
        throw Error(ErrorCode::Integrity, "Cannot create SHA-256 digest.");
    const std::unique_ptr<void, CloseHash> hash(rawHash);
    std::array<unsigned char, readBlockSize> buffer;
    for (;;) {
        if (options.cancelled && options.cancelled()) throw Error(ErrorCode::Cancelled, "Transfer cancelled.");
        DWORD read{};
        checkFile(ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr), "Cannot read staged release file.");
        if (read == 0) break;
        if (BCryptHashData(hash.get(), buffer.data(), read, 0) < 0)
            throw Error(ErrorCode::Integrity, "Cannot hash staged release file.");
    }
    std::array<unsigned char, 32> result{};
    if (BCryptFinishHash(hash.get(), result.data(), static_cast<ULONG>(result.size()), 0) < 0)
        throw Error(ErrorCode::Integrity, "Cannot finish SHA-256 digest.");
    return hex(result.data(), result.size());
}

} // namespace

struct PinnedDirectory::Impl {
    Path path;
    std::vector<FileHandle> pins;
};

Error::Error(ErrorCode code, const char* message, std::uint32_t nativeCode) :
    std::runtime_error(message), code_(code), nativeCode_(nativeCode) {}

PinnedDirectory::PinnedDirectory(const Path& directory, bool createMissing) : impl_(std::make_unique<Impl>()) {
    const auto logical = profile_detail::logicalPath(directory);
    const auto volume = logical.root_name().wstring();
    if (!logical.is_absolute() || volume.size() != 2 || volume[1] != L':' ||
        GetDriveTypeW(logical.root_path().c_str()) != DRIVE_FIXED)
        throw Error(ErrorCode::FileSystem, "Staging must be on a local fixed drive.");
    auto& path = impl_->path;
    path = logical.root_path();
    const auto pin = [&](bool canCreate) {
        constexpr DWORD readDirectory = FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES;
        auto handle = openFile(path, readDirectory, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
        if (!handle && canCreate && GetLastError() == ERROR_FILE_NOT_FOUND) {
            if (!CreateDirectoryW(profile_detail::ioPath(path).c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
                throw Error(ErrorCode::FileSystem, "Cannot create release directory.", GetLastError());
            handle = openFile(path, readDirectory, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
        }
        if (!handle) throw Error(ErrorCode::FileSystem, "Cannot open release directory.", GetLastError());
        FILE_ATTRIBUTE_TAG_INFO info{};
        checkFile(GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &info, sizeof(info)), "Cannot inspect release directory.");
        if (!(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw Error(ErrorCode::FileSystem, "Release directories cannot contain reparse points.");
        impl_->pins.push_back(std::move(handle));
    };
    pin(false);
    for (const auto& part : logical.relative_path()) {
        const auto name = part.native();
        if (name.empty()) continue;
        if (name == L"." || name == L".." || name.back() == L'.' || name.back() == L' ' ||
            name.find(L':') != name.npos || name.find(L'\0') != name.npos)
            throw Error(ErrorCode::FileSystem, "Invalid release directory name.");
        path /= part;
        pin(createMissing);
    }
}

PinnedDirectory::~PinnedDirectory() = default;
PinnedDirectory::PinnedDirectory(PinnedDirectory&&) noexcept = default;
PinnedDirectory& PinnedDirectory::operator=(PinnedDirectory&&) noexcept = default;
const Path& PinnedDirectory::path() const noexcept { return impl_->path; }

struct VerifiedDownload::Impl {
    PinnedDirectory directory;
    Path path;
    FileHandle file;
    FILE_ID_INFO identity{};
    bool writing{true};
    std::uint64_t bytes{};

    Impl(const Path& root, std::string_view extension) : directory(root) {
        std::array<unsigned char, 16> nonce{};
        if (BCryptGenRandom(nullptr, nonce.data(), static_cast<ULONG>(nonce.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
            throw Error(ErrorCode::FileSystem, "Cannot allocate a release stage file name.");
        const auto name = hex(nonce.data(), nonce.size()) + std::string(extension);
        path = directory.path() / std::wstring(name.begin(), name.end());
        file = openFile(path, GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, 0, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
        if (!file) throw Error(ErrorCode::FileSystem, "Cannot create the stage file.", GetLastError());
        try {
            identity = fileIdentity(file.get());
        } catch (...) {
            markDelete(file.get());
            throw;
        }
    }

    ~Impl() {
        if (writing && file) {
            markDelete(file.get());
            return;
        }
        file.reset();
        try {
            const auto candidate = openFile(path, DELETE | FILE_READ_ATTRIBUTES, 0, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT);
            if (candidate && sameFile(identity, fileIdentity(candidate.get()))) {
                validateFile(candidate.get());
                markDelete(candidate.get());
            }
        } catch (...) {
            // An unavailable or replaced file is not safe to remove by name.
        }
    }

    void append(std::string_view chunk) const {
        DWORD written{};
        checkFile(WriteFile(file.get(), chunk.data(), static_cast<DWORD>(chunk.size()), &written, nullptr),
            "Cannot write the stage file.");
        if (written != chunk.size()) throw Error(ErrorCode::FileSystem, "Short write of the stage file.");
    }

    void verify(std::string_view expectedSha256, const TransferOptions& options) {
        checkFile(FlushFileBuffers(file.get()), "Cannot flush the stage file.");
        file.reset();
        writing = false;
        file = openFile(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
        if (!file) throw Error(ErrorCode::FileSystem, "Cannot pin the stage file.", GetLastError());
        validateFile(file.get());
        if (!sameFile(identity, fileIdentity(file.get()))) throw Error(ErrorCode::Integrity, "The stage file was replaced.");
        LARGE_INTEGER size{};
        checkFile(GetFileSizeEx(file.get(), &size), "Cannot read the stage file size.");
        if (size.QuadPart < 0 || static_cast<std::uint64_t>(size.QuadPart) != bytes)
            throw Error(ErrorCode::Integrity, "The stage file size changed.");
        if (hashFile(file.get(), options) != expectedSha256)
            throw Error(ErrorCode::Integrity, "The release file SHA-256 does not match.");
    }
};

VerifiedDownload::VerifiedDownload(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VerifiedDownload::~VerifiedDownload() = default;
VerifiedDownload::VerifiedDownload(VerifiedDownload&&) noexcept = default;
VerifiedDownload& VerifiedDownload::operator=(VerifiedDownload&&) noexcept = default;
const Path& VerifiedDownload::path() const noexcept { return impl_->path; }
std::uint64_t VerifiedDownload::size() const noexcept { return impl_->bytes; }

std::string fetchGitHub(std::string_view repository, GitHubEndpoint endpoint,
    std::string_view url, const TransferOptions& options) {
    if (endpoint == GitHubEndpoint::AppUpdateMetadata)
        throw Error(ErrorCode::InvalidRequest, "App updates require a compiled GitHub repository ID.");
    if (options.maxBytes > maxTextBytes) throw Error(ErrorCode::InvalidRequest, "In-memory HTTPS response limit is too large.");
    std::string result;
    streamGitHub(repository, endpoint, url, options, std::nullopt, [&](std::string_view chunk) { result.append(chunk); });
    return result;
}

std::string fetchGitHubAppUpdate(std::uint64_t repositoryId, std::string_view tag, const TransferOptions& options) {
    if (!repositoryId || repositoryId > (1ULL << 53) - 1 || options.maxBytes > maxTextBytes ||
        (!tag.empty() && !safeUrlSegment(tag)))
        throw Error(ErrorCode::InvalidRequest, "Invalid app update repository, tag or response limit.");
    const auto id = std::to_string(repositoryId);
    const auto url = "https://api.github.com/repositories/" + id + (tag.empty()
        ? "/contents/updates/app-v1.json?ref=main" : "/releases/tags/" + std::string(tag));
    std::string result;
    streamGitHub(id, GitHubEndpoint::AppUpdateMetadata, url, options, std::nullopt,
        [&](std::string_view chunk) { result.append(chunk); });
    return result;
}

VerifiedDownload downloadGitHubRelease(std::string_view repository, std::string_view url, const Path& stagingDirectory,
    std::string_view extension, std::uint64_t expectedBytes, std::string_view expectedSha256,
    const TransferOptions& options) {
    validateTransfer(repository, options);
    static_cast<void>(checkedUrl(repository, GitHubEndpoint::ReleaseAsset, url, false));
    validateArtifact(extension, expectedBytes, expectedSha256, options);
    auto candidate = std::make_unique<VerifiedDownload::Impl>(stagingDirectory, extension);
    candidate->bytes = expectedBytes;
    streamGitHub(repository, GitHubEndpoint::ReleaseAsset, url, options, expectedBytes,
        [&](std::string_view chunk) { candidate->append(chunk); });
    candidate->verify(expectedSha256, options);
    return VerifiedDownload(std::move(candidate));
}

#if defined(HUD_PUBLIC_CONTENT_TESTING) && HUD_PUBLIC_CONTENT_TESTING == 1
VerifiedDownload stageLocalReleaseFixture(const Path& source, const Path& stagingDirectory, std::string_view extension,
    std::uint64_t expectedBytes, std::string_view expectedSha256, const TransferOptions& options) {
    validateLimits(options);
    validateArtifact(extension, expectedBytes, expectedSha256, options);
    const auto logical = profile_detail::logicalPath(source);
    const auto name = logical.filename().native();
    if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.find(L':') != name.npos ||
        name.find(L'\0') != name.npos)
        throw Error(ErrorCode::FileSystem, "Invalid release fixture file name.");
    const PinnedDirectory sourceDirectory(logical.parent_path());
    const auto input = openFile(sourceDirectory.path() / name, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN);
    if (!input) throw Error(ErrorCode::FileSystem, "Cannot read release fixture.", GetLastError());
    validateFile(input.get());
    auto candidate = std::make_unique<VerifiedDownload::Impl>(stagingDirectory, extension);
    candidate->bytes = expectedBytes;
    const Deadline deadline(options);
    std::array<char, readBlockSize> buffer;
    std::uint64_t received{};
    for (;;) {
        static_cast<void>(deadline.waitPeriod());
        DWORD count{};
        checkFile(ReadFile(input.get(), buffer.data(), static_cast<DWORD>(buffer.size()), &count, nullptr),
            "Cannot copy release fixture.");
        if (!count) break;
        if (count > expectedBytes - received) throw Error(ErrorCode::Integrity, "Release fixture size does not match.");
        candidate->append(std::string_view(buffer.data(), count));
        received += count;
        if (options.progress) options.progress(received);
    }
    if (received != expectedBytes) throw Error(ErrorCode::Integrity, "Release fixture size does not match.");
    candidate->verify(expectedSha256, options);
    return VerifiedDownload(std::move(candidate));
}
#endif

bool verifyMinisign(std::string_view pinnedPublicKey, std::string_view signature, std::string_view payload) {
    return hud_minisign_verify_bytes(pinnedPublicKey.data(), pinnedPublicKey.size(), signature.data(), signature.size(),
        payload.data(), payload.size()) == 1;
}

bool verifyMinisign(std::string_view pinnedPublicKey, std::string_view signature,
    const VerifiedDownload& file, const std::function<bool()>& cancelled) {
    const auto reopened = ReOpenFile(file.impl_->file.get(), GENERIC_READ, FILE_SHARE_READ, FILE_FLAG_SEQUENTIAL_SCAN);
    if (reopened == INVALID_HANDLE_VALUE) throw Error(ErrorCode::FileSystem, "Cannot reopen the pinned stage file.", GetLastError());
    const FileHandle reader(reopened);
    struct Context {
        HANDLE handle;
        const std::function<bool()>& cancelled;
        std::exception_ptr failure;
    } context{reader.get(), cancelled, {}};
    const auto read = [](void* opaque, unsigned char* buffer, std::size_t capacity) noexcept -> std::intptr_t {
        auto& data = *static_cast<Context*>(opaque);
        try {
            if (data.cancelled && data.cancelled()) throw Error(ErrorCode::Cancelled, "Signature verification cancelled.");
            DWORD count{};
            checkFile(ReadFile(data.handle, buffer, static_cast<DWORD>(capacity), &count, nullptr), "Cannot read the pinned stage file.");
            return count;
        } catch (...) {
            data.failure = std::current_exception();
            return -1;
        }
    };
    const auto verified = hud_minisign_verify_stream(pinnedPublicKey.data(), pinnedPublicKey.size(), signature.data(),
        signature.size(), &context, read) == 1;
    if (context.failure) std::rethrow_exception(context.failure);
    return verified;
}

std::string verifySignedEnvelope(std::string_view envelope, std::string_view pinnedPublicKey) {
    if (envelope.size() > maxTextBytes || pinnedPublicKey.empty())
        throw Error(ErrorCode::InvalidSignature, "The signed metadata or its pinned key is unavailable.");
    using Json = nlohmann::json;
    using Event = Json::parse_event_t;
    bool payloadSeen{}, signatureSeen{};
    const auto invalid = [] { return Error(ErrorCode::InvalidSignature, "Invalid signed metadata envelope."); };
    try {
        const auto decoded = Json::parse(envelope, [&](int depth, Event event, Json& value) {
            if ((event == Event::object_start && depth != 0) || event == Event::array_start) throw invalid();
            if (event == Event::key) {
                bool* seen = value == "payload" ? &payloadSeen : value == "signature" ? &signatureSeen : nullptr;
                if (!seen || *seen) throw invalid();
                *seen = true;
            }
            return true;
        });
        if (!decoded.is_object() || !payloadSeen || !signatureSeen ||
            !decoded.at("payload").is_string() || !decoded.at("signature").is_string()) throw invalid();
        const auto& signature = decoded.at("signature").get_ref<const std::string&>();
        const auto& payload = decoded.at("payload").get_ref<const std::string&>();
        if (!verifyMinisign(pinnedPublicKey, signature, payload))
            throw Error(ErrorCode::InvalidSignature, "Release metadata signature verification failed.");
        return payload;
    } catch (const Json::exception&) {
        throw invalid();
    }
}

} // namespace hud::content::release
