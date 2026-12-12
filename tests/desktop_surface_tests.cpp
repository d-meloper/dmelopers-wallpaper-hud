#include "native/desktop_surface.hpp"
#include "native/desktop_surface_dpi.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct Window {
    HWND value{};
    ~Window() { if (IsWindow(value)) DestroyWindow(value); }
};
bool same(const RECT& a,const RECT& b) {
    return a.left==b.left && a.top==b.top && a.right==b.right && a.bottom==b.bottom;
}
}
int main() {
    const auto originalContext=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        require(originalContext!=nullptr,"PMv2 context unavailable");
        const auto instance=GetModuleHandleW(nullptr);
        Window parent{CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"HUD isolated parent",WS_POPUP,
            40,50,320,240,nullptr,nullptr,instance,nullptr)};
        require(parent.value!=nullptr,"parent creation failed");
        Window top{CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"HUD isolated 1x1",WS_POPUP,
            0,0,1,1,nullptr,nullptr,instance,nullptr)};
        const hud::PixelRect screen{-640,-480,1920,1080};
        const auto placement=hud::desktopSurfacePlacement(top.value,screen);
        require(placement && placement->origin.x==screen.left && placement->origin.y==screen.top &&
            placement->size.cx==screen.width() && placement->size.cy==screen.height() &&
            placement->scaleX==1 && placement->scaleY==1,"initial 1x1 PMv2 placement blocked by window bounds");
        const auto edgeCell=hud::desktopClientRectToPhysical(parent.value,{-23,-23,91,104});
        require(edgeCell && same(*edgeCell,RECT{40,50,131,154}),
            "top/left icon-cell padding disabled normal input");
        const auto farCell=hud::desktopClientRectToPhysical(parent.value,{300,220,400,300});
        require(farCell && same(*farCell,RECT{340,270,360,290}),
            "bottom/right icon-cell padding was not clipped");
        const auto outsideCell=hud::desktopClientRectToPhysical(parent.value,{-100,-100,-10,-10});
        require(outsideCell && IsRectEmpty(&*outsideCell),"off-view icon invalidated readable Shell data");
        const auto capturedPoint=hud::desktopScreenToPhysical(top.value,{-640,1080});
        require(capturedPoint && capturedPoint->x==-640 && capturedPoint->y==1080,
            "captured PMv2 pointer outside HWND rejected");

        Window wallpaper{CreateWindowExW(0,L"STATIC",L"opaque wallpaper sibling",WS_CHILD,
            0,0,320,240,parent.value,nullptr,instance,nullptr)};
        const auto beforeCreation=GetThreadDpiAwarenessContext();
        Window overlay{hud::createDesktopChildWindow(WS_EX_NOACTIVATE,L"STATIC",L"HUD sibling",WS_CHILD,
            parent.value,instance,nullptr)};
        require(wallpaper.value && overlay.value,"child creation failed");
        require(AreDpiAwarenessContextsEqual(beforeCreation,GetThreadDpiAwarenessContext())!=FALSE,
            "child creation changed caller DPI awareness");
        require(AreDpiAwarenessContextsEqual(GetWindowDpiAwarenessContext(overlay.value),
            GetWindowDpiAwarenessContext(parent.value))!=FALSE,"child DPI differs from parent");
        SetWindowPos(overlay.value,HWND_BOTTOM,11,13,100,80,SWP_NOACTIVATE);
        const auto foreground=GetForegroundWindow();
        RECT before{},after{}; GetWindowRect(overlay.value,&before);
        require(GetWindow(overlay.value,GW_HWNDPREV)!=nullptr,"wallpaper occlusion precondition missing");
        require(hud::positionDesktopSurface(overlay.value),"initial desktop stacking failed");
        GetWindowRect(overlay.value,&after);
        require(GetParent(overlay.value)==parent.value && GetWindow(overlay.value,GW_HWNDPREV)==nullptr,
            "HUD remains below an opaque wallpaper sibling");
        require(same(before,after) && GetForegroundWindow()==foreground,"stacking moved or activated HUD");
        SetWindowPos(wallpaper.value,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
        require(GetWindow(overlay.value,GW_HWNDPREV)==wallpaper.value,"wallpaper reorder precondition missing");
        require(hud::positionDesktopSurface(overlay.value) && GetWindow(overlay.value,GW_HWNDPREV)==nullptr,
            "wallpaper reorder recovery failed");
        DestroyWindow(parent.value);
        require(!IsWindow(overlay.value),"parent teardown did not discard desktop child");
        require(!hud::desktopSurfacePlacement(overlay.value,screen),"destroyed child accepted for placement");
        require(!hud::positionDesktopSurface(nullptr),"invalid HWND accepted");
        std::cout<<"PASS: initial PMv2 geometry, edge icon cells, captured pointer, parent DPI isolation, wallpaper occlusion, reorder recovery, parent teardown\n";
        SetThreadDpiAwarenessContext(originalContext);
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';
        if (originalContext) SetThreadDpiAwarenessContext(originalContext);
        return 1;
    }
}
