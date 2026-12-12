#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>

namespace hud {
struct DragMeasurement {
    std::uint64_t sequence{};
    DWORD monitorPid{};
    double seconds{};
    std::optional<double> hudCpuMs, hudCpuPercent, dwmCpuPercent, monitorCpuPercent;
};

// Endpoint-only CPU queries run in a child process. The parent listener blocks
// on kernel events; it does not query resources or refresh controls on a timer.
class DragMonitor {
public:
    DragMonitor(HWND owner, UINT ready, UINT result, UINT stopped);
    ~DragMonitor();
    DragMonitor(const DragMonitor&) = delete;
    DragMonitor& operator=(const DragMonitor&) = delete;
    void begin(std::uint64_t sequence);
    void end();
    std::optional<DragMeasurement> take();
    void stop();
    DWORD processId() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

// Private inherited-handle entry point; creates no window, COM or GPU device.
int runDragMonitor(int count, wchar_t** args);
}
