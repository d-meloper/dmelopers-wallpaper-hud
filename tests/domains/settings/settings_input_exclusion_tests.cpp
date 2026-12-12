#include "native/editor_window_utils.hpp"
#include "native/domains/editor/selection_overlay.hpp"
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
unsigned checks{};
std::string phase;
void require(bool value,const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(phase+": "+message);
}
struct PrivateDesktop {
    HDESK previous=GetThreadDesktop(GetCurrentThreadId()),desktop{};
    PrivateDesktop() {
        const auto name=L"HUD.FocusRegions."+std::to_wstring(GetCurrentProcessId());
        desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (!desktop) throw std::runtime_error("cannot create private test desktop");
        if (!SetThreadDesktop(desktop)) { CloseDesktop(desktop);desktop=nullptr;throw std::runtime_error("cannot enter private test desktop"); }
    }
    ~PrivateDesktop() { SetThreadDesktop(previous); if (desktop) CloseDesktop(desktop); }
};
struct DpiContext {
    DPI_AWARENESS_CONTEXT previous=SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    DpiContext() { require(previous!=nullptr,"PMv2 unavailable"); }
    ~DpiContext() { SetThreadDpiAwarenessContext(previous); }
};
struct Window {
    HWND value{};
    Window(DWORD ex,DWORD style,int x,int y,int width,int height,HWND owner=nullptr) {
        value=CreateWindowExW(ex,L"STATIC",L"Isolated input exclusion",style,x,y,width,height,
            owner,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(value!=nullptr,"fixture window creation failed");
    }
    ~Window() { if (IsWindow(value)) DestroyWindow(value); }
};
POINT caption(HWND window) {
    RECT r{}; require(GetWindowRect(window,&r)!=FALSE,"caption bounds unavailable");
    return {r.left+40,r.top+8};
}
POINT client(HWND window) {
    RECT r{}; require(GetClientRect(window,&r)!=FALSE,"client bounds unavailable");
    POINT p{r.right/2,r.bottom/2}; require(ClientToScreen(window,&p)!=FALSE,"client origin unavailable"); return p;
}
bool captures(HWND window,POINT screen) {
    const auto region=CreateRectRgn(0,0,0,0);
    require(region!=nullptr,"region allocation failed");
    const auto kind=GetWindowRgn(window,region);
    RECT bounds{}; const auto positioned=GetWindowRect(window,&bounds);
    const bool result=PtInRegion(region,screen.x-bounds.left,screen.y-bounds.top)!=FALSE;
    DeleteObject(region);
    if (kind==ERROR || !positioned) std::cerr<<"region status kind="<<kind<<" positioned="<<positioned
        <<" valid="<<IsWindow(window)<<" visible="<<IsWindowVisible(window)<<" iconic="<<IsIconic(window)<<" hwnd="<<window<<"\n";
    require(kind!=ERROR && positioned,"installed region unavailable"); return result;
}
void show(HWND window,int x,int y,int width,int height) {
    require(SetWindowPos(window,nullptr,x,y,width,height,SWP_NOACTIVATE|SWP_NOZORDER|SWP_SHOWWINDOW)!=FALSE,
        "fixture placement failed");
}
bool above(HWND front,HWND back) {
    std::array<HWND,4096> visited{};
    std::size_t count{};
    for (auto w=GetTopWindow(nullptr);w && count<visited.size();w=GetWindow(w,GW_HWNDNEXT)) {
        if (std::find(visited.begin(),visited.begin()+count,w)!=visited.begin()+count)
            throw std::runtime_error("fixture Z walk repeated a handle");
        visited[count++]=w;
        if (w==front) return true;
        if (w==back) return false;
    }
    throw std::runtime_error("fixture ordering unavailable");
}
enum class ProxyKind { DesktopSelection, Normal, Topmost };
void runCase(ProxyKind kind,bool fullScreen=false) {
    phase="create proxy kind "+std::to_string(static_cast<unsigned>(kind))+" fullScreen="+std::to_string(fullScreen);
    Window owner(WS_EX_TOOLWINDOW,WS_POPUP,0,0,1,1);
    const auto flags=WS_EX_TOOLWINDOW|WS_EX_LAYERED|
        (kind==ProxyKind::Topmost?WS_EX_TOPMOST|WS_EX_NOACTIVATE:0);
    Window proxy(flags,WS_POPUP,0,0,1,1,kind==ProxyKind::DesktopSelection?nullptr:owner.value);
    Window editor(WS_EX_APPWINDOW,WS_OVERLAPPEDWINDOW,0,0,260,220);
    Window pack(WS_EX_APPWINDOW,WS_OVERLAPPEDWINDOW,0,0,260,220);
    const hud::PixelRect screen{-320,-240,960,720};
    const std::array positive{screen};
    const std::array windows{editor.value,pack.value,HWND{}};
    hud::SelectionOverlay overlay;
    const auto refresh=[&] {
        std::vector<hud::PixelRect> holes{{800,600,900,700}};
        hud::appendVisibleWindowInputExclusions(holes,windows);
        require(overlay.update(proxy.value,screen,holes,positive,fullScreen),"region update failed");
    };
    phase="hidden preload";
    std::vector<hud::PixelRect> preloaded;
    hud::appendVisibleWindowInputExclusions(preloaded,windows);
    require(preloaded.empty(),"hidden preload/null host produced a hole");
    show(editor.value,-120,-100,260,220);
    show(pack.value,300,80,260,260);
    // Seed a routing regression state on a private desktop. The original
    // incident is established separately by the real read-only capture;
    // this fixture does not claim to reproduce the user's event sequence.
    require(SetWindowPos(proxy.value,HWND_TOP,0,0,1,1,SWP_NOACTIVATE|SWP_SHOWWINDOW)!=FALSE,
        "cannot seed private proxy order");
    require(above(proxy.value,editor.value) && above(proxy.value,pack.value),"proxy order precondition missing");
    require(overlay.update(proxy.value,screen,{},positive,fullScreen),"before region update failed");
    require(captures(proxy.value,caption(editor.value)) && captures(proxy.value,client(editor.value)),
        "BEFORE omission does not cover editor caption/client");
    require(captures(proxy.value,caption(pack.value)) && captures(proxy.value,client(pack.value)),
        "BEFORE omission does not cover pack caption/client");
    phase="initial exclusions";
    refresh();
    require(above(proxy.value,editor.value) && above(proxy.value,pack.value),"fix unexpectedly changed fixture Z order");
    for (const auto target:{editor.value,pack.value})
        require(!captures(proxy.value,caption(target)) && !captures(proxy.value,client(target)),"settings input remains intercepted");
    require(captures(proxy.value,{740,400}),"surrounding HUD input was removed");
    require(!captures(proxy.value,{850,650}),"existing global exclusion lost");
    phase="unchanged refresh";
    // Repeated refresh exercises SelectionOverlay's unchanged-region path.
    refresh();
    require(!captures(proxy.value,client(editor.value)),"cached region lost editor exclusion");
    RECT bounds{}; GetWindowRect(editor.value,&bounds);
    require(bounds.left<0 && bounds.top<0,"negative-origin case not exercised");
    const std::array targets{editor.value,pack.value};
    for (std::size_t index=0;index<targets.size();++index) {
        phase="move target "+std::to_string(index);
        const auto target=targets[index],other=targets[1-index];
        const auto oldCaption=caption(target),oldClient=client(target);
        show(target,index?400:0,index?400:300,300,260);refresh();
        require(captures(proxy.value,oldCaption) && captures(proxy.value,oldClient),"moved window retained old hole");
        require(!captures(proxy.value,caption(target)) && !captures(proxy.value,client(target)),"new moved/resized bounds missing");
        const auto moved=client(target);
        phase="hide target "+std::to_string(index);
        ShowWindow(target,SW_HIDE);refresh();
        require(captures(proxy.value,moved),"hidden window retained a hole");
        require(!captures(proxy.value,client(other)),"hiding one window removed the other hole");
        phase="reopen target "+std::to_string(index);
        show(target,index?400:0,index?400:300,300,260);refresh();
        require(!captures(proxy.value,moved),"reopened window missing exclusion");
        phase="minimize target "+std::to_string(index);
        ShowWindow(target,SW_SHOWMINNOACTIVE);require(IsIconic(target)!=FALSE,"minimize precondition failed");refresh();
        require(captures(proxy.value,moved),"minimized window retained a hole");
        phase="restore target "+std::to_string(index);
        ShowWindow(target,SW_RESTORE);refresh();
        require(!captures(proxy.value,client(target)),"restored window missing exclusion");
    }
    phase="destroy editor";
    const auto editorPoint=client(editor.value),packPoint=client(pack.value);
    DestroyWindow(editor.value);refresh();
    require(captures(proxy.value,editorPoint) && !captures(proxy.value,packPoint),"destroying editor lost surviving pack hole");
    phase="destroy pack";
    DestroyWindow(pack.value);refresh();
    require(captures(proxy.value,packPoint),"destroyed pack retained its hole");
    std::vector<hud::PixelRect> retired;
    hud::appendVisibleWindowInputExclusions(retired,windows);
    require(retired.empty(),"destroyed/null hosts produced holes");
    overlay.hide(proxy.value);
    std::cout<<"PASS proxy kind "<<static_cast<unsigned>(kind)<<" fullScreen="<<fullScreen<<": omission baseline, both window holes and lifecycle\n";
}
}
int main() {
    try {
        PrivateDesktop desktop; // No SwitchDesktop or OS input injection.
        DpiContext dpi;
        runCase(ProxyKind::DesktopSelection,true);
        for (const auto kind:{ProxyKind::DesktopSelection,ProxyKind::Normal,ProxyKind::Topmost}) runCase(kind);
        std::cout<<"PASS: "<<checks<<" native region checks; no actual desktop/foreground/input automation\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;
    }
}
