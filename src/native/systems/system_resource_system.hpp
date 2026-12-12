#pragma once

#include <memory>
#include <string_view>

namespace hud {

// Valid usage is in [0, 1]; -1 denotes an unavailable reading.
struct SystemResourceReading {
    double usage{-1.0};
    double remaining() const { return usage == -1.0 ? -1.0 : 1.0 - usage; }
};

struct SystemResourceSnapshot {
    SystemResourceReading cpu, gpu, ram, disk, battery;
};

// Caller-owned, synchronous sampler. Successive calls establish CPU/GPU deltas;
// no timer, worker, scene state, or diagnostic measurement switch is involved.
// Calls must be serialized by the owner and should be made off the render path.
class SystemResourceSystem {
public:
    SystemResourceSystem();
    ~SystemResourceSystem();
    SystemResourceSystem(const SystemResourceSystem&) = delete;
    SystemResourceSystem& operator=(const SystemResourceSystem&) = delete;

    // Read system-wide counters once per sampling interval. Disk remains unavailable
    // in this snapshot so callers can add only the drives they actually need.
    SystemResourceSnapshot sampleShared();
    // Collect only the metrics requested by visible bars. CPU/GPU maintain
    // independent one-second PDH baselines; RAM/battery never touch PDH.
    SystemResourceSnapshot sampleSelected(bool cpu,bool gpu,bool ram,bool battery);
    // Empty drive selects the Windows volume. Otherwise require exactly "C:".
    // An invalid/unavailable drive reports usage -1.
    SystemResourceReading sampleDisk(std::wstring_view drive = {});
    // Convenience for callers that need a single drive and all shared readings.
    SystemResourceSnapshot sample(std::wstring_view drive = {});

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace hud
