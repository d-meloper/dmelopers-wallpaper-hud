#pragma once

#include "third_party/nlohmann/json.hpp"
#include <filesystem>
#include <string_view>

namespace hud {

enum class LogLevel { Debug, Info, Warn, Error };

// The content provider supplies the host definition to all shared runtime sources.
constexpr bool developmentLoggingAvailable =
#if defined(HUD_USER_BUILD) && HUD_USER_BUILD
    false;
#else
    true;
#endif

constexpr bool defaultDebugLogging() noexcept {
#if defined(HUD_DISTRIBUTION_BUILD) && HUD_DISTRIBUTION_BUILD
    return false;
#else
    return developmentLoggingAvailable;
#endif
}

class LoggingSystem {
public:
    static LoggingSystem& instance() noexcept;
    void initialize(const std::filesystem::path& profileRoot) noexcept;
    void setDebugLogging(bool enabled) noexcept;
    bool debugLogging() const noexcept;
    std::filesystem::path directory() const noexcept;
    bool available() const noexcept;
    void shutdown() noexcept;
    void write(LogLevel level, std::string_view subsystem, std::string_view event,
        const nlohmann::json& fields) noexcept;
private:
    LoggingSystem() = default;
    ~LoggingSystem();
    LoggingSystem(const LoggingSystem&) = delete;
    LoggingSystem& operator=(const LoggingSystem&) = delete;
    struct State;
    State* state() noexcept;
};

[[maybe_unused]] static inline bool debugLoggingEnabled() noexcept {
    if constexpr (developmentLoggingAvailable) return LoggingSystem::instance().debugLogging();
    else return false;
}

void logEvent(LogLevel level, std::string_view subsystem, std::string_view event) noexcept;
void logEvent(LogLevel level, std::string_view subsystem, std::string_view event,
    const nlohmann::json& fields) noexcept;

[[maybe_unused]] static inline void applyDebugLoggingPreference(const nlohmann::json& settings) {
    if constexpr (developmentLoggingAvailable) {
        const auto value=settings.find("debugLogging");
        const bool enabled=value!=settings.end() && value->is_boolean()?value->get<bool>():defaultDebugLogging();
        auto& logger=LoggingSystem::instance();
        const bool wasEnabled=logger.debugLogging();
        if (wasEnabled && !enabled) try { logEvent(LogLevel::Info,"settings","debug_logging_changed",{{"enabled",false}}); } catch (...) {}
        logger.setDebugLogging(enabled);
        if (!wasEnabled && enabled) try { logEvent(LogLevel::Info,"settings","debug_logging_changed",{{"enabled",true}}); } catch (...) {}
    }
}

} // namespace hud

// Discard arguments too, so USER does not construct diagnostic payloads.
#define HUD_LOG_EVENT(...) \
    do { if constexpr (::hud::developmentLoggingAvailable) ::hud::logEvent(__VA_ARGS__); } while (false)
