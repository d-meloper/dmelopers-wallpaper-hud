#include "drag_monitor.hpp"
#include "logging_system.hpp"
#include <tlhelp32.h>
#include <array>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace hud {
namespace {
struct Handle {
    HANDLE value{};
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    ~Handle() { reset(); }
    void reset() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); value = nullptr; }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};
struct WireResult {
    std::uint64_t sequence{};
    DWORD monitorPid{}, valid{};
    double seconds{}, hudMs{}, hudPercent{}, dwmPercent{}, monitorPercent{};
};
struct Shared {
    std::uint64_t magic{0x4844554452414701ull}, sequence{};
    WireResult result;
};
struct View {
    Shared* value{};
    ~View() { if (value) UnmapViewOfFile(value); }
};
std::optional<std::uint64_t> cpuTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!process || !GetProcessTimes(process, &created, &exited, &kernel, &user)) return {};
    return ((std::uint64_t(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
           ((std::uint64_t(user.dwHighDateTime) << 32) | user.dwLowDateTime);
}
HANDLE openDwm(HANDLE target) {
    DWORD session{};
    if (!ProcessIdToSessionId(GetProcessId(target), &session)) return nullptr;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W entry{sizeof(entry)};
    if (snapshot.value == INVALID_HANDLE_VALUE || !Process32FirstW(snapshot.value, &entry)) return nullptr;
    do {
        DWORD candidateSession{};
        if (_wcsicmp(entry.szExeFile, L"dwm.exe") == 0 &&
            ProcessIdToSessionId(entry.th32ProcessID, &candidateSession) && candidateSession == session)
            return OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
    } while (Process32NextW(snapshot.value, &entry));
    return nullptr;
}
}

struct DragMonitor::State {
    HWND owner;
    UINT ready, result, stopped;
    Handle target, mapping, beginEvent, endEvent, shutdown, readyEvent, resultEvent, pending, process, job;
    View view;
    DWORD pid{};
    std::mutex mutex;
    std::optional<DragMeasurement> latest;
    std::jthread listener; // joined before events/views are destroyed

    State(HWND window, UINT readyMessage, UINT resultMessage, UINT stoppedMessage)
        : owner(window), ready(readyMessage), result(resultMessage), stopped(stoppedMessage) {
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        target.value = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, TRUE, GetCurrentProcessId());
        mapping.value = CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE, 0, sizeof(Shared), nullptr);
        beginEvent.value = CreateEventW(&security, FALSE, FALSE, nullptr);
        endEvent.value = CreateEventW(&security, FALSE, FALSE, nullptr);
        shutdown.value = CreateEventW(&security, TRUE, FALSE, nullptr);
        readyEvent.value = CreateEventW(&security, FALSE, FALSE, nullptr);
        resultEvent.value = CreateEventW(&security, FALSE, FALSE, nullptr);
        pending.value = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!pending.value) throw HRESULT_FROM_WIN32(GetLastError());
        std::array handles{target.value, mapping.value, beginEvent.value, endEvent.value,
                           shutdown.value, readyEvent.value, resultEvent.value};
        for (auto h : handles) if (!h) throw HRESULT_FROM_WIN32(GetLastError());
        view.value = static_cast<Shared*>(MapViewOfFile(mapping.value, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
        if (!view.value) throw HRESULT_FROM_WIN32(GetLastError());
        *view.value = Shared{};
        job.value = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits)))
            throw HRESULT_FROM_WIN32(GetLastError());
        wchar_t executable[32768]{};
        if (!GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable))))
            throw HRESULT_FROM_WIN32(GetLastError());
        std::wostringstream command;
        command << L'"' << executable << L"\" --drag-monitor" << std::hex;
        for (auto h : handles) command << L' ' << reinterpret_cast<std::uintptr_t>(h);
        auto arguments = command.str();
        SIZE_T bytes{};
        InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
        std::vector<unsigned char> storage(bytes);
        const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1, 0, &bytes)) throw HRESULT_FROM_WIN32(GetLastError());
        struct DeleteAttributes {
            LPPROC_THREAD_ATTRIBUTE_LIST p;
            ~DeleteAttributes() { DeleteProcThreadAttributeList(p); }
        } cleanup{attributes};
        if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                handles.data(), sizeof(handles), nullptr, nullptr)) throw HRESULT_FROM_WIN32(GetLastError());
        STARTUPINFOEXW start{};
        start.StartupInfo.cb = sizeof(start);
        start.lpAttributeList = attributes;
        PROCESS_INFORMATION created{};
        if (!CreateProcessW(executable, arguments.data(), nullptr, nullptr, TRUE,
                EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | CREATE_SUSPENDED,
                nullptr, nullptr, &start.StartupInfo, &created)) {
            const auto code=HRESULT_FROM_WIN32(GetLastError());
            try { logEvent(LogLevel::Error,"monitor","helper_start_failed",
                {{"hresult",static_cast<std::int32_t>(code)},{"errorCode","DRAG_MONITOR_FAILED"}}); } catch (...) {}
            throw code;
        }
        process.value = created.hProcess;
        Handle thread(created.hThread);
        pid = created.dwProcessId;
        if (!AssignProcessToJobObject(job.value, process.value)) {
            const auto error = GetLastError();
            // Only this retained, suspended child can reach this failure path.
            TerminateProcess(process.value, error);
            WaitForSingleObject(process.value, 2000);
            try { logEvent(LogLevel::Error,"monitor","helper_job_failed",
                {{"hresult",static_cast<std::int32_t>(HRESULT_FROM_WIN32(error))},
                 {"errorCode","DRAG_MONITOR_FAILED"}}); } catch (...) {}
            throw HRESULT_FROM_WIN32(error);
        }
        if (ResumeThread(thread.value) == DWORD(-1)) {
            const auto code=HRESULT_FROM_WIN32(GetLastError());
            try { logEvent(LogLevel::Error,"monitor","helper_resume_failed",
                {{"hresult",static_cast<std::int32_t>(code)},{"errorCode","DRAG_MONITOR_FAILED"}}); } catch (...) {}
            throw code;
        }
        try { logEvent(LogLevel::Info,"monitor","helper_started",{{"helperPid",pid}}); } catch (...) {}
        listener = std::jthread([this] {
            const HANDLE waits[]{shutdown.value, process.value, readyEvent.value, pending.value, resultEvent.value};
            bool initialized{};
            bool awaitingResult{};
            for (;;) {
                const auto notification = WaitForMultipleObjects(5, waits, FALSE,
                    !initialized ? 8000 : awaitingResult ? 4000 : INFINITE);
                if (notification == WAIT_OBJECT_0 + 2) {
                    initialized = true;
                    try { logEvent(LogLevel::Info,"monitor","helper_ready",{{"helperPid",pid}}); } catch (...) {}
                    PostMessageW(owner, ready, 0, 0);
                } else if (notification == WAIT_OBJECT_0 + 3) {
                    awaitingResult = true;
                } else if (notification == WAIT_OBJECT_0 + 4) {
                    awaitingResult = false;
                    MemoryBarrier();
                    const auto r = view.value->result;
                    DragMeasurement m{r.sequence, r.monitorPid, r.seconds};
                    if (r.valid & 1) { m.hudCpuMs = r.hudMs; m.hudCpuPercent = r.hudPercent; }
                    if (r.valid & 2) m.dwmCpuPercent = r.dwmPercent;
                    if (r.valid & 4) m.monitorCpuPercent = r.monitorPercent;
                    { std::lock_guard lock(mutex); latest = m; }
                    PostMessageW(owner, result, 0, 0);
                } else {
                    if (notification!=WAIT_OBJECT_0) try { logEvent(LogLevel::Error,"monitor","helper_stopped_unexpectedly",
                        {{"helperPid",pid},{"waitResult",notification},{"errorCode","DRAG_MONITOR_FAILED"}}); } catch (...) {}
                    break;
                }
            }
            SetEvent(shutdown.value);
            if (WaitForSingleObject(process.value, 2000) != WAIT_OBJECT_0) {
                job.reset(); // kills only the helper owned by this instance
                WaitForSingleObject(process.value, 1000);
            }
            PostMessageW(owner, stopped, 0, 0);
        });
    }
    ~State() {
        SetEvent(shutdown.value);
        if (listener.joinable()) listener.join();
    }
};

