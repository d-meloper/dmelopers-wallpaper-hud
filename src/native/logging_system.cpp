#include "logging_system.hpp"
#include "profile_transaction.hpp"

#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include <string>

namespace hud {
namespace {
using nlohmann::json;

const char* levelText(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warn: return "warn";
    case LogLevel::Error: return "error";
    }
    return "error";
}

std::string utcTimestamp(const SYSTEMTIME& time) {
    char value[32]{};
    std::snprintf(value,sizeof(value),"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
        time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds);
    return value;
}

std::wstring utcDay(const SYSTEMTIME& time) {
    wchar_t value[32]{};
    std::swprintf(value,32,L"WallpaperHUD-%04u-%02u-%02u.jsonl",time.wYear,time.wMonth,time.wDay);
    return value;
}
}

struct LoggingSystem::State {
    std::mutex mutex;
    std::filesystem::path root;
    std::wstring day;
    HANDLE file{INVALID_HANDLE_VALUE};
    std::atomic<bool> debug{false}; // Until environment.json is loaded, retain errors only.
    std::atomic<bool> usable{false};
    std::string session;
    ~State() { if (file!=INVALID_HANDLE_VALUE) CloseHandle(file); }
};

LoggingSystem::State* LoggingSystem::state() noexcept {
    static State value;
    return &value;
}

LoggingSystem& LoggingSystem::instance() noexcept {
    static LoggingSystem value;
    return value;
}

LoggingSystem::~LoggingSystem() = default;

void LoggingSystem::initialize(const std::filesystem::path& profileRoot) noexcept {
    auto* data=state();
    try {
        const auto normalized=profile_detail::normalized(profileRoot);
        std::lock_guard lock(data->mutex);
        if (data->root!=normalized) {
            if (data->file!=INVALID_HANDLE_VALUE) CloseHandle(data->file);
            data->file=INVALID_HANDLE_VALUE;
            data->day.clear();
            data->root=normalized;
            data->debug.store(false,std::memory_order_relaxed);
            data->usable.store(false,std::memory_order_relaxed);
        }
        if (data->session.empty()) {
            LARGE_INTEGER clock{};
            QueryPerformanceCounter(&clock);
            data->session=std::to_string(GetCurrentProcessId())+"-"+std::to_string(clock.QuadPart);
        }
    } catch (...) { data->usable.store(false,std::memory_order_relaxed); }
}

void LoggingSystem::setDebugLogging(bool enabled) noexcept {
    state()->debug.store(enabled,std::memory_order_relaxed);
}

bool LoggingSystem::debugLogging() const noexcept {
    return const_cast<LoggingSystem*>(this)->state()->debug.load(std::memory_order_relaxed);
}

std::filesystem::path LoggingSystem::directory() const noexcept {
    try {
        auto* data=const_cast<LoggingSystem*>(this)->state();
        std::lock_guard lock(data->mutex);
        return data->root.empty()?std::filesystem::path{}:data->root/L"logs";
    } catch (...) { return {}; }
}

bool LoggingSystem::available() const noexcept {
    return const_cast<LoggingSystem*>(this)->state()->usable.load(std::memory_order_relaxed);
}

void LoggingSystem::shutdown() noexcept {
    auto* data=state();
    std::lock_guard lock(data->mutex);
    if (data->file!=INVALID_HANDLE_VALUE) {
        FlushFileBuffers(data->file);
        CloseHandle(data->file);
        data->file=INVALID_HANDLE_VALUE;
    }
    data->day.clear();
    data->usable.store(false,std::memory_order_relaxed);
}

void LoggingSystem::write(LogLevel level,std::string_view subsystem,std::string_view event,
    const json& fields) noexcept {
    auto* data=state();
    if (level!=LogLevel::Error && !data->debug.load(std::memory_order_relaxed)) return;
    try {
        SYSTEMTIME now{}; GetSystemTime(&now);
        const auto day=utcDay(now);
        std::lock_guard lock(data->mutex);
        json entry={{"timestamp",utcTimestamp(now)},{"level",levelText(level)},
            {"subsystem",std::string(subsystem)},{"event",std::string(event)},{"session",data->session},
            {"pid",GetCurrentProcessId()},{"tid",GetCurrentThreadId()}};
        if (fields.is_object()) for (auto it=fields.begin();it!=fields.end();++it)
            if (!entry.contains(it.key())) entry[it.key()]=it.value();
        auto line=entry.dump(-1,' ',false,json::error_handler_t::replace);
        line.push_back('\n');
        if (data->root.empty()) return;
        if (data->file==INVALID_HANDLE_VALUE || data->day!=day) {
            if (data->file!=INVALID_HANDLE_VALUE) CloseHandle(data->file);
            data->file=INVALID_HANDLE_VALUE;
            data->usable.store(false,std::memory_order_relaxed);
            const auto folder=data->root/L"logs";
            std::filesystem::create_directories(profile_detail::ioPath(folder));
            const auto path=profile_detail::ioPath(folder/day);
            data->file=CreateFileW(path.c_str(),FILE_APPEND_DATA,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
            if (data->file==INVALID_HANDLE_VALUE) return;
            data->day=day;
        }
        DWORD written{};
        if (line.size()>MAXDWORD || !WriteFile(data->file,line.data(),static_cast<DWORD>(line.size()),&written,nullptr) ||
            written!=line.size()) {
            CloseHandle(data->file); data->file=INVALID_HANDLE_VALUE;
            data->usable.store(false,std::memory_order_relaxed);
            return;
        }
        if (level==LogLevel::Error && !FlushFileBuffers(data->file)) {
            CloseHandle(data->file); data->file=INVALID_HANDLE_VALUE;
            data->usable.store(false,std::memory_order_relaxed);
            return;
        }
        data->usable.store(true,std::memory_order_relaxed);
    } catch (...) { data->usable.store(false,std::memory_order_relaxed); }
}

void logEvent(LogLevel level,std::string_view subsystem,std::string_view event) noexcept {
    try {
        static const json empty;
        LoggingSystem::instance().write(level,subsystem,event,empty);
    } catch (...) {}
}
void logEvent(LogLevel level,std::string_view subsystem,std::string_view event,const json& fields) noexcept {
    try { LoggingSystem::instance().write(level,subsystem,event,fields); }
    catch (...) {}
}

} // namespace hud
