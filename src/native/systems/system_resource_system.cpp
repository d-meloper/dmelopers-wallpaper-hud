#include "system_resource_system.hpp"

#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace hud {
namespace {
using Clock = std::chrono::steady_clock;

std::optional<double> fraction(double used, double total) {
    if (!std::isfinite(used) || !std::isfinite(total) || used < 0 || total <= 0 || used > total) return {};
    return used / total;
}

bool decimal(std::wstring_view value) {
    return !value.empty() && std::all_of(value.begin(), value.end(),
        [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}
bool hexadecimal(std::wstring_view value) {
    if (value.size() < 3 || value.substr(0, 2) != L"0x") return false;
    return std::all_of(value.begin() + 2, value.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') ||
            (c >= L'A' && c <= L'F');
    });
}

// PDH GPU Engine instance: pid_N_luid_0xHEX_0xHEX_phys_N_eng_N_engtype_NAME.
// Drop only PID; the remaining identity denotes one physical adapter/engine.
// Unknown instance formats cannot be safely combined into a system total.
std::optional<std::wstring> physicalEngine(std::wstring_view name) {
    if (name.substr(0, 4) != L"pid_") return {};
    const auto luid = name.find(L"_luid_", 4);
    if (luid == name.npos || !decimal(name.substr(4, luid - 4))) return {};
    const auto phys = name.find(L"_phys_", luid + 6);
    if (phys == name.npos) return {};
    const auto luidValue = name.substr(luid + 6, phys - luid - 6);
    const auto half = luidValue.find(L'_');
    if (half == luidValue.npos || !hexadecimal(luidValue.substr(0, half)) ||
        !hexadecimal(luidValue.substr(half + 1))) return {};
    const auto engine = name.find(L"_eng_", phys + 6);
    if (engine == name.npos || !decimal(name.substr(phys + 6, engine - phys - 6))) return {};
    const auto type = name.find(L"_engtype_", engine + 5);
    if (type == name.npos || !decimal(name.substr(engine + 5, type - engine - 5))) return {};
    const auto typeName = name.substr(type + 9);
    if (typeName.empty() || !std::all_of(typeName.begin(), typeName.end(), [](wchar_t c) {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') ||
            (c >= L'A' && c <= L'Z') || c == L'_';
    })) return {};
    return std::wstring(name.substr(luid, type - luid));
}

class PdhQuery {
public:
    explicit PdhQuery(const wchar_t* path) : path_(path) {}
    ~PdhQuery() { close(); }
    PdhQuery(const PdhQuery&) = delete;
    PdhQuery& operator=(const PdhQuery&) = delete;

    bool collect() {
        if (!counter_) {
            if (Clock::now() < retryAfter_) return false;
            if (PdhOpenQueryW(nullptr, 0, &query_) != ERROR_SUCCESS) { fail(); return false; }
            if (PdhAddEnglishCounterW(query_, path_, 0, &counter_) != ERROR_SUCCESS) { fail(); return false; }
            baseline_ = false;
        }
        if (PdhCollectQueryData(query_) != ERROR_SUCCESS) { fail(); return false; }
        return true;
    }
    PDH_HCOUNTER counter() const { return counter_; }
    bool hasBaseline() const { return baseline_; }
    void markBaseline() { baseline_ = true; }
private:
    void close() {
        if (query_) PdhCloseQuery(query_);
        query_ = nullptr;
        counter_ = nullptr;
        baseline_ = false;
    }
    void fail() { close(); retryAfter_ = Clock::now() + std::chrono::seconds(2); }

    const wchar_t* path_;
    PDH_HQUERY query_{};
    PDH_HCOUNTER counter_{};
    bool baseline_{};
    Clock::time_point retryAfter_{};
};

std::optional<std::wstring> diskDirectory(std::wstring_view drive) {
    if (!drive.empty()) {
        if (drive.size() != 2 || drive[1] != L':' ||
            !((drive[0] >= L'A' && drive[0] <= L'Z') || (drive[0] >= L'a' && drive[0] <= L'z'))) return {};
        const wchar_t letter = drive[0] >= L'a' ? wchar_t(drive[0] - L'a' + L'A') : drive[0];
        return std::wstring{letter, L':', L'\\'};
    }
    std::wstring path(260, L'\0');
    auto length = GetWindowsDirectoryW(path.data(), static_cast<UINT>(path.size()));
    if (!length) return {};
    if (length >= path.size()) {
        path.resize(static_cast<std::size_t>(length) + 1);
        length = GetWindowsDirectoryW(path.data(), static_cast<UINT>(path.size()));
        if (!length || length >= path.size()) return {};
    }
    path.resize(length);
    return path;
}
} // namespace

struct SystemResourceSystem::Impl {
    PdhQuery cpu{L"\\Processor Information(_Total)\\% Processor Time"};
    PdhQuery gpu{L"\\GPU Engine(*)\\Utilization Percentage"};
    std::map<std::wstring, PDH_RAW_COUNTER> previousGpu;
    std::vector<std::byte> gpuBuffer;
    Clock::time_point cpuAttemptedAt{},gpuAttemptedAt{};
    SystemResourceReading cpuCached,gpuCached;
    bool cpuAttempted{},gpuAttempted{};

    SystemResourceReading selectedCpu() {
        const auto now=Clock::now();
        if (!cpuAttempted || now>=cpuAttemptedAt+std::chrono::seconds(1)) {
            cpuCached.usage=sampleCpu().value_or(-1.0);
            cpuAttempted=true;cpuAttemptedAt=Clock::now();
        }
        return cpuCached;
    }

