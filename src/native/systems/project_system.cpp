#include "project_system.hpp"
#if !WALLPAPER_HUD_STUDIO
#include "../compatibility_case.hpp"
#if HUD_DISTRIBUTION_BUILD
#include "../user_profile_paths.hpp"
#include "maintenance_gate.hpp"
#endif
#endif
#if WALLPAPER_HUD_STUDIO
#include "../command_line.hpp"
#include "../studio_profile_boundary.hpp"
#endif
#include "../diagnostics.hpp"
#if WALLPAPER_HUD_STUDIO
#include "../drag_monitor.hpp"
#endif
#include "../favorites.hpp"
#include "../image.hpp"
#include "../logging_system.hpp"
#include "native/domains/persistence/persistence_system.hpp"
#include "../runtime_requirements.hpp"
#if WALLPAPER_HUD_STUDIO
#include "../telemetry.hpp"
#endif
#include "native/domains/scene/action_system.hpp"

#include <objbase.h>
#include <shellapi.h>
#include <utility>

namespace hud {
int ProjectSystem::pumpMessages(const RouteMessage& route,HWND playbackWindow,UINT playbackMessage) {
    const auto dispatch=[&](MSG& message) {
        if (route(message)) return;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    };
    while (true) {
        MSG message{};
        if (!PeekMessageW(&message,nullptr,0,0,PM_NOREMOVE)) {
            if (MsgWaitForMultipleObjectsEx(0,nullptr,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE)!=WAIT_FAILED) continue;
            const auto error=GetLastError();
            try { HUD_LOG_EVENT(LogLevel::Error,"message_pump","wait_for_message_failed",{{"errorCode","MESSAGE_PUMP_FAILED"},
                {"win32",error}}); } catch (...) {}
            return 1;
        }
        if (message.hwnd==playbackWindow && message.message==playbackMessage) {
            // Keep the wake queued while yielding to one input. The input can
            // enter a modal loop that needs to dispatch this same generation.
            MSG input{};
            if (PeekMessageW(&input,nullptr,0,0,PM_REMOVE|PM_QS_INPUT)) {
                if (input.message==WM_QUIT) return static_cast<int>(input.wParam);
                dispatch(input);
                MSG pending{};
                if (!IsWindow(playbackWindow) || !PeekMessageW(&pending,nullptr,0,0,PM_NOREMOVE) ||
                    pending.hwnd!=playbackWindow || pending.message!=playbackMessage || pending.wParam!=message.wParam)
                    continue;
            }
        }
        if (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
            if (message.message==WM_QUIT) return static_cast<int>(message.wParam);
            dispatch(message);
        }
    }
}

#if WALLPAPER_HUD_STUDIO
void ProjectSystem::stopWorkers(ImageLoader* image,TelemetrySampler* telemetry,DragMonitor* monitor,
    ActionSystem& actions,ProbeStateStore* state) {
    HUD_LOG_EVENT(LogLevel::Info,"lifecycle","workers_stop_requested");
    if (image) image->stop();
    if (telemetry) telemetry->stop();
    if (monitor) monitor->stop();
    actions.stopWorker();
    if (state) state->stop();
}
#endif

void ProjectSystem::stopWorkers(ImageLoader* image,ActionSystem& actions,ProbeStateStore* state) {
    HUD_LOG_EVENT(LogLevel::Info,"lifecycle","workers_stop_requested");
    if (image) image->stop();
    actions.stopWorker();
    if (state) state->stop();
}

#if WALLPAPER_HUD_STUDIO
bool ProjectSystem::workersStopped(const ImageLoader* image,bool imageStopped,const TelemetrySampler* telemetry,
    bool telemetryStopped,const DragMonitor* monitor,bool monitorStopped,const ActionSystem& actions,
    const ProbeStateStore* state,bool stateStopped) {
    return (!image || imageStopped) && (!telemetry || telemetryStopped) && (!monitor || monitorStopped) &&
        (!actions.hasWorker() || actions.workerStopped()) && (!state || stateStopped);
}
#endif

bool ProjectSystem::workersStopped(const ImageLoader* image,bool imageStopped,const ActionSystem& actions,
    const ProbeStateStore* state,bool stateStopped) {
    return (!image || imageStopped) && (!actions.hasWorker() || actions.workerStopped()) &&
        (!state || stateStopped);
}

#if WALLPAPER_HUD_STUDIO
void ProjectSystem::releaseWorkers(std::unique_ptr<ImageLoader>& image,std::unique_ptr<TelemetrySampler>& telemetry,
    std::unique_ptr<DragMonitor>& monitor,ActionSystem& actions,std::unique_ptr<ProbeStateStore>& state) {
    image.reset();
    telemetry.reset();
    monitor.reset();
    actions.releaseWorker();
    state.reset();
    HUD_LOG_EVENT(LogLevel::Info,"lifecycle","workers_released");
}
#endif

void ProjectSystem::releaseWorkers(std::unique_ptr<ImageLoader>& image,ActionSystem& actions,
    std::unique_ptr<ProbeStateStore>& state) {
    image.reset();
    actions.releaseWorker();
    state.reset();
    HUD_LOG_EVENT(LogLevel::Info,"lifecycle","workers_released");
}

int ProjectSystem::run(RunHud runHud) const {
    // The external observer must not initialize COM, controls or the renderer.
    int argumentCount{};
    auto arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (!arguments) return 1;
#if WALLPAPER_HUD_STUDIO
    const bool commandMode=argumentCount>1 && std::wstring(arguments[1])==L"--command-file";
#else
    const bool commandMode=false;
#endif
    if (!commandMode && !runtime::supportedOperatingSystem()) {
        LocalFree(arguments);
        MessageBoxW(nullptr,runtime::unsupportedOperatingSystemMessage(),L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
        return ERROR_OLD_WIN_VERSION;
    }
#if !WALLPAPER_HUD_STUDIO
    if (argumentCount==3 && std::wstring_view(arguments[1])==L"--compatibility-case") {
        const auto request=std::filesystem::path(arguments[2]);LocalFree(arguments);
        return runCompatibilityCase(request);
    }
#endif
#if WALLPAPER_HUD_STUDIO
    if (argumentCount > 1 && std::wstring(arguments[1]) == L"--drag-monitor") {
        const int result = runDragMonitor(argumentCount, arguments);
        LocalFree(arguments);
        return result;
    }
    if (argumentCount > 1 && std::wstring(arguments[1]) == L"--command-file") {
        const int result=runInternalCommand(argumentCount,arguments);
        LocalFree(arguments); return result;
    }
#endif
#if !WALLPAPER_HUD_STUDIO && HUD_DISTRIBUTION_BUILD
    InstalledUserProfilePaths releaseProfile;
    try {
        releaseProfile=currentInstalledUserProfilePaths();
    } catch (...) {
        LocalFree(arguments);
        MessageBoxW(nullptr,L"DMeloper's Wallpaper HUD 사용자 폴더를 찾지 못했습니다.",L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
        return ERROR_PATH_NOT_FOUND;
    }
    // Setup acquires the same gate only after the updated app has saved and exited.
    const auto maintenanceGate=setup::acquireMaintenanceGate(releaseProfile.localRoot);
    if (!maintenanceGate) {
        LocalFree(arguments);
        MessageBoxW(nullptr,L"DMeloper's Wallpaper HUD 사용자 폴더를 열지 못했습니다. 앱이나 설치가 실행 중이면 작업을 마친 뒤 다시 시작하세요.",
            L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
        return ERROR_BUSY;
    }
#endif
#if WALLPAPER_HUD_STUDIO
    try {
        std::filesystem::path root;
        for (int i=1;i+1<argumentCount;++i) {
            if (std::wstring_view(arguments[i])==L"--probe-state-file") {
                root=checkedStudioStatePath(arguments[i+1]).parent_path(); break;
            }
            if (std::wstring_view(arguments[i])==L"--smoke-report")
                root=std::filesystem::absolute(arguments[i+1]).parent_path();
        }
        if (!root.empty()) LoggingSystem::instance().initialize(root);
    } catch (...) {} // Diagnostics cannot prevent the HUD from starting.
#endif
    LocalFree(arguments);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) {
        try { HUD_LOG_EVENT(LogLevel::Error,"startup","com_initialize_failed",{{"errorCode","STARTUP_COM_FAILED"},
            {"hresult",static_cast<std::int32_t>(com)}}); } catch (...) {}
        if constexpr (developmentLoggingAvailable) LoggingSystem::instance().shutdown();
        return 1;
    }
    int result = 1;
    try {
        int count{};
        auto args = CommandLineToArgvW(GetCommandLineW(), &count);
        if (!args) throw HRESULT_FROM_WIN32(GetLastError());
        ProjectLaunchOptions options;
        bool valid = true;
#if WALLPAPER_HUD_STUDIO
        for (int i = 1; i < count; ++i) {
            const std::wstring arg(args[i]);
            if (arg == L"--image-probe") continue;
            if (arg == L"--probe-state-file" && i+1<count) { options.stateFile=args[++i]; continue; }
            if (arg == L"--dev-resume" && i+1<count) { options.devResume=args[++i]; continue; }
            if (arg == L"--smoke-no-gpu-metrics") { options.disableGpuMetrics = true; continue; }
            if ((arg == L"--smoke-image" || arg == L"--smoke-report") && i + 1 < count) {
                (arg == L"--smoke-image" ? options.smokeImage : options.smokeReport) = args[++i];
            } else valid = false;
        }
#else
        valid=count==1;
#endif
        LocalFree(args);
#if WALLPAPER_HUD_STUDIO
        if (!valid || options.smokeImage.empty() != options.smokeReport.empty() ||
            (options.disableGpuMetrics && options.smokeImage.empty()) ||
            (!options.stateFile.empty() && !options.smokeImage.empty())) {
            try { HUD_LOG_EVENT(LogLevel::Error,"startup","invalid_arguments",{{"errorCode","STARTUP_INVALID_ARGUMENT"}}); }
            catch (...) {}
            MessageBoxW(nullptr, L"WallpaperHUDStudio.exe --image-probe", L"Image 검증 실행", MB_OK | MB_ICONINFORMATION);
            result = 2;
        } else {
            if (!options.stateFile.empty()) options.stateFile=checkedStudioStatePath(options.stateFile).wstring();
            result=runHud(std::move(options));
        }
#else
        if (!valid) {
            MessageBoxW(nullptr,L"DMeloper's Wallpaper HUD는 명령줄 개발 옵션을 지원하지 않습니다.",L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONINFORMATION);
            result=2;
        } else result=runHud(std::move(options));
#endif
    } catch (HRESULT error) {
        try { HUD_LOG_EVENT(LogLevel::Error,"startup","launch_failed",{{"errorCode","STARTUP_FAILED"},
            {"hresult",static_cast<std::int32_t>(error)}}); } catch (...) {}
#if WALLPAPER_HUD_STUDIO
        const auto message = error==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION)?
            std::wstring(L"프로필을 사용하는 앱이 실행 중입니다. Studio 첫 데이터 복사 중에는 사용자 앱을 정상 종료한 뒤 다시 시작하세요. 복사가 끝난 후에는 두 앱을 함께 실행할 수 있습니다."):
            L"검증 프로그램을 시작하지 못했습니다. " + hresultText(error);
#else
        const auto message=L"프로그램을 시작하지 못했습니다. " + hresultText(error);
#endif
        MessageBoxW(nullptr, message.c_str(), L"DMeloper's Wallpaper HUD", MB_OK | MB_ICONERROR);
    } catch (...) {
        try { HUD_LOG_EVENT(LogLevel::Error,"startup","launch_failed",{{"errorCode","STARTUP_FAILED"}}); }
        catch (...) {}
#if WALLPAPER_HUD_STUDIO
        MessageBoxW(nullptr, L"검증 프로그램에 오류가 발생했습니다.", L"DMeloper's Wallpaper HUD", MB_OK | MB_ICONERROR);
#else
        const bool korean=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_KOREAN;
        MessageBoxW(nullptr,korean?L"프로그램에 오류가 발생했습니다.":L"An error occurred in the application.",
            L"DMeloper's Wallpaper HUD",MB_OK|MB_ICONERROR);
#endif
    }
    try { HUD_LOG_EVENT(LogLevel::Info,"startup","process_exit",{{"exitCode",result}}); } catch (...) {}
    if constexpr (developmentLoggingAvailable) LoggingSystem::instance().shutdown();
    CoUninitialize();
    return result;
}
}
