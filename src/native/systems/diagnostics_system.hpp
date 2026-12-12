#pragma once

#include <windows.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <optional>

namespace hud {

enum class DiagnosticEvent : unsigned { DrawBitmap, ImageRedraw, Present, Commit,
    DeviceCreate, SwapchainCreate, ResizeBuffers, Count };
enum class DiagnosticTime : unsigned { Decode, PrepareSubmit, ResourceQuery, UiUpdate, Count };
struct OperationCount { std::uint64_t calls{}, succeeded{}; };
struct DurationReading {
    std::optional<double> recentMs, averageMs, maximumMs;
    std::uint64_t samples{};
    void observe(double value) {
        if (!std::isfinite(value) || value < 0) return;
        recentMs = value;
        ++samples;
        averageMs = averageMs ? *averageMs + (value - *averageMs) / double(samples) : value;
        maximumMs = maximumMs ? (value > *maximumMs ? value : *maximumMs) : value;
    }
};
struct SceneCounts {
    std::uint64_t objects{}, visibleImages{}, renderWindows{}, d3dDevices{}, swapchains{};
    std::uint64_t imageAssets{}, atlasPages{}, decodedBytes{};
};
struct DiagnosticsSnapshot {
    std::uint64_t generation{};
    bool enabled{};
    std::array<OperationCount, static_cast<unsigned>(DiagnosticEvent::Count)> operations{};
    std::array<DurationReading, static_cast<unsigned>(DiagnosticTime::Count)> times{};
};

// One measurement owner shared by the loader, renderer and optional sampler.
// Reset/OFF/ON invalidates in-flight scopes; no previous generation can publish.
class DiagnosticsSystem {
public:
    std::uint64_t token() const { return state_.load(std::memory_order_relaxed); }
    static bool active(std::uint64_t token) { return (token & 1) != 0; }
    std::uint64_t configure(bool enabled, bool reset = false) {
        std::lock_guard lock(mutex_);
        const auto old = state_.load(std::memory_order_relaxed);
        const auto next = ((old & ~std::uint64_t(1)) + 2) | (enabled ? 1 : 0);
        if (reset) { data_ = {}; }
        data_.generation = next;
        data_.enabled = enabled;
        state_.store(next, std::memory_order_relaxed);
        return next;
    }
    void event(DiagnosticEvent event, bool succeeded, std::uint64_t token) {
        if (!active(token)) return;
        std::lock_guard lock(mutex_);
        if (token != state_.load(std::memory_order_relaxed)) return;
        auto& value = data_.operations[static_cast<unsigned>(event)];
        ++value.calls;
        if (succeeded) ++value.succeeded;
    }
    void duration(DiagnosticTime time, double milliseconds, std::uint64_t token) {
        if (!active(token)) return;
        std::lock_guard lock(mutex_);
        if (token == state_.load(std::memory_order_relaxed))
            data_.times[static_cast<unsigned>(time)].observe(milliseconds);
    }
    DiagnosticsSnapshot snapshot() const {
        std::lock_guard lock(mutex_);
        return data_;
    }
private:
    mutable std::mutex mutex_;
    std::atomic<std::uint64_t> state_{3};
    DiagnosticsSnapshot data_{3, true};
};

inline std::optional<double> diagnosticSeconds() {
    static const auto frequency = [] {
        LARGE_INTEGER value{};
        return QueryPerformanceFrequency(&value) ? value.QuadPart : 0LL;
    }();
    LARGE_INTEGER value{};
    if (!frequency || !QueryPerformanceCounter(&value)) return {};
    return double(value.QuadPart) / double(frequency);
}
class DiagnosticScope {
public:
    DiagnosticScope(DiagnosticsSystem* store, DiagnosticTime time, std::uint64_t token = 0)
        : store_(store), time_(time), token_(token ? token : (store ? store->token() : 0)),
          start_(store && DiagnosticsSystem::active(token_) ? diagnosticSeconds() : std::nullopt) {}
    DiagnosticScope(const DiagnosticScope&) = delete;
    DiagnosticScope& operator=(const DiagnosticScope&) = delete;
    ~DiagnosticScope() {
        if (!start_) return;
        if (const auto end = diagnosticSeconds())
            store_->duration(time_, (*end - *start_) * 1000.0, token_);
    }
private:
    DiagnosticsSystem* store_;
    DiagnosticTime time_;
    std::uint64_t token_;
    std::optional<double> start_;
};

struct DiagnosticRates {
    std::array<std::optional<double>, static_cast<unsigned>(DiagnosticEvent::Count)> calls{}, succeeded{};
};
class DiagnosticRateTracker {
public:
    DiagnosticRates observe(const DiagnosticsSnapshot& value, std::optional<double> seconds) {
        DiagnosticRates result;
        if (previous_ && seconds && previousSeconds_ && value.enabled &&
            previous_->generation == value.generation && *seconds > *previousSeconds_) {
            const auto interval = *seconds - *previousSeconds_;
            for (unsigned i = 0; i < value.operations.size(); ++i) {
                result.calls[i] = double(value.operations[i].calls - previous_->operations[i].calls) / interval;
                result.succeeded[i] = double(value.operations[i].succeeded - previous_->operations[i].succeeded) / interval;
            }
        }
        previous_ = value;
        previousSeconds_ = seconds;
        return result;
    }
    void reset() { previous_.reset(); previousSeconds_.reset(); }
private:
    std::optional<DiagnosticsSnapshot> previous_;
    std::optional<double> previousSeconds_;
};
} // namespace hud
