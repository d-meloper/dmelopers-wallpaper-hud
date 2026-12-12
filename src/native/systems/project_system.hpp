#pragma once

#include <windows.h>
#include <functional>
#include <memory>
#include <string>

namespace hud {
class ImageLoader;
class TelemetrySampler;
class DragMonitor;
class ActionSystem;
class PersistenceSystem;
using ProbeStateStore=PersistenceSystem;
struct ProjectLaunchOptions {
    std::wstring smokeImage, smokeReport, stateFile, devResume;
    bool disableGpuMetrics{};
};

// Owns process entry routing, runtime admission and the COM lifetime around the HUD.
class ProjectSystem {
public:
    using RunHud = std::function<int(ProjectLaunchOptions&&)>;
    using RouteMessage = std::function<bool(MSG&)>;
    int run(RunHud runHud) const;
    static int pumpMessages(const RouteMessage& route,HWND playbackWindow,UINT playbackMessage);
    static void stopWorkers(ImageLoader* image,TelemetrySampler* telemetry,DragMonitor* monitor,
        ActionSystem& actions,ProbeStateStore* state);
    static void stopWorkers(ImageLoader* image,ActionSystem& actions,ProbeStateStore* state);
    static bool workersStopped(const ImageLoader* image,bool imageStopped,const TelemetrySampler* telemetry,
        bool telemetryStopped,const DragMonitor* monitor,bool monitorStopped,const ActionSystem& actions,
        const ProbeStateStore* state,bool stateStopped);
    static bool workersStopped(const ImageLoader* image,bool imageStopped,const ActionSystem& actions,
        const ProbeStateStore* state,bool stateStopped);
    static void releaseWorkers(std::unique_ptr<ImageLoader>& image,std::unique_ptr<TelemetrySampler>& telemetry,
        std::unique_ptr<DragMonitor>& monitor,ActionSystem& actions,std::unique_ptr<ProbeStateStore>& state);
    static void releaseWorkers(std::unique_ptr<ImageLoader>& image,ActionSystem& actions,
        std::unique_ptr<ProbeStateStore>& state);
};
}
