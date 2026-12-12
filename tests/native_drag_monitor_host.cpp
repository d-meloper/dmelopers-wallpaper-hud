// Compile the actual monitor with an opt-in boundary for the isolated fixture.
// Existing callers retain the real API; the isolated entry exercises the
// monitor's existing optional-DWM-unavailable path without enumerating PIDs.
#include <windows.h>
#include <tlhelp32.h>

namespace probe_test::detail {
thread_local bool denyProcessSnapshot{};
HANDLE WINAPI processSnapshot(DWORD flags,DWORD process) {
    if (denyProcessSnapshot) {
        SetLastError(ERROR_ACCESS_DENIED);
        return INVALID_HANDLE_VALUE;
    }
    return ::CreateToolhelp32Snapshot(flags,process);
}
}

#define CreateToolhelp32Snapshot ::probe_test::detail::processSnapshot
#include "../src/native/drag_monitor.cpp"
#undef CreateToolhelp32Snapshot

namespace probe_test {
int runIsolatedDragMonitor(int count,wchar_t** arguments) {
    struct Boundary {
        bool previous{detail::denyProcessSnapshot};
        Boundary() { detail::denyProcessSnapshot=true; }
        ~Boundary() { detail::denyProcessSnapshot=previous; }
    } boundary;
    return hud::runDragMonitor(count,arguments);
}
}
