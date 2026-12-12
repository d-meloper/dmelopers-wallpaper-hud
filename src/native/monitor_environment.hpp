#pragma once
#include <windows.h>
#include "core/responsive_layout.hpp"
#include <map>
#include <string>
#include <vector>

namespace hud {
struct MonitorEnvironmentCounts { std::uint64_t enumerations{},displayConfigReads{},dpiReads{}; };
inline MonitorEnvironmentCounts monitorEnvironmentCounts;
// Read only on startup/display notifications, never from input or animation.
inline std::map<std::wstring,std::wstring> monitorDevicePaths() {
    ++monitorEnvironmentCounts.displayConfigReads;
    std::map<std::wstring,std::wstring> result;
    for (unsigned attempt=0;attempt<3;++attempt) {
        UINT32 paths{},modes{};
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS,&paths,&modes)!=ERROR_SUCCESS) break;
        std::vector<DISPLAYCONFIG_PATH_INFO> connections(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> settings(modes);
        const auto code=QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS,&paths,connections.data(),&modes,settings.data(),nullptr);
        if (code==ERROR_INSUFFICIENT_BUFFER) continue;
        if (code!=ERROR_SUCCESS) break;
        for (UINT32 i=0;i<paths;++i) {
            const auto& path=connections[i];
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
            source.header={DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,sizeof(source),path.sourceInfo.adapterId,path.sourceInfo.id};
            DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
            target.header={DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME,sizeof(target),path.targetInfo.adapterId,path.targetInfo.id};
            if (DisplayConfigGetDeviceInfo(&source.header)==ERROR_SUCCESS &&
                DisplayConfigGetDeviceInfo(&target.header)==ERROR_SUCCESS && target.monitorDevicePath[0])
                result.emplace(source.viewGdiDeviceName,target.monitorDevicePath);
        }
        break;
    }
    return result;
}

inline std::optional<Screen> readMonitorEnvironment() {
    ++monitorEnvironmentCounts.enumerations;
    const auto previous=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (!previous) return {};
    struct Restore { DPI_AWARENESS_CONTEXT previous; ~Restore() { SetThreadDpiAwarenessContext(previous); } } restore{previous};
    struct Read {
        std::vector<MonitorViewport> monitors;
        std::map<std::wstring,std::wstring> paths;
        bool failed{};
        static BOOL CALLBACK next(HMONITOR monitor,HDC,LPRECT,LPARAM data) {
            auto& self=*reinterpret_cast<Read*>(data);
            MONITORINFOEXW info{}; info.cbSize=sizeof(info);
            if (!GetMonitorInfoW(monitor,&info)) { self.failed=true; return FALSE; }
            // GetDpiForWindow is the PMv2-aware API. A hidden, disabled probe
            // obtains this monitor's DPI without moving any presentation HWND.
            const auto probe=CreateWindowExW(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"",WS_POPUP|WS_DISABLED,
                info.rcMonitor.left+1,info.rcMonitor.top+1,1,1,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            ++monitorEnvironmentCounts.dpiReads;
            const auto dpi=probe?GetDpiForWindow(probe):0;
            if (probe) DestroyWindow(probe);
            if (!dpi) { self.failed=true; return FALSE; }
            auto id=std::wstring(info.szDevice);
            if (const auto found=self.paths.find(id);found!=self.paths.end()) id=found->second;
            self.monitors.push_back({std::move(id),
                {info.rcMonitor.left,info.rcMonitor.top,info.rcMonitor.right,info.rcMonitor.bottom},
                {info.rcWork.left,info.rcWork.top,info.rcWork.right,info.rcWork.bottom},double(dpi),1,
                (info.dwFlags&MONITORINFOF_PRIMARY)!=0});
            return TRUE;
        }
    } read{{},monitorDevicePaths()};
    if (!EnumDisplayMonitors(nullptr,nullptr,Read::next,reinterpret_cast<LPARAM>(&read)) || read.failed || read.monitors.empty()) return {};
    Screen result;
    for (const auto& monitor:read.monitors) if (monitor.primary) { result.pixels=monitor.pixels; result.dpi=monitor.dpi; break; }
    if (result.pixels.width()<=0) return {};
    std::sort(read.monitors.begin(),read.monitors.end(),[](const auto& a,const auto& b) { return a.id<b.id; });
    result.monitors=std::move(read.monitors);
    result.clipPixels=result.desktopBounds();
    return result;
}
}
