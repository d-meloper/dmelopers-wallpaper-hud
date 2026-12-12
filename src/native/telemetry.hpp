#pragma once

#include <windows.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cmath>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include "diagnostics.hpp"

namespace hud {

struct MetricReading {
    std::optional<double> current, average;
    std::uint64_t validSamples{};
};

// Missing/invalid observations never become zero and never erase a valid mean.
// This is the arithmetic mean of valid 500 ms observations, not a peak or EMA.
class MetricAccumulator {
public:
    MetricReading observe(std::optional<double> value) {
        if (value && (!std::isfinite(*value) || *value < 0)) value.reset();
        reading_.current = value;
        if (value) {
            ++reading_.validSamples;
            mean_ += (*value - mean_) / static_cast<double>(reading_.validSamples);
            reading_.average = mean_;
        }
        return reading_;
    }
private:
    MetricReading reading_;
    double mean_{};
};

struct TelemetrySnapshot {
    std::uint64_t generation{};
    MetricReading cpuPercent, gpuPercent, workingSetMiB, privateMiB;
    MetricReading gpuLocalMiB, gpuNonlocalMiB;
    std::optional<double> gpuBudgetMiB, handles;
    std::optional<double> gpuIntervalMs, gpuTotalMs;
    std::uint64_t samples{};
    double elapsedSeconds{}, intervalSeconds{};
    unsigned gpuEngineCount{}, gpuActiveEngineCount{};
    DWORD gpuStatus{};
    bool gpuDisabled{}, gpuWarmingUp{};
};

// Owns at most one interruptible worker while measurement is ON. Its HWND stays
// alive through stoppedMessage. Results are latest-only.
class TelemetrySampler {
public:
    enum class StopResult { Stopped, Restarted, Failed };
    TelemetrySampler(HWND window, UINT readyMessage, UINT stoppedMessage, bool disableGpu = false,
                     DiagnosticsStore* diagnostics = nullptr);
    ~TelemetrySampler();
    TelemetrySampler(const TelemetrySampler&) = delete;
    TelemetrySampler& operator=(const TelemetrySampler&) = delete;
    void setAdapter(Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter);
    void configure(std::uint64_t generation, bool reset);
    std::uint64_t settledGeneration() const { return settled_.load(); }
    std::uint64_t queryCycles() const { return queryCycles_.load(); }
    bool hasWorker() const { return worker_.joinable(); } // UI-thread lifecycle query
    std::optional<TelemetrySnapshot> take();
    // Called for stoppedMessage. Joins a completed worker, resumes an ON
    // request that arrived during stop, or reports worker/startup failure.
    StopResult acknowledgeStopped();
    void stop();
private:
    bool startWorker(bool notifyFailure = true);
    void run(std::stop_token token);
    HWND window_;
    UINT ready_, stopped_;
    bool disableGpu_;
    DiagnosticsStore* diagnostics_{};
    std::uint64_t generation_{3}, resetSequence_{};
    std::atomic<std::uint64_t> settled_{}, queryCycles_{};
    std::mutex mutex_;
    std::condition_variable_any wake_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    std::optional<TelemetrySnapshot> latest_;
    bool notified_{};
    bool shutdown_{};
    std::atomic<bool> workerFailed_{};
    MetricAccumulator cpu_, gpuUse_, ram_, privateUse_, local_, nonlocal_;
    std::chrono::steady_clock::time_point started_{};
    std::uint64_t samples_{}, appliedReset_{};
    std::jthread worker_;
};

} // namespace hud
