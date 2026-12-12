#include "desktop_surface.hpp"
#include "desktop_surface_dpi.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include "logging_system.hpp"
#include "native_menu_retarget.hpp"
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <exdisp.h>
#include <servprov.h>
#include <shlguid.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace hud {
namespace {
std::uint64_t regionArea(const PixelRect& rectangle) {
    const auto width=std::int64_t(rectangle.right)-rectangle.left;
    const auto height=std::int64_t(rectangle.bottom)-rectangle.top;
    return width>0 && height>0?std::uint64_t(width)*std::uint64_t(height):0;
}

void removeCoveredRegionRuns(std::vector<PixelRect>& fixed,std::vector<PixelRect>& changing) {
    const auto inverted=[](const PixelRect& run) { return run.left>run.right || run.top>run.bottom; };
    if (std::ranges::any_of(fixed,inverted) || std::ranges::any_of(changing,inverted)) return;
    const auto cover=std::ranges::max_element(fixed,{},regionArea);
    if (cover==fixed.end() || !regionArea(*cover)) return;
    const auto rectangle=*cover;
    const auto covered=[&](const PixelRect& run) {
        return run.left<run.right && run.top<run.bottom && rectangle.left<=run.left && rectangle.top<=run.top &&
            run.right<=rectangle.right && run.bottom<=rectangle.bottom;
    };
    // Keep the covering rectangle in the static union. A contained run in
    // either list adds no pixels to this window's final region.
    std::erase_if(fixed,[&](const PixelRect& run) { return run!=rectangle && covered(run); });
    std::erase_if(changing,covered);
}
}
void DesktopSurfaceSystem::hideHost(unsigned surface) {
    auto& host=hosts_.at(surface);
    if (host.window) ShowWindow(host.window,SW_HIDE);
    host.bounds.reset(); host.regions.clear(); host.staticRegions.clear();
    host.changingRegions.clear(); host.exclusions.clear(); host.cachedRegions.clear();
    host.paintExpanded=false;
}
bool DesktopSurfaceSystem::PaintExpansion::expand(unsigned surface,const DesktopSurfacePlacement& placement,PixelRect coverage) {
    auto& host=owner_.hosts_.at(surface);
    if (!host.bounds || !IsWindowVisible(host.window) || host.origin.x!=placement.origin.x || host.origin.y!=placement.origin.y ||
        host.raster.cx!=placement.size.cx || host.raster.cy!=placement.size.cy || host.placementScreen!=placement.screen) return true;
    const auto local=placement.local(coverage);
    if (local.width()<=0 || local.height()<=0) return true;
    struct Region {
        HRGN handle{};
        ~Region() { if (handle) DeleteObject(handle); }
    } current{CreateRectRgn(0,0,0,0)},extra{CreateRectRgn(local.left,local.top,local.right,local.bottom)},
        hole{CreateRectRgn(0,0,0,0)};
    if (!current.handle || !extra.handle || !hole.handle) return false;
    ScopedDesktopDpiContext windowDpi(host.window);
    if (GetWindowRgn(host.window,current.handle)==ERROR) return false;
    for (const auto& exclusion:host.exclusions) {
        const auto r=placement.local(exclusion);
        if (!SetRectRgn(hole.handle,r.left,r.top,r.right,r.bottom) ||
            CombineRgn(extra.handle,extra.handle,hole.handle,RGN_DIFF)==ERROR) return false;
    }
    const auto added=CombineRgn(extra.handle,extra.handle,current.handle,RGN_DIFF);
    if (added==NULLREGION) return true;
    if (added==ERROR || CombineRgn(extra.handle,current.handle,extra.handle,RGN_OR)==ERROR ||
        !SetWindowRgn(host.window,extra.handle,TRUE)) return false;
    extra.handle=nullptr;
    auto& previous=previous_[surface];
    if (!previous.region) previous={host.window,std::exchange(current.handle,nullptr),host.paintExpanded};
    host.paintExpanded=true;
    return true;
}
void DesktopSurfaceSystem::PaintExpansion::finish(bool restore) noexcept {
    for (unsigned surface=0;surface<previous_.size();++surface) {
        auto& previous=previous_[surface];
        if (!previous.region) continue;
        auto& host=owner_.hosts_[surface];
        if (restore && host.window==previous.window && host.paintExpanded) {
            ScopedDesktopDpiContext windowDpi(host.window);
            if (SetWindowRgn(host.window,previous.region,TRUE)) {
                previous.region=nullptr;
                host.paintExpanded=previous.expanded;
            }
        }
        if (previous.region) DeleteObject(previous.region);
        previous={};
    }
}
bool DesktopSurfaceSystem::displayHost(unsigned surface,PixelRect bounds,const DesktopSurfacePlacement& placement,
    double dpi,std::vector<PixelRect> staticRegions,std::vector<PixelRect> changingRegions,
    const std::vector<PixelRect>& appbarExclusions,
    const DesktopSurfaceParent* frontParent) {
    auto& host=hosts_.at(surface);
    if (!host.window) return false;
    const bool placementChanged=host.origin.x!=placement.origin.x || host.origin.y!=placement.origin.y ||
        host.raster.cx!=placement.size.cx || host.raster.cy!=placement.size.cy ||
        !(host.placementScreen==placement.screen) || host.scaleX!=placement.scaleX || host.scaleY!=placement.scaleY;
    const bool boundsChanged=!host.bounds || !(*host.bounds==bounds);
    const bool dpiChanged=host.dpi!=dpi;
    if (boundsChanged || placementChanged) {
        ScopedDesktopDpiContext windowDpi(host.window);
        if (!SetWindowPos(host.window,nullptr,placement.origin.x,placement.origin.y,placement.size.cx,placement.size.cy,
            SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOCOPYBITS)) return false;
    }
    if (host.paintExpanded || boundsChanged || placementChanged || dpiChanged || host.staticRegions!=staticRegions ||
        host.changingRegions!=changingRegions || host.exclusions!=appbarExclusions) {
        std::vector<PixelRect> combinedRegions=staticRegions;
        combinedRegions.insert(combinedRegions.end(),changingRegions.begin(),changingRegions.end());
        std::vector<PixelRect> nextExclusions=appbarExclusions;
        if (boundsChanged || placementChanged || dpiChanged) host.cachedRegions.clear();
        const auto rasterize=[&](const std::vector<PixelRect>& source) {
            std::vector<PixelRect> output; output.reserve(source.size());
            for (const auto& rectangle:source)
                output.push_back(placement.local({rectangle.left+bounds.left,rectangle.top+bounds.top,
                    rectangle.right+bounds.left,rectangle.bottom+bounds.top}));
            return output;
        };
        auto rasterStatic=rasterize(staticRegions),rasterChanging=rasterize(changingRegions);
        if (desktopSurface(surface)) removeCoveredRegionRuns(rasterStatic,rasterChanging);
        const auto region=host.cachedRegions.create(rasterStatic,rasterChanging); if (!region) return false;
        for (const auto& hole:appbarExclusions) {
            const auto local=placement.local(hole);
            const auto part=CreateRectRgn(local.left,local.top,local.right,local.bottom);
            if (!part) { DeleteObject(region); return false; }
            const auto result=CombineRgn(region,region,part,RGN_DIFF); DeleteObject(part);
            if (result==ERROR) { DeleteObject(region); return false; }
        }
        ScopedDesktopDpiContext windowDpi(host.window);
        if (!SetWindowRgn(host.window,region,TRUE)) { DeleteObject(region); return false; }
        host.regions=std::move(combinedRegions);
        host.staticRegions=std::move(staticRegions);
        host.changingRegions=std::move(changingRegions);
        host.exclusions=std::move(nextExclusions);
        host.paintExpanded=false;
    }
    host.bounds=bounds; host.origin=placement.origin; host.raster=placement.size;
    host.placementScreen=placement.screen; host.scaleX=placement.scaleX; host.scaleY=placement.scaleY; host.dpi=dpi;
    if (!IsWindowVisible(host.window)) {
        ShowWindow(host.window,SW_SHOWNOACTIVATE);
        if (desktopSurface(surface)) position(host.window,frontParent);
    }
    return true;
}
namespace {
bool windowClass(HWND window,const wchar_t* expected) {
    wchar_t name[128]{};
    return GetClassNameW(window,name,static_cast<int>(sizeof(name)/sizeof(*name))) &&
        lstrcmpW(name,expected)==0;
}
DWORD windowProcess(HWND window) {
    DWORD process{};
    if (window) GetWindowThreadProcessId(window,&process);
    return process;
}
bool uncloaked(HWND window) {
    DWORD cloaked{};
    return FAILED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) || !cloaked;
}
bool behindIconView(HWND worker,HWND iconView) {
    if (worker==iconView || IsChild(worker,iconView) || IsChild(iconView,worker)) return false;
    // Explorer may use top-level WorkerWs or nested WorkerWs. Compare the two
    // branches under their common parent, without assuming a fixed shell tree.
    auto iconBranch=iconView;
    for (unsigned iconDepth=0;iconBranch && iconDepth<32;++iconDepth) {
        const auto iconParent=GetAncestor(iconBranch,GA_PARENT);
        auto workerBranch=worker;
        for (unsigned workerDepth=0;workerBranch && workerDepth<32;++workerDepth) {
            const auto workerParent=GetAncestor(workerBranch,GA_PARENT);
            if (iconParent==workerParent) {
                if (iconBranch==workerBranch) return false;
                unsigned visited{};
                for (auto next=GetWindow(iconBranch,GW_HWNDNEXT);next && visited++<4096;
                     next=GetWindow(next,GW_HWNDNEXT)) {
                    if (next==workerBranch) return true;
                }
                return false;
            }
            if (!workerParent || workerParent==GetDesktopWindow()) break;
            workerBranch=workerParent;
        }
        if (!iconParent || iconParent==GetDesktopWindow()) break;
        iconBranch=iconParent;
    }
    return false;
}
struct DesktopDiscovery {
    DWORD process{};
    unsigned topLevels{}, descendants{};
    std::vector<HWND> workers, iconViews;
    void collect(HWND window) {
        if (windowProcess(window)!=process) return;
        if (windowClass(window,L"WorkerW")) workers.push_back(window);
        else if (windowClass(window,L"SHELLDLL_DefView")) iconViews.push_back(window);
    }
    static BOOL CALLBACK descendant(HWND window,LPARAM data) {
        auto& self=*reinterpret_cast<DesktopDiscovery*>(data);
        if (++self.descendants>4096) return FALSE;
        self.collect(window);
        return TRUE;
    }
    static BOOL CALLBACK topLevel(HWND window,LPARAM data) {
        auto& self=*reinterpret_cast<DesktopDiscovery*>(data);
        if (++self.topLevels>4096) return FALSE;
        if (windowProcess(window)!=self.process) return TRUE;
        if (!windowClass(window,L"Progman") && !windowClass(window,L"WorkerW")) return TRUE;
        self.collect(window);
        if (self.descendants<4096) EnumChildWindows(window,descendant,data);
        return TRUE;
    }
};
DesktopSurfaceParent discoverDesktopParent(DWORD process) {
    DesktopDiscovery discovery; discovery.process=process;
    EnumWindows(DesktopDiscovery::topLevel,reinterpret_cast<LPARAM>(&discovery));
    for (const auto iconView:discovery.iconViews) {
        const auto root=GetAncestor(iconView,GA_ROOT);
        if (!IsWindowVisible(root) || !uncloaked(root)) continue;
        const auto front=GetAncestor(iconView,GA_PARENT);
        if (windowProcess(front)!=process || (!windowClass(front,L"Progman") && !windowClass(front,L"WorkerW"))) continue;
        for (const auto worker:discovery.workers) {
            bool containsIcons{};
            for (const auto otherView:discovery.iconViews)
                if (IsChild(worker,otherView)) { containsIcons=true; break; }
            if (containsIcons) continue;
            if (IsWindowVisible(worker) && uncloaked(worker) && behindIconView(worker,iconView))
                return {worker,iconView,process,front};
        }
    }
    return {};
}
}
bool DesktopSurfaceSystem::parentAlive(const DesktopSurfaceParent& parent) {
    const auto shell=GetShellWindow();
    return parent.window && parent.iconView && IsWindow(parent.window) && IsWindow(parent.iconView) &&
        parent.explorerProcess && windowProcess(shell)==parent.explorerProcess &&
        windowProcess(parent.window)==parent.explorerProcess && windowProcess(parent.iconView)==parent.explorerProcess &&
        windowClass(parent.window,L"WorkerW") && windowClass(parent.iconView,L"SHELLDLL_DefView") &&
        IsWindowVisible(parent.window) && uncloaked(parent.window) && behindIconView(parent.window,parent.iconView) &&
        IsWindow(parent.frontWindow) && GetAncestor(parent.iconView,GA_PARENT)==parent.frontWindow &&
        windowProcess(parent.frontWindow)==parent.explorerProcess &&
        (windowClass(parent.frontWindow,L"Progman") || windowClass(parent.frontWindow,L"WorkerW"));
}
DesktopSurfaceParent DesktopSurfaceSystem::findParent(bool createWorker) {
    const auto shell=GetShellWindow();
    const auto process=windowProcess(shell);
    if (!shell || !process) {
        if (createWorker) try { HUD_LOG_EVENT(LogLevel::Error,"desktop","explorer_unavailable",
            {{"errorCode","DESKTOP_HOST_FAILED"}}); } catch (...) {}
        return {};
    }
    if (auto parent=discoverDesktopParent(process)) return parent;
    if (!createWorker) return {};
    const auto progman=FindWindowW(L"Progman",nullptr);
    if (!progman || windowProcess(progman)!=process) {
        try { HUD_LOG_EVENT(LogLevel::Error,"desktop","progman_unavailable",
            {{"explorerPid",process},{"errorCode","DESKTOP_HOST_FAILED"}}); } catch (...) {}
        return {};
    }
    // Explicitly approved Explorer integration: ask the shell to expose its
    // wallpaper WorkerW. Bound every send so Explorer cannot hang the HUD.
    DWORD_PTR result{};
    SendMessageTimeoutW(progman,0x052c,0,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,1000,&result);
    if (auto parent=discoverDesktopParent(process)) return parent;
    SendMessageTimeoutW(progman,0x052c,0x0d,0,SMTO_ABORTIFHUNG|SMTO_BLOCK,500,&result);
    SendMessageTimeoutW(progman,0x052c,0x0d,1,SMTO_ABORTIFHUNG|SMTO_BLOCK,500,&result);
    auto parent=discoverDesktopParent(process);
    try { HUD_LOG_EVENT(parent.window?LogLevel::Info:LogLevel::Error,"desktop","host_discovery",
        {{"explorerPid",process},{"found",parent.window!=nullptr},
         {"errorCode",parent.window?"":"DESKTOP_HOST_FAILED"}}); } catch (...) {}
    return parent;
}
bool DesktopSurfaceSystem::iconExclusions(const DesktopSurfaceParent& parent,std::vector<RECT>& physicalRects) {
    physicalRects.clear();
    if (!desktopSurfaceParentAlive(parent)) return false;
    // This is the documented Shell view route (SWC_DESKTOP: Vista+,
    // IFolderView item positions/spacing: XP+), not ListView IPC or remote memory.
    Microsoft::WRL::ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,
        IID_PPV_ARGS(&windows)))) return false;
    VARIANT location{},root{};
    location.vt=VT_I4; location.lVal=CSIDL_DESKTOP;
    long shellHandle{};
    Microsoft::WRL::ComPtr<IDispatch> dispatch;
    if (windows->FindWindowSW(&location,&root,SWC_DESKTOP,&shellHandle,SWFO_NEEDDISPATCH,&dispatch)!=S_OK || !dispatch)
        return false;
    Microsoft::WRL::ComPtr<::IServiceProvider> provider;
    Microsoft::WRL::ComPtr<IShellBrowser> browser;
    Microsoft::WRL::ComPtr<IShellView> shellView;
    Microsoft::WRL::ComPtr<IFolderView> folderView;
    if (FAILED(dispatch.As(&provider)) ||
        FAILED(provider->QueryService(SID_STopLevelBrowser,IID_PPV_ARGS(&browser))) ||
        FAILED(browser->QueryActiveShellView(&shellView)) || FAILED(shellView.As(&folderView))) return false;
    HWND viewWindow{};
    if (FAILED(shellView->GetWindow(&viewWindow)) || !IsWindow(viewWindow) ||
        windowProcess(viewWindow)!=parent.explorerProcess ||
        (viewWindow!=parent.iconView && !IsChild(parent.iconView,viewWindow) && !IsChild(viewWindow,parent.iconView)))
        return false;
    if (!IsWindowVisible(parent.iconView) || !IsWindowVisible(viewWindow)) return true;
    POINT spacing{};
    int count{};
    if (FAILED(folderView->GetSpacing(&spacing)) || spacing.x<=0 || spacing.y<=0 ||
        spacing.x>16384 || spacing.y>16384 || FAILED(folderView->ItemCount(SVGIO_ALLVIEW,&count)) ||
        count<0 || count>8192) return false;
    ScopedDesktopDpiContext context(viewWindow);
    if (!context) return false;
    std::vector<RECT> result; result.reserve(static_cast<size_t>(count));
    for (int index=0;index<count;++index) {
        PITEMID_CHILD item{};
        const auto itemResult=folderView->Item(index,&item);
        POINT position{};
        const auto positionResult=SUCCEEDED(itemResult) && item?folderView->GetItemPosition(item,&position):E_FAIL;
        CoTaskMemFree(item);
        if (FAILED(positionResult)) return false;
        // Include the surrounding cell and label space. The conservative margin
        // gives desktop icons click priority even when an icon overlaps a widget.
        constexpr LONG limit=1<<26;
        if (position.x < -limit || position.x > limit || position.y < -limit || position.y > limit) return false;
        const auto rectangle=desktopClientRectToPhysical(viewWindow,{position.x-spacing.x/2,
            position.y-spacing.y/4,position.x+spacing.x,position.y+spacing.y});
        if (!rectangle) return false;
        if (!IsRectEmpty(&*rectangle)) result.push_back(*rectangle);
    }
    int finalCount{};
    if (!desktopSurfaceParentAlive(parent) || FAILED(folderView->ItemCount(SVGIO_ALLVIEW,&finalCount)) ||
        finalCount!=count) return false;
    physicalRects=std::move(result);
    return true;
}
struct DesktopIconLookup::State {
    struct Request {
        DesktopSurfaceParent parent;
        std::uint64_t revision;
    };