    SystemResourceReading selectedGpu() {
        const auto now=Clock::now();
        if (!gpuAttempted || now>=gpuAttemptedAt+std::chrono::seconds(1)) {
            gpuCached.usage=sampleGpu().value_or(-1.0);
            gpuAttempted=true;gpuAttemptedAt=Clock::now();
        }
        return gpuCached;
    }

    std::optional<double> sampleCpu() {
        if (!cpu.collect()) return {};
        if (!cpu.hasBaseline()) { cpu.markBaseline(); return {}; }
        DWORD type{};
        PDH_FMT_COUNTERVALUE value{};
        if (PdhGetFormattedCounterValue(cpu.counter(), PDH_FMT_DOUBLE, &type, &value) != ERROR_SUCCESS ||
            (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) ||
            !std::isfinite(value.doubleValue) || value.doubleValue < 0) return {};
        return std::clamp(value.doubleValue / 100.0, 0.0, 1.0);
    }

    std::optional<double> sampleGpu() {
        if (!gpu.collect()) { previousGpu.clear(); return {}; }
        DWORD bytes{}, count{};
        DWORD status{PDH_NO_DATA};
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            bytes = count = 0;
            status = PdhGetRawCounterArrayW(gpu.counter(), &bytes, &count, nullptr);
            if (status != PDH_MORE_DATA || !bytes || bytes > 4 * 1024 * 1024) break;
            gpuBuffer.resize(bytes);
            status = PdhGetRawCounterArrayW(gpu.counter(), &bytes, &count,
                reinterpret_cast<PDH_RAW_COUNTER_ITEM_W*>(gpuBuffer.data()));
            if (status != PDH_MORE_DATA) break;
        }
        if (status != ERROR_SUCCESS || !count || count > gpuBuffer.size() / sizeof(PDH_RAW_COUNTER_ITEM_W)) {
            previousGpu.clear(); return {};
        }
        const auto* items = reinterpret_cast<const PDH_RAW_COUNTER_ITEM_W*>(gpuBuffer.data());
        std::map<std::wstring, PDH_RAW_COUNTER> next;
        std::map<std::wstring, double> engineUsage;
        bool incomplete = previousGpu.empty();
        for (DWORD i = 0; i < count; ++i) {
            const auto& raw = items[i].RawValue;
            const auto identity = items[i].szName ? physicalEngine(items[i].szName) : std::nullopt;
            if (!identity || (raw.CStatus != PDH_CSTATUS_VALID_DATA && raw.CStatus != PDH_CSTATUS_NEW_DATA) ||
                raw.FirstValue < 0 || raw.SecondValue <= 0) { previousGpu.clear(); return {}; }
            const auto [current, inserted] = next.emplace(items[i].szName, raw);
            if (!inserted) { previousGpu.clear(); return {}; }
            const auto old = previousGpu.find(current->first);
            if (old == previousGpu.end() || raw.FirstValue < old->second.FirstValue ||
                raw.SecondValue <= old->second.SecondValue) { incomplete = true; continue; }
            const auto busy = static_cast<double>(raw.FirstValue - old->second.FirstValue);
            const auto elapsed = static_cast<double>(raw.SecondValue - old->second.SecondValue);
            engineUsage[*identity] += busy / elapsed;
        }
        previousGpu = std::move(next);
        if (incomplete || engineUsage.empty()) return {};
        double busiest{};
        for (const auto& [identity, usage] : engineUsage) {
            (void)identity;
            if (!std::isfinite(usage) || usage < 0) return {};
            busiest = std::max(busiest, usage);
        }
        return std::clamp(busiest, 0.0, 1.0);
    }
};

SystemResourceSystem::SystemResourceSystem() : impl_(std::make_unique<Impl>()) {}
SystemResourceSystem::~SystemResourceSystem() = default;

SystemResourceSnapshot SystemResourceSystem::sampleShared() {
    return sampleSelected(true,true,true,true);
}

SystemResourceSnapshot SystemResourceSystem::sampleSelected(bool cpu,bool gpu,bool ram,bool battery) {
    SystemResourceSnapshot result;
    if (cpu) result.cpu=impl_->selectedCpu();
    if (gpu) result.gpu=impl_->selectedGpu();

    if (ram) {
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory)) {
            if (const auto available = fraction(static_cast<double>(memory.ullAvailPhys),
                static_cast<double>(memory.ullTotalPhys))) result.ram.usage = 1.0 - *available;
        }
    }

    if (battery) {
        SYSTEM_POWER_STATUS power{};
        if (GetSystemPowerStatus(&power) && power.BatteryFlag != 255) {
            if (power.BatteryFlag & 128) result.battery.usage = 0.0;
            else if (power.BatteryLifePercent <= 100)
                result.battery.usage = 1.0 - static_cast<double>(power.BatteryLifePercent) / 100.0;
        }
    }
    return result;
}

SystemResourceReading SystemResourceSystem::sampleDisk(std::wstring_view drive) {
    SystemResourceReading result;
    if (const auto directory = diskDirectory(drive)) {
        ULARGE_INTEGER total{}, totalFree{};
        if (GetDiskFreeSpaceExW(directory->c_str(), nullptr, &total, &totalFree)) {
            if (const auto remaining = fraction(static_cast<double>(totalFree.QuadPart),
                static_cast<double>(total.QuadPart))) result.usage = 1.0 - *remaining;
        }
    }
    return result;
}

SystemResourceSnapshot SystemResourceSystem::sample(std::wstring_view drive) {
    auto result=sampleShared();
    result.disk=sampleDisk(drive);
    return result;
}

} // namespace hud
