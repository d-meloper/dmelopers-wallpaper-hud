#include "telemetry.hpp"
#include "logging_system.hpp"

#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace hud {
namespace {
using Clock = std::chrono::steady_clock;
constexpr double mib = 1024.0 * 1024.0;

std::optional<std::uint64_t> processTime() {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return {};
    return ((std::uint64_t(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
           ((std::uint64_t(user.dwHighDateTime) << 32) | user.dwLowDateTime);
}

class GpuCounter {
public:
    explicit GpuCounter(bool disabled) : disabled_(disabled) {}
    ~GpuCounter() { if (query_) PdhCloseQuery(query_); }
    void start() {
        if (disabled_) return;
        if (query_) PdhCloseQuery(query_);
        query_ = nullptr;
        counter_ = nullptr;
        previous_.clear();
        retryAfter_ = Clock::now() + std::chrono::seconds(2);
        status = PdhOpenQueryW(nullptr, 0, &query_);
        if (status != ERROR_SUCCESS) return;
        // PID-delimited wildcard avoids collecting another process's counters
        // and survives engines appearing after the first image is selected.
        prefix_ = L"pid_" + std::to_wstring(GetCurrentProcessId()) + L"_";
        const auto path = L"\\GPU Engine(" + prefix_ + L"*)\\Utilization Percentage";
        status = PdhAddEnglishCounterW(query_, path.c_str(), 0, &counter_);
        if (status == ERROR_SUCCESS) {
            status = PdhCollectQueryData(query_);
            if (status == ERROR_SUCCESS) readCounters(); // baseline for each engine identity
        }
    }
    std::optional<double> sample() {
        engines = 0;
        activeEngines = 0;
        intervalMs.reset();
        totalMs.reset();
        warmingUp = false;
        if (disabled_) return {};
        if (!counter_) {
            if (Clock::now() >= retryAfter_) start();
            return {};
        }
        status = PdhCollectQueryData(query_);
        if (status != ERROR_SUCCESS) {
            previous_.clear();
            return {};
        }
        return readCounters();
    }
    DWORD status{PDH_NO_DATA};
    unsigned engines{}, activeEngines{};
    std::optional<double> intervalMs, totalMs;
    bool warmingUp{};
private:
    std::optional<double> readCounters() {
        DWORD bytes{}, count{};
        // Engine instances can appear between the size query and the read.
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            bytes = count = 0;
            status = PdhGetRawCounterArrayW(counter_, &bytes, &count, nullptr);
            if (status != PDH_MORE_DATA || !bytes || bytes > 4 * 1024 * 1024) break;
            buffer_.resize(bytes);
            status = PdhGetRawCounterArrayW(counter_, &bytes, &count,
                reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(buffer_.data()));
            if (status != PDH_MORE_DATA) break;
        }
        if (status != ERROR_SUCCESS || !count ||
            count > buffer_.size() / sizeof(PDH_RAW_COUNTER_ITEM_W)) {
            previous_.clear();
            if (status == ERROR_SUCCESS) status = PDH_NO_DATA;
            return {};
        }
        const auto* values = reinterpret_cast<const PDH_RAW_COUNTER_ITEM_W*>(buffer_.data());
        std::unordered_map<std::wstring, PDH_RAW_COUNTER> next;
        std::optional<double> busiest;
        double intervalTicks{}, totalTicks{};
        for (DWORD i = 0; i < count; ++i) {
            const auto& item = values[i];
            const auto& raw = item.RawValue;
            if (!item.szName || std::wstring_view(item.szName).find(prefix_) != 0 ||
                (raw.CStatus != PDH_CSTATUS_VALID_DATA && raw.CStatus != PDH_CSTATUS_NEW_DATA) ||
                raw.FirstValue < 0 || raw.SecondValue <= 0) continue;
            const auto [entry, inserted] = next.emplace(item.szName, raw);
            if (!inserted) continue;
            ++engines;
            totalTicks += static_cast<double>(raw.FirstValue);
            const auto old = previous_.find(entry->first);
            if (old == previous_.end() || raw.FirstValue < old->second.FirstValue ||
                raw.SecondValue <= old->second.SecondValue) continue;
            // GPU Engine exposes cumulative busy time and its 100 ns time base.
            // Match samples by name, never by the provider's changing array order.
            const auto busyTicks = raw.FirstValue - old->second.FirstValue;
            const auto elapsedTicks = raw.SecondValue - old->second.SecondValue;
            const auto value = std::clamp(100.0 * static_cast<double>(busyTicks) /
                static_cast<double>(elapsedTicks), 0.0, 100.0);
            intervalTicks += static_cast<double>(busyTicks);
            if (busyTicks) ++activeEngines;
            busiest = busiest ? std::max(*busiest, value) : value;
        }
        previous_ = std::move(next);
        if (engines) totalMs = totalTicks / 10000.0;
        if (busiest) intervalMs = intervalTicks / 10000.0;
        warmingUp = engines && !busiest;
        status = busiest ? ERROR_SUCCESS : (warmingUp ? PDH_INVALID_DATA : PDH_NO_DATA);
        return busiest; // max engine %, never sum engines into an invented GPU total
    }
    bool disabled_;
    PDH_HQUERY query_{};
    PDH_HCOUNTER counter_{};
    std::wstring prefix_;
    std::unordered_map<std::wstring, PDH_RAW_COUNTER> previous_;
    std::vector<std::byte> buffer_;
    Clock::time_point retryAfter_{};
};
} // namespace

TelemetrySampler::TelemetrySampler(HWND window, UINT ready, UINT stopped, bool disableGpu, DiagnosticsStore* diagnostics)
    : window_(window), ready_(ready), stopped_(stopped), disableGpu_(disableGpu), diagnostics_(diagnostics),
      generation_(diagnostics ? diagnostics->token() : 3) {
    if (!DiagnosticsStore::active(generation_)) settled_.store(generation_);
}

TelemetrySampler::~TelemetrySampler() { stop(); } // jthread joins before members are destroyed

void TelemetrySampler::setAdapter(Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter) {
    std::lock_guard lock(mutex_);
    if (!shutdown_ && !workerFailed_ && DiagnosticsStore::active(generation_))
        adapter_ = std::move(adapter); // reuse renderer adapter; no additional D3D device
}

void TelemetrySampler::configure(std::uint64_t generation, bool reset) {
    bool start{};
    bool stopWorker{};
    bool notifyReady{};
    {
        std::lock_guard lock(mutex_);
        generation_ = generation;
        if (reset) ++resetSequence_;
        latest_.reset();
        // Keep an already queued notification leased until take() drains it.
        if (!DiagnosticsStore::active(generation_)) {
            adapter_.Reset();
            if (worker_.joinable()) stopWorker = true;
            else {
                settled_.store(generation_);
                notifyReady = true;
            }
        } else if (!worker_.joinable() && !shutdown_ && !workerFailed_) start = true;
    }
    if (stopWorker) worker_.request_stop();
    if (start) startWorker();
    if (notifyReady) PostMessageW(window_, ready_, 0, 0);
    wake_.notify_all();
}

bool TelemetrySampler::startWorker(bool notifyFailure) {
    if (!samples_) started_ = Clock::now();
    try {
        worker_ = std::jthread([this](std::stop_token token) { run(token); });
        logEvent(LogLevel::Info,"telemetry","worker_started");
        return true;
    } catch (...) {
        try { logEvent(LogLevel::Error,"telemetry","worker_start_failed",
            {{"errorCode","TELEMETRY_WORKER_FAILED"}}); } catch (...) {}
        // Keep the optional measurement owner from throwing through WM_COMMAND.
        workerFailed_ = true;
        {
            std::lock_guard lock(mutex_);
            adapter_.Reset();
        }
        if (notifyFailure) PostMessageW(window_, stopped_, 0, 0);
        return false;
    }
}

TelemetrySampler::StopResult TelemetrySampler::acknowledgeStopped() {
    if (!worker_.joinable()) {
        const bool failed = workerFailed_;
        workerFailed_ = false;
        return failed ? StopResult::Failed : StopResult::Stopped;
    }
    const bool requested = worker_.get_stop_token().stop_requested();
    worker_.join();
    const bool failed = workerFailed_;
    workerFailed_ = false;
    if (!requested || failed) return StopResult::Failed;
    bool restart{};
    {
        std::lock_guard lock(mutex_);
        restart = !shutdown_ && DiagnosticsStore::active(generation_);
        if (!restart) settled_.store(generation_);
    }
    if (restart) {
        if (startWorker(false)) return StopResult::Restarted;
        workerFailed_ = false; // failure is returned by this acknowledgement
        return StopResult::Failed;
    }
    return StopResult::Stopped;
}

std::optional<TelemetrySnapshot> TelemetrySampler::take() {
    std::lock_guard lock(mutex_);
    auto value = latest_ && latest_->generation == generation_ ? std::move(latest_) : std::nullopt;
    latest_.reset();
    notified_ = false;
    return value;
}

void TelemetrySampler::stop() {
    bool stopWorker{};
    bool firstStop{};
    {
        std::lock_guard lock(mutex_);
        firstStop=!shutdown_;
        shutdown_ = true;
        latest_.reset();
        adapter_.Reset();
        stopWorker = worker_.joinable();
    }
    if (stopWorker) worker_.request_stop();
    if (firstStop) logEvent(LogLevel::Info,"telemetry","stop_requested");
    wake_.notify_all();
}

void TelemetrySampler::run(std::stop_token token) {
    // Provider calls run here, never in the input/message thread. Stop wakes
    // the cadence wait immediately; the UI continues until acknowledgement.
    try {
        while (!token.stop_requested()) {
            std::uint64_t generation{};
            {
                std::unique_lock lock(mutex_);
                // Acknowledge OFF only after the previous query/provider has
                // finished. Also acknowledge OFF -> OFF generation changes.
                while (!token.stop_requested() && !DiagnosticsStore::active(generation_)) {
                    const auto idleGeneration = generation_;
                    settled_.store(idleGeneration);
                    PostMessageW(window_, ready_, 0, 0);
                    wake_.wait(lock, token, [this, idleGeneration] { return generation_ != idleGeneration; });
                }
                if (token.stop_requested()) break;
                generation = generation_;
                if (appliedReset_ != resetSequence_) {
                    cpu_ = {}; gpuUse_ = {}; ram_ = {}; privateUse_ = {}; local_ = {}; nonlocal_ = {};
                    samples_ = 0;
                    started_ = Clock::now();
                    appliedReset_ = resetSequence_;
                }
            }
            GpuCounter gpu(disableGpu_);
            {
                DiagnosticScope queryTiming(diagnostics_, DiagnosticTime::ResourceQuery, generation);
                gpu.start();
            }
            auto previous = Clock::now();
            auto previousCpu = processTime();
            auto deadline = previous + std::chrono::milliseconds(500);
            for (;;) {
                {
                    std::unique_lock lock(mutex_);
                    settled_.store(generation);
                    wake_.wait_until(lock, token, deadline, [this, generation] { return generation_ != generation; });
                    if (token.stop_requested() || generation_ != generation) break;
                }
                const auto priorCpu = cpu_, priorGpu = gpuUse_, priorRam = ram_, priorPrivate = privateUse_,
                           priorLocal = local_, priorNonlocal = nonlocal_;
                TelemetrySnapshot snapshot;
                snapshot.generation = generation;
                const auto now = Clock::now();
                snapshot.elapsedSeconds = std::chrono::duration<double>(now - started_).count();
                snapshot.intervalSeconds = std::chrono::duration<double>(now - previous).count();
                snapshot.samples = ++samples_;
                snapshot.gpuDisabled = disableGpu_;
                {
                    DiagnosticScope queryTiming(diagnostics_, DiagnosticTime::ResourceQuery, generation);
                    ++queryCycles_;
                    const auto currentCpu = processTime();
                    const auto processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
                    std::optional<double> percent;
                    if (previousCpu && currentCpu && *currentCpu >= *previousCpu && processors &&
                        snapshot.intervalSeconds > 0)
                        percent = std::clamp(static_cast<double>(*currentCpu - *previousCpu) * 1e-7 /
                            snapshot.intervalSeconds / processors * 100.0, 0.0, 100.0);
                    snapshot.cpuPercent = cpu_.observe(percent);
                    previousCpu = currentCpu;
                    PROCESS_MEMORY_COUNTERS_EX memory{sizeof(memory)};
                    const bool memoryOk = GetProcessMemoryInfo(GetCurrentProcess(),
                        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)) != FALSE;
                    snapshot.workingSetMiB = ram_.observe(memoryOk ?
                        std::optional<double>(memory.WorkingSetSize / mib) : std::nullopt);
                    snapshot.privateMiB = privateUse_.observe(memoryOk ?
                        std::optional<double>(memory.PrivateUsage / mib) : std::nullopt);
                    DWORD handles{};
                    if (GetProcessHandleCount(GetCurrentProcess(), &handles)) snapshot.handles = handles;
                    snapshot.gpuPercent = gpuUse_.observe(gpu.sample());
                    snapshot.gpuStatus = gpu.status;
                    snapshot.gpuEngineCount = gpu.engines;
                    snapshot.gpuActiveEngineCount = gpu.activeEngines;
                    snapshot.gpuIntervalMs = gpu.intervalMs;
                    snapshot.gpuTotalMs = gpu.totalMs;
                    snapshot.gpuWarmingUp = gpu.warmingUp;
                    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter;
                    {
                        std::lock_guard lock(mutex_);
                        adapter = adapter_;
                    }
                    DXGI_QUERY_VIDEO_MEMORY_INFO localInfo{}, nonlocalInfo{};
                    const bool localOk = !disableGpu_ && adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &localInfo));
                    const bool nonlocalOk = !disableGpu_ && adapter && SUCCEEDED(adapter->QueryVideoMemoryInfo(
                        0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &nonlocalInfo));
                    snapshot.gpuLocalMiB = local_.observe(localOk ?
                        std::optional<double>(localInfo.CurrentUsage / mib) : std::nullopt);
                    snapshot.gpuNonlocalMiB = nonlocal_.observe(nonlocalOk ?
                        std::optional<double>(nonlocalInfo.CurrentUsage / mib) : std::nullopt);
                    if (localOk) snapshot.gpuBudgetMiB = localInfo.Budget / mib;
                } // Resource API wall time, separate from UI update wall time.
                bool notify{};
                {
                    std::lock_guard lock(mutex_);
                    if (generation_ != generation) { // reset/OFF during a provider call
                        cpu_ = priorCpu; gpuUse_ = priorGpu; ram_ = priorRam; privateUse_ = priorPrivate;
                        local_ = priorLocal; nonlocal_ = priorNonlocal; --samples_;
                        continue;
                    }
                    latest_ = std::move(snapshot);
                    notify = !notified_;
                    notified_ = true;
                }
                if (notify && !PostMessageW(window_, ready_, 0, 0)) {
                    std::lock_guard lock(mutex_);
                    notified_ = false;
                }
                previous = now;
                // Preserve the 500 ms schedule without replaying missed samples.
                deadline += std::chrono::milliseconds(500);
                if (deadline <= Clock::now()) deadline = Clock::now() + std::chrono::milliseconds(500);
            }
        }
    } catch (...) {
        // Stop this optional diagnostic owner rather than terminate the HUD.
        // The stopped handler shows unavailable metrics; no stale current data.
        workerFailed_ = true;
        try { logEvent(LogLevel::Error,"telemetry","worker_failed",
            {{"errorCode","TELEMETRY_WORKER_FAILED"}}); } catch (...) {}
    }
    bool notifyReady{};
    {
        std::lock_guard lock(mutex_);
        if (!workerFailed_ && !DiagnosticsStore::active(generation_)) {
            settled_.store(generation_);
            notifyReady = true;
        }
    }
    if (notifyReady) PostMessageW(window_, ready_, 0, 0);
    if (workerFailed_) try { logEvent(LogLevel::Error,"telemetry","worker_stopped",
        {{"errorCode","TELEMETRY_WORKER_FAILED"}}); } catch (...) {}
    else logEvent(LogLevel::Info,"telemetry","worker_stopped");
    PostMessageW(window_, stopped_, 0, 0);
}

} // namespace hud