    State(HWND window,UINT message) : owner(window),ready(message) {
        if (!wake) throw HRESULT_FROM_WIN32(GetLastError());
    }
    ~State() { CloseHandle(wake); }

    HANDLE wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    std::mutex mutex;
    HWND owner;
    UINT ready;
    bool busy{};
    std::optional<Request> pending;
    std::optional<Result> result;
};

DesktopIconLookup::DesktopIconLookup(HWND owner,UINT ready) : state_(std::make_shared<State>(owner,ready)) {
    // Only the private thread state survives a stuck RPC. It has no Probe,
    // other UI pointers or resources owned by the controller.
    std::thread(run,state_).detach();
}

DesktopIconLookup::~DesktopIconLookup() {
    std::lock_guard lock(state_->mutex);
    state_->owner=nullptr;
    state_->pending.reset();
    SetEvent(state_->wake);
}

bool DesktopIconLookup::submit(DesktopSurfaceParent parent,std::uint64_t revision) {
    std::lock_guard lock(state_->mutex);
    if (state_->busy) return false;
    if (!SetEvent(state_->wake)) return false;
    state_->pending.emplace(State::Request{parent,revision});
    state_->busy=true;
    return true;
}

std::optional<DesktopIconLookup::Result> DesktopIconLookup::take() {
    std::lock_guard lock(state_->mutex);
    auto result=std::exchange(state_->result,std::nullopt);
    if (result) state_->busy=false;
    return result;
}