DragMonitor::DragMonitor(HWND owner, UINT ready, UINT result, UINT stopped)
    : state_(std::make_unique<State>(owner, ready, result, stopped)) {}
DragMonitor::~DragMonitor() = default;
void DragMonitor::begin(std::uint64_t sequence) {
    state_->view.value->sequence = sequence;
    MemoryBarrier();
    SetEvent(state_->beginEvent.value);
}
void DragMonitor::end() {
    SetEvent(state_->pending.value); // event-driven completion watchdog; no polling
    SetEvent(state_->endEvent.value);
}
void DragMonitor::stop() { SetEvent(state_->shutdown.value); }
DWORD DragMonitor::processId() const { return state_->pid; }
std::optional<DragMeasurement> DragMonitor::take() {
    std::lock_guard lock(state_->mutex);
    auto result = state_->latest;
    state_->latest.reset();
    return result;
}

int runDragMonitor(int count, wchar_t** args) {
    if (count != 9) return 2;
    std::array<HANDLE, 7> handles{};
    for (std::size_t i = 0; i < handles.size(); ++i) {
        wchar_t* end{};
        const auto value = std::wcstoull(args[i + 2], &end, 16);
        if (end == args[i + 2] || *end || !value) return 2;
        handles[i] = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
    }
    const auto [target, mapping, beginEvent, endEvent, shutdown, readyEvent, resultEvent] = handles;
    View view{static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)))};
    if (!view.value || view.value->magic != Shared{}.magic || !GetProcessId(target)) return 2;
    Handle dwm(openDwm(target));
    const auto processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    LARGE_INTEGER frequency{}, start{};
    if (!processors || !QueryPerformanceFrequency(&frequency)) return 2;
    std::array<std::optional<std::uint64_t>, 3> before;
    std::uint64_t sequence{};
    bool active{};
    SetEvent(readyEvent);
    const HANDLE waits[]{shutdown, target, beginEvent, endEvent};
    for (;;) {
        const auto event = WaitForMultipleObjects(4, waits, FALSE, INFINITE);
        if (event == WAIT_OBJECT_0 + 2) {
            sequence = view.value->sequence;
            QueryPerformanceCounter(&start);
            before = {cpuTime(target), cpuTime(dwm.value), cpuTime(GetCurrentProcess())};
            active = true;
        } else if (event == WAIT_OBJECT_0 + 3) {
            if (!active) continue;
            LARGE_INTEGER end{};
            QueryPerformanceCounter(&end);
            const std::array after{cpuTime(target), cpuTime(dwm.value), cpuTime(GetCurrentProcess())};
            WireResult result{};
            result.sequence = sequence;
            result.monitorPid = GetCurrentProcessId();
            result.seconds = double(end.QuadPart - start.QuadPart) / double(frequency.QuadPart);
            for (unsigned i = 0; i < 3; ++i) {
                if (!before[i] || !after[i] || *after[i] < *before[i] || !(result.seconds > 0)) continue;
                const double ms = double(*after[i] - *before[i]) / 10000.0;
                const double percent = ms / (result.seconds * 1000 * processors) * 100;
                if (!std::isfinite(percent)) continue;
                result.valid |= 1u << i;
                if (i == 0) { result.hudMs = ms; result.hudPercent = percent; }
                else if (i == 1) result.dwmPercent = percent;
                else result.monitorPercent = percent;
            }
            view.value->result = result;
            MemoryBarrier();
            SetEvent(resultEvent);
            active = false;
        } else break;
    }
    return 0;
}
}
