#pragma once

#include "maintenance_gate.hpp"

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace hud::update_outcome {

enum class State : char { pending = 'P', succeeded = 'S', failed = 'F', canceled = 'C' };
enum class Phase : char { planning = '1', applying = '2', registration = '3', restart = '4', complete = '5' };

struct Result {
    std::wstring nonce;
    std::wstring targetVersion;
    State state;
    Phase phase;
};

namespace detail {

inline constexpr wchar_t resultName[] = L"app-update-result-v1.bin";
inline constexpr wchar_t lockName[] = L"app-update-result-v1.lock";
inline constexpr std::string_view magic = "HUDUPD1\n";
inline constexpr std::size_t nonceLength = 32;
inline constexpr std::size_t versionLimit = 13; // 255.255.65535
inline constexpr std::size_t recordLimit = magic.size() + nonceLength + 1 + versionLimit + 1 + 2 + 1;

// Keep diagnostics in the channel's profile log tree so explicit profile deletion removes them.
inline std::filesystem::path outcomeDirectory(const std::filesystem::path& localRoot) {
    return localRoot / L"logs";
}

inline bool validNonce(std::wstring_view nonce) {
    return nonce.size() == nonceLength && nonce.find_first_not_of(L"0123456789abcdef") == std::wstring_view::npos;
}

inline bool validVersion(std::wstring_view version) {
    if (version.empty() || version.size() > versionLimit) return false;
    constexpr std::array limits{255u, 255u, 65535u};
    bool nonzero{};
    for (std::size_t i = 0; i < limits.size(); ++i) {
        const auto dot = version.find(L'.');
        if ((dot == std::wstring_view::npos) != (i == limits.size() - 1)) return false;
        const auto part = version.substr(0, dot);
        if (part.empty() || (part.size() > 1 && part.front() == L'0')) return false;
        unsigned value{};
        for (const auto ch : part) {
            if (ch < L'0' || ch > L'9') return false;
            value = value * 10 + (ch - L'0');
            if (value > limits[i]) return false;
        }
        nonzero |= value != 0;
        if (dot != std::wstring_view::npos) version.remove_prefix(dot + 1);
    }
    return nonzero;
}

inline bool validState(State state, Phase phase) {
    switch (state) {
    case State::pending:
    case State::canceled:
        return phase >= Phase::planning && phase <= Phase::registration;
    case State::failed:
        return phase >= Phase::planning && phase <= Phase::restart;
    case State::succeeded:
        return phase == Phase::complete;
    }
    return false;
}

inline bool regularSingleLink(const setup::SetupHandle& handle) {
    BY_HANDLE_FILE_INFORMATION info{};
    return setup::plainSetupHandle(handle, false) && GetFileType(handle.get()) == FILE_TYPE_DISK &&
           GetFileInformationByHandle(handle.get(), &info) && info.nNumberOfLinks == 1;
}

inline std::optional<Result> readHeld(const std::wstring& path) {
    setup::SetupHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    LARGE_INTEGER size{};
    if (!regularSingleLink(file) || !GetFileSizeEx(file.get(), &size) || size.QuadPart <= 0 ||
        size.QuadPart > static_cast<LONGLONG>(recordLimit))
        return {};
    std::array<char, recordLimit> buffer{};
    DWORD bytesRead{};
    const auto expected = static_cast<DWORD>(size.QuadPart);
    if (!ReadFile(file.get(), buffer.data(), expected, &bytesRead, nullptr) || bytesRead != expected) return {};

    std::string_view text(buffer.data(), bytesRead);
    if (!text.starts_with(magic)) return {};
    text.remove_prefix(magic.size());
    if (text.size() <= nonceLength || text[nonceLength] != '\n') return {};
    const auto nonce = text.substr(0, nonceLength);
    text.remove_prefix(nonceLength + 1);
    const auto separator = text.find('\n');
    if (separator == std::string_view::npos) return {};
    const auto version = text.substr(0, separator);
    text.remove_prefix(separator + 1);
    if (text.size() != 3 || text.back() != '\n') return {};

    Result result{{nonce.begin(), nonce.end()}, {version.begin(), version.end()},
                  static_cast<State>(text[0]), static_cast<Phase>(text[1])};
    if (!validNonce(result.nonce) || !validVersion(result.targetVersion) || !validState(result.state, result.phase)) return {};
    return result;
}

inline setup::SetupHandle lockWriters(const std::filesystem::path& root) {
    const auto path = setup::extendedSetupPath(root / lockName);
    setup::SetupHandle lock(CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!regularSingleLink(lock)) return {};
    return lock;
}

inline bool writeHeld(const std::filesystem::path& root, const std::wstring& destination, std::wstring_view nonce,
                      std::wstring_view targetVersion, State state, Phase phase) {
    std::string bytes(magic);
    for (const auto ch : nonce) bytes.push_back(static_cast<char>(ch));
    bytes.push_back('\n');
    for (const auto ch : targetVersion) bytes.push_back(static_cast<char>(ch));
    bytes.push_back('\n');
    bytes.push_back(static_cast<char>(state));
    bytes.push_back(static_cast<char>(phase));
    bytes.push_back('\n');

    const auto temporary = setup::extendedSetupPath(root / (std::wstring(resultName) + L'.' + std::wstring(nonce) + L'.' +
        std::to_wstring(GetCurrentProcessId()) + L'.' + std::to_wstring(GetTickCount64()) + L".tmp"));
    setup::SetupHandle file(CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                        FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!file) return false;
    DWORD count{};
    const auto size = static_cast<DWORD>(bytes.size());
    const bool flushed = WriteFile(file.get(), bytes.data(), size, &count, nullptr) && count == size && FlushFileBuffers(file.get());
    file.reset();
    if (flushed && MoveFileExW(temporary.c_str(), destination.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temporary.c_str());
    return false;
}

} // namespace detail

[[nodiscard]] inline std::optional<Result> read(const std::filesystem::path& localRoot) noexcept try {
    const auto root = detail::outcomeDirectory(localRoot);
    const auto directories = setup::holdSetupDirectories(root, false);
    if (directories.empty()) return {};
    return detail::readHeld(setup::extendedSetupPath(root / detail::resultName));
} catch (...) { return {}; }

// The parent calls this under its update and maintenance leases before signaling Permit.
[[nodiscard]] inline bool markPending(const std::filesystem::path& localRoot, std::wstring_view nonce,
                                      std::wstring_view targetVersion) noexcept try {
    if (!detail::validNonce(nonce) || !detail::validVersion(targetVersion)) return false;
    const auto root = detail::outcomeDirectory(localRoot);
    const auto directories = setup::holdSetupDirectories(root, true);
    if (directories.empty()) return false;
    const auto lock = detail::lockWriters(root);
    if (!lock) return false;
    const auto path = setup::extendedSetupPath(root / detail::resultName);
    setup::SetupHandle previous(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (previous ? !detail::regularSingleLink(previous) : GetLastError() != ERROR_FILE_NOT_FOUND) return false;
    previous.reset();
    return detail::writeHeld(root, path, nonce, targetVersion, State::pending, Phase::planning);
} catch (...) { return false; }

// The BA only changes the exact durable attempt. Failures may precede apply;
// install success may only be refined to a restart failure for that attempt.
[[nodiscard]] inline bool recordResult(const std::filesystem::path& localRoot, std::wstring_view nonce,
    std::wstring_view targetVersion, State state, Phase phase) noexcept try {
    if (!detail::validNonce(nonce) || !detail::validVersion(targetVersion) || !detail::validState(state, phase)) return false;
    const auto root = detail::outcomeDirectory(localRoot);
    const auto directories = setup::holdSetupDirectories(root, false);
    if (directories.empty()) return false;
    const auto lock = detail::lockWriters(root);
    if (!lock) return false;
    const auto path = setup::extendedSetupPath(root / detail::resultName);
    const auto previous = detail::readHeld(path);
    if (!previous || previous->nonce != nonce || previous->targetVersion != targetVersion) return false;
    if (previous->state == state && previous->phase == phase) return true;
    const bool forward = previous->state == State::pending && phase >= previous->phase && phase != Phase::restart;
    const bool restartFailure = previous->state == State::succeeded && state == State::failed && phase == Phase::restart;
    if (!forward && !restartFailure) return false;
    return detail::writeHeld(root, path, nonce, targetVersion, state, phase);
} catch (...) { return false; }

} // namespace hud::update_outcome