void DesktopIconLookup::run(std::shared_ptr<State> state) {
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    bool stopped=false;
    while (!stopped) {
        const auto wait=MsgWaitForMultipleObjectsEx(1,&state->wake,INFINITE,QS_ALLINPUT,MWMO_INPUTAVAILABLE);
        if (wait==WAIT_OBJECT_0+1) {
            MSG message;
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) { stopped=true; break; }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            continue;
        }
        if (wait!=WAIT_OBJECT_0) break;
        std::optional<State::Request> request;
        {
            std::lock_guard lock(state->mutex);
            if (!state->owner) break;
            request=std::exchange(state->pending,std::nullopt);
        }
        if (!request) continue;
        Result result{request->revision,false,{}};
        try {
            std::vector<RECT> snapshot;
            if (SUCCEEDED(com) && desktopIconExclusions(request->parent,snapshot)) {
                result.rectangles.reserve(snapshot.size());
                for (const auto& icon:snapshot)
                    result.rectangles.push_back({icon.left,icon.top,icon.right,icon.bottom});
                result.readable=true;
            }
        } catch (...) { result.rectangles.clear(); }
        {
            std::lock_guard lock(state->mutex);
            if (!state->owner) break;
            state->result=std::move(result);
            if (!PostMessageW(state->owner,state->ready,0,0) && IsWindow(state->owner))
                SendNotifyMessageW(state->owner,state->ready,0,0);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
}

HWND DesktopSurfaceSystem::autoHideAppbar(const RECT& monitor,UINT* edge) {
    for (UINT side=ABE_LEFT;side<=ABE_BOTTOM;++side) {
        APPBARDATA data{sizeof(data)}; data.uEdge=side; data.rc=monitor;
        if (const auto window=reinterpret_cast<HWND>(SHAppBarMessage(ABM_GETAUTOHIDEBAREX,&data))) {
            if (edge) *edge=side;
            return window;
        }
    }
    return nullptr;
}
bool DesktopSurfaceSystem::position(HWND window,const DesktopSurfaceParent* frontParent) {
    if (!IsWindow(window)) return false;
    const bool child=(GetWindowLongPtrW(window,GWL_STYLE)&WS_CHILD)!=0;
    if (frontParent) {
        const auto parent=frontParent->frontWindow,iconView=frontParent->iconView;
        const auto valid=[&] {
            return child && window!=iconView && IsWindow(window) && IsWindow(parent) && IsWindow(iconView) &&
                windowProcess(window)==GetCurrentProcessId() &&
                frontParent->explorerProcess && windowProcess(parent)==frontParent->explorerProcess &&
                windowProcess(iconView)==frontParent->explorerProcess &&
                GetAncestor(window,GA_PARENT)==parent && GetAncestor(iconView,GA_PARENT)==parent;
        };
        if (!valid()) return false;
        unsigned visited{};
        for (auto sibling=GetTopWindow(parent);sibling && visited++<4096;sibling=GetWindow(sibling,GW_HWNDNEXT)) {
            // Preserve every unrelated sibling's order when already above icons.
            if (sibling==window) return true;
            if (sibling==iconView) {
                if (!valid()) return false;
                const auto beforeIcons=GetWindow(iconView,GW_HWNDPREV);
                if (beforeIcons==window) return true;
                // Move only our child, directly before DefView and below any
                // peers already above it. Their next notification is a no-op.
                return SetWindowPos(window,beforeIcons?beforeIcons:HWND_TOP,0,0,0,0,
                    SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOCOPYBITS)!=FALSE;
            }
        }
        return false;
    }
    if (child) {
        // The back wallpaper host retains priority over wallpaper siblings.
        if (GetTopWindow(GetParent(window))==window) return true;
        return SetWindowPos(window,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|
            SWP_NOACTIVATE|SWP_NOCOPYBITS)!=FALSE;
    }
    const auto shell=GetShellWindow();
    DWORD shellProcess{}; GetWindowThreadProcessId(shell,&shellProcess);
    // A top-level input proxy must stay above the desktop roots even when
    // Show Desktop leaves another visible application below those roots.
    // Limit the application anchor search to windows above the shell desktop.
    const auto desktop=findParent(false);
    const auto frontRoot=desktop.frontWindow?GetAncestor(desktop.frontWindow,GA_ROOT):nullptr;
    const auto backRoot=desktop.window?GetAncestor(desktop.window,GA_ROOT):nullptr;
    const auto shellRoot=shell?GetAncestor(shell,GA_ROOT):nullptr;
    HWND lowestApplication{};
    HWND desktopRoot{};
    unsigned visited{};
    for (auto other=GetTopWindow(nullptr);other && visited++<4096;other=GetWindow(other,GW_HWNDNEXT)) {
        if (other==frontRoot || other==backRoot || other==shellRoot) { desktopRoot=other; break; }
        if (other==window || !IsWindowVisible(other) || IsIconic(other) || GetWindow(other,GW_OWNER)) continue;
        const auto extended=GetWindowLongPtrW(other,GWL_EXSTYLE);
        if (extended&(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE)) continue;
        DWORD process{}; GetWindowThreadProcessId(other,&process);
        if (process==shellProcess && !(GetWindowLongPtrW(other,GWL_STYLE)&WS_CAPTION) && !(extended&WS_EX_APPWINDOW)) continue;
        DWORD cloaked{};
        if (SUCCEEDED(DwmGetWindowAttribute(other,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) continue;
        lowestApplication=other;
    }
    if (!desktopRoot) return false;
    const auto beforeDesktop=GetWindow(desktopRoot,GW_HWNDPREV);
    const HWND order=lowestApplication?lowestApplication:
        ((beforeDesktop && !(GetWindowLongPtrW(beforeDesktop,GWL_EXSTYLE)&WS_EX_TOPMOST))?beforeDesktop:HWND_TOP);
    if (order==window || (lowestApplication && GetWindow(lowestApplication,GW_HWNDNEXT)==window)) return true;
    return SetWindowPos(window,order,0,0,0,0,
        SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOCOPYBITS)!=FALSE;
}
namespace {
struct ShellMenu {
    Microsoft::WRL::ComPtr<IContextMenu> menu;
    Microsoft::WRL::ComPtr<IContextMenu2> menu2;
    Microsoft::WRL::ComPtr<IContextMenu3> menu3;
    HWND owner{}; HMENU popup{}; bool hooked{};
    ~ShellMenu() {
        if (hooked) RemoveWindowSubclass(owner,procedure,reinterpret_cast<UINT_PTR>(this));
        if (popup) DestroyMenu(popup);
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
        const auto self=reinterpret_cast<ShellMenu*>(data);
        if (message==WM_INITMENUPOPUP || message==WM_DRAWITEM || message==WM_MEASUREITEM || message==WM_MENUCHAR) {
            LRESULT result{};
            if (self->menu3 && SUCCEEDED(self->menu3->HandleMenuMsg2(message,wp,lp,&result))) return result;
            if (self->menu2 && message!=WM_MENUCHAR && SUCCEEDED(self->menu2->HandleMenuMsg(message,wp,lp))) return 0;
        }
        return DefSubclassProc(window,message,wp,lp);
    }
};
}
bool DesktopSurfaceSystem::showContextMenu(HWND owner,POINT point,canvas_menu::Retarget* retarget) {
    Microsoft::WRL::ComPtr<IShellFolder> desktop;
    if (FAILED(SHGetDesktopFolder(&desktop))) return false;
    ShellMenu context; context.owner=owner;
    if (FAILED(desktop->CreateViewObject(owner,IID_PPV_ARGS(&context.menu)))) return false;
    context.menu.As(&context.menu3); context.menu.As(&context.menu2);
    context.popup=CreatePopupMenu(); if (!context.popup) return false;
    if (FAILED(context.menu->QueryContextMenu(context.popup,0,1,0x7fff,CMF_NORMAL))) return false;
    context.hooked=SetWindowSubclass(owner,ShellMenu::procedure,reinterpret_cast<UINT_PTR>(&context),reinterpret_cast<DWORD_PTR>(&context))!=FALSE;
    if (!context.hooked) return false;
    SetForegroundWindow(owner);
    const auto selected=canvas_menu::trackNativePopup(context.popup,TPM_RETURNCMD|TPM_RIGHTBUTTON,owner,point,retarget);
    PostMessageW(owner,WM_NULL,0,0);
    if (!selected) return true;
    CMINVOKECOMMANDINFOEX command{sizeof(command)};
    command.fMask=CMIC_MASK_UNICODE|CMIC_MASK_PTINVOKE;
    command.hwnd=owner; command.lpVerb=MAKEINTRESOURCEA(selected-1); command.lpVerbW=MAKEINTRESOURCEW(selected-1);
    command.nShow=SW_SHOWNORMAL; command.ptInvoke=point;
    return SUCCEEDED(context.menu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&command)));
}
DesktopSurfaceParent findDesktopSurfaceParent(bool createWorker) { return DesktopSurfaceSystem::findParent(createWorker); }
bool desktopSurfaceParentAlive(const DesktopSurfaceParent& parent) { return DesktopSurfaceSystem::parentAlive(parent); }
bool desktopIconExclusions(const DesktopSurfaceParent& parent,std::vector<RECT>& physicalRects) {
    return DesktopSurfaceSystem::iconExclusions(parent,physicalRects);
}
bool positionDesktopSurface(HWND window,const DesktopSurfaceParent* frontParent) {
    return DesktopSurfaceSystem::position(window,frontParent);
}
HWND autoHideDesktopAppbar(const RECT& monitor,UINT* edge) { return DesktopSurfaceSystem::autoHideAppbar(monitor,edge); }
std::vector<PixelRect> visibleDesktopTaskbars(const Screen& screen) {
    const auto explorer=windowProcess(GetShellWindow());
    if (!explorer) return {};

    std::vector<PixelRect> taskbars;
    for (const auto* name:{L"Shell_TrayWnd",L"Shell_SecondaryTrayWnd"}) {
        for (HWND window=nullptr;(window=FindWindowExW(nullptr,window,name,nullptr));) {
            if (windowProcess(window)!=explorer || !IsWindowVisible(window) || !uncloaked(window)) continue;
            MONITORINFO monitor{sizeof(monitor)};
            const auto display=MonitorFromWindow(window,MONITOR_DEFAULTTONULL);
            RECT frame{},visible{};
            // DWM's frame is in physical pixels, including on a mixed-DPI desktop.
            if (!display || !GetMonitorInfoW(display,&monitor) ||
                FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))) ||
                !IntersectRect(&visible,&frame,&monitor.rcMonitor)) continue;
            const auto& bounds=monitor.rcMonitor;
            const PixelRect pixels{bounds.left,bounds.top,bounds.right,bounds.bottom};
            const auto viewport=std::ranges::find(screen.monitors,pixels,&MonitorViewport::pixels);
            const auto dpi=viewport==screen.monitors.end()?screen.dpi:viewport->dpi;
            const auto revealStrip=std::max(2,static_cast<int>(std::lround(2*dpi/96)));
            // Explorer can leave a narrow reveal strip while its taskbar is hidden.
            if (std::min(visible.right-visible.left,visible.bottom-visible.top)<=revealStrip) continue;
            taskbars.push_back({visible.left,visible.top,visible.right,visible.bottom});
        }
    }
    return taskbars;
}
bool showDesktopContextMenu(HWND owner,POINT point,canvas_menu::Retarget* retarget) {
    return DesktopSurfaceSystem::showContextMenu(owner,point,retarget);
}
}
