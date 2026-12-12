#include <windows.h>
#include <objbase.h>
#include "native/monitor_environment.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "probe_ui_helpers.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
constexpr hud::ObjectId movingId=101,sentinelId=102,childId=103,grandchildId=104;
constexpr double imageWidth=96,imageHeight=64,outlineWidth=2;
constexpr COLORREF fixtureColour=RGB(0x33,0xaa,0x77);
void require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
bool isNear(double a,double b,double tolerance=1e-7) { return std::abs(a-b)<=tolerance; }
template<class F> bool eventually(F predicate,unsigned timeout=5000) {
    const auto end=GetTickCount64()+timeout;
    do {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (predicate()) return true;
        Sleep(20);
    } while (GetTickCount64()<end);
    return false;
}
struct PointerRestore {
    POINT point{};
    PointerRestore() { require(GetCursorPos(&point)!=FALSE,"cannot retain the current pointer position"); }
    ~PointerRestore() { SetCursorPos(point.x,point.y); }
};
struct App {
    HANDLE process{};
    DWORD pid{};
    HWND controls{},input{};
    bool buttonDown{};
    ~App() {
        releaseButton();
        if (!process) return;
        if (WaitForSingleObject(process,0)==WAIT_TIMEOUT) {
            if (!controls) discover();
            if (controls) { PostMessageW(controls,WM_CANCELMODE,0,0); PostMessageW(controls,WM_CLOSE,0,0); }
            if (WaitForSingleObject(process,15000)==WAIT_TIMEOUT)
                std::cerr<<"FAIL: isolated monitor fixture did not close normally; it was not force-terminated\n";
        }
        CloseHandle(process);
    }
    void discover() {
        EnumWindows([](HWND window,LPARAM data)->BOOL {
            auto& app=*reinterpret_cast<App*>(data);
            DWORD process{}; GetWindowThreadProcessId(window,&process);
            if (process!=app.pid) return TRUE;
            wchar_t name[128]{}; GetClassNameW(window,name,128);
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.Controls") app.controls=window;
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.TopmostInput") app.input=window;
            return TRUE;
        },reinterpret_cast<LPARAM>(this));
    }
    void start(const std::filesystem::path& executable,const std::filesystem::path& state) {
        // The launcher's -Hidden mode also uses SW_HIDE. There is deliberately
        // no unsupported --hidden argument and no normal profile directory.
        auto command=L"\""+executable.wstring()+L"\" --image-probe --probe-state-file \""+state.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION child{};
        require(CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
            nullptr,nullptr,&startup,&child)!=FALSE,"cannot start the isolated hidden monitor fixture");
        process=child.hProcess; pid=child.dwProcessId; CloseHandle(child.hThread);
        require(eventually([&] {
            if (WaitForSingleObject(process,0)!=WAIT_TIMEOUT) throw std::runtime_error("isolated monitor fixture exited during startup");
            discover();
            return controls && input && IsWindowVisible(input) && SendMessageW(controls,hud::devReadyQuery,0,0)==1;
        },20000),"isolated monitor fixture did not become ready");
        require(!IsWindowVisible(controls),"isolated fixture did not retain hidden controller mode");
    }
    RECT inputBounds() const {
        const auto region=CreateRectRgn(0,0,0,0);
        require(region!=nullptr,"cannot inspect the fixture input region");
        const auto kind=GetWindowRgn(input,region);
        RECT bounds{}; const auto box=GetRgnBox(region,&bounds); DeleteObject(region);
        require(kind!=ERROR && kind!=NULLREGION && box!=ERROR && box!=NULLREGION,"fixture input region is empty");
        POINT origin{}; require(ClientToScreen(input,&origin)!=FALSE,"cannot locate the fixture input region");
        OffsetRect(&bounds,origin.x,origin.y); return bounds;
    }
    bool captured() const {
        GUITHREADINFO thread{sizeof(thread)};
        return GetGUIThreadInfo(GetWindowThreadProcessId(controls,nullptr),&thread) && thread.hwndCapture==input;
    }
    void moveCursor(POINT point) const {
        require(SetCursorPos(point.x,point.y)!=FALSE,"physical cursor movement failed");
        POINT actual{}; require(GetCursorPos(&actual) && actual.x==point.x && actual.y==point.y,
            "the requested physical point is not reachable in the current display topology");
    }
    void press(POINT point) {
        require(!buttonDown,"fixture already owns a pointer gesture");
        moveCursor(point);
        // A failed precondition never sends a mouse button to another app or
        // another HUD instance. Topmost fixture input uses MA_NOACTIVATE.
        require(WindowFromPoint(point)==input,"another window covers the fixture input point");
        INPUT event{}; event.type=INPUT_MOUSE; event.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
        require(SendInput(1,&event,sizeof(event))==1,"fixture physical pointer press was rejected");
        buttonDown=true;
        require(eventually([&] { return captured(); }),"fixture did not capture its physical drag");
    }
    void releaseButton() {
        if (!buttonDown) return;
        INPUT event{}; event.type=INPUT_MOUSE; event.mi.dwFlags=MOUSEEVENTF_LEFTUP;
        SendInput(1,&event,sizeof(event)); buttonDown=false;
    }
    void release() {
        releaseButton();
        require(eventually([&] { return !captured(); }),"fixture retained pointer capture after release");
    }
    void click(POINT point) {
        probe_test::selectObject(controls,sentinelId);
        press(point); release();
        require(eventually([&] { return probe_test::selectedObject(controls)==movingId; }),
            "actual pointer click did not select the object at its new physical position");
    }
    void close() {
        require(!buttonDown,"cannot close while a fixture gesture is held");
        PostMessageW(controls,WM_CLOSE,0,0);
        require(WaitForSingleObject(process,15000)==WAIT_OBJECT_0,"fixture did not save and exit normally");
        DWORD exit{}; require(GetExitCodeProcess(process,&exit) && exit==0,"fixture exited with an error");
    }
};
POINT center(RECT rectangle) { return {rectangle.left+(rectangle.right-rectangle.left)/2,rectangle.top+(rectangle.bottom-rectangle.top)/2}; }
POINT center(hud::PixelRect rectangle) { return {rectangle.left+rectangle.width()/2,rectangle.top+rectangle.height()/2}; }
bool imageFits(RECT bounds,const hud::MonitorViewport& monitor) {
    const double factor=monitor.dpi/96*monitor.layoutScale;
    const auto padding=std::ceil(outlineWidth*monitor.dpi/96);
    return isNear(bounds.right-bounds.left,imageWidth*factor,2) && isNear(bounds.bottom-bounds.top,imageHeight*factor,2) &&
        bounds.left>=monitor.workArea.left+padding-1 && bounds.top>=monitor.workArea.top+padding-1 &&
        bounds.right<=monitor.workArea.right-padding+1 && bounds.bottom<=monitor.workArea.bottom-padding+1;
}
enum class Edge { Left,Right,Top,Bottom };
POINT edgePoint(const hud::MonitorViewport& monitor,Edge edge) {
    auto point=center(monitor.workArea);
    if (edge==Edge::Left) point.x=monitor.pixels.left+1;
    if (edge==Edge::Right) point.x=monitor.pixels.right-1;
    if (edge==Edge::Top) point.y=monitor.pixels.top+1;
    if (edge==Edge::Bottom) point.y=monitor.pixels.bottom-1;
    return point;
}
bool croppedAtEdge(RECT bounds,const hud::MonitorViewport& monitor,Edge edge) {
    const auto point=edgePoint(monitor,edge);
    const auto factor=monitor.dpi/96*monitor.layoutScale;
    const auto horizontal=edge==Edge::Left || edge==Edge::Right;
    const auto expectedWidth=horizontal?imageWidth*factor/2:imageWidth*factor;
    const auto expectedHeight=horizontal?imageHeight*factor:imageHeight*factor/2;
    if (!isNear(bounds.right-bounds.left,expectedWidth,3) ||
        !isNear(bounds.bottom-bounds.top,expectedHeight,3)) return false;
    if (edge==Edge::Left) return isNear(bounds.left,point.x-1,2);
    if (edge==Edge::Right) return isNear(bounds.right,point.x+1,2);
    if (edge==Edge::Top) return isNear(bounds.top,point.y-1,2);
    return isNear(bounds.bottom,point.y+1,2);
}
Edge toward(const hud::MonitorViewport& source,const hud::MonitorViewport& target) {
    const auto a=center(source.pixels),b=center(target.pixels);
    if (std::abs(b.x-a.x)>=std::abs(b.y-a.y)) return b.x<a.x?Edge::Left:Edge::Right;
    return b.y<a.y?Edge::Top:Edge::Bottom;
}
hud::SavedObject savedObject(const std::filesystem::path& path,hud::ObjectId id=movingId) {
    hud::ProbeStateLoad loaded;
    require(eventually([&] { loaded=hud::loadProbeState(path); return SUCCEEDED(loaded.code) && loaded.found; }),
        "isolated saved scene could not be read after transaction publication");
    const auto found=std::find_if(loaded.state.objects.begin(),loaded.state.objects.end(),[=](const auto& object) { return object.id==id; });
    require(found!=loaded.state.objects.end(),"isolated saved scene lost an expected fixture object");
    return *found;
}
void waitForMonitor(const std::filesystem::path& path,const std::wstring& id) {
    require(eventually([&] { return savedObject(path).transform.monitorId==id; }),
        "physical root transfer did not persist the target monitor identity");
}
void verifyPixel(const App& app) {
    POINT sampled{}; HWND hit{}; COLORREF colour=CLR_INVALID;
    const auto channel=[](COLORREF value,unsigned shift) { return (value>>shift)&255u; };
    const bool visible=eventually([&] {
        sampled=center(app.inputBounds()); hit=WindowFromPoint(sampled);
        const auto dc=GetDC(nullptr); require(dc!=nullptr,"cannot inspect the fixture's displayed image");
        colour=GetPixel(dc,sampled.x,sampled.y); ReleaseDC(nullptr,dc);
        // The almost-transparent black input proxy is composed over the HUD.
        // Its alpha-one hit pixels may darken a channel by one or two levels.
        return hit==app.input && colour!=CLR_INVALID &&
            std::abs(int(channel(colour,0))-int(channel(fixtureColour,0)))<=2 &&
            std::abs(int(channel(colour,8))-int(channel(fixtureColour,8)))<=2 &&
            std::abs(int(channel(colour,16))-int(channel(fixtureColour,16)))<=2;
    });
    if (!visible) std::cerr<<"Pixel sample: RGB "<<unsigned(channel(colour,0))<<','<<unsigned(channel(colour,8))<<','
        <<unsigned(channel(colour,16))<<" expected "<<unsigned(channel(fixtureColour,0))<<','<<unsigned(channel(fixtureColour,8))<<','
        <<unsigned(channel(fixtureColour,16))<<" hit HWND "<<static_cast<const void*>(hit)<<" expected HWND "
        <<static_cast<const void*>(app.input)<<" point "<<sampled.x<<','<<sampled.y<<" valid "<<(colour!=CLR_INVALID)<<'\n';
    require(visible,"the rendered image and actual input position did not converge after composition");
}
void writeBitmap(const std::filesystem::path& path) {
    BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32;
    const DWORD pixel=0xff33aa77;
    std::ofstream output(path,std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file)); output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    output.write(reinterpret_cast<const char*>(&pixel),sizeof(pixel)); require(bool(output),"fixture bitmap could not be written");
}
}

int wmain(int count,wchar_t** arguments) {
    using namespace hud;
    if (count!=2 || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    struct Com { ~Com() { CoUninitialize(); } } com;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        require(!(GetAsyncKeyState(VK_LBUTTON)&0x8000),"physical pointer is already in use");
        PointerRestore pointer;
        const auto foreground=GetForegroundWindow();
        const auto environment=readMonitorEnvironment();
        if (!environment || environment->monitors.size()<2)
            std::cerr<<"Monitor environment diagnostic: available="<<(environment?environment->monitors.size():0)
                <<" nativeCount="<<GetSystemMetrics(SM_CMONITORS)<<'\n';
        require(environment && environment->monitors.size()>=2,"two currently connected monitors are required for this smoke test");
        const auto reference=ResponsiveLayout::capture(*environment);
        const auto resolved=reference.resolve(*environment); require(resolved.has_value(),"monitor responsive viewports could not be resolved");
        auto monitors=resolved->monitors;
        std::stable_sort(monitors.begin(),monitors.end(),[](const auto& a,const auto& b) { return a.primary && !b.primary; });
        const auto monitorCount=std::min<std::size_t>(monitors.size(),3);
        for (std::size_t i=0;i<monitorCount;++i) std::cout<<"Monitor "<<i<<": "<<monitors[i].pixels.width()<<'x'<<monitors[i].pixels.height()
            <<" at "<<monitors[i].pixels.left<<','<<monitors[i].pixels.top<<", DPI "<<monitors[i].dpi<<'\n';
        const auto executable=std::filesystem::absolute(arguments[1]);
        const auto directory=executable.parent_path().parent_path()/L"verification"/(L"monitor-ui-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(directory);
        const auto bitmap=directory/L"화면 😶.bmp",statePath=directory/L"state.bin";
        writeBitmap(bitmap);
        auto object=SceneObject::createImage(movingId);
        object.object.position=ObjectPosition::Topmost; object.object.monitorId=monitors[0].id;
        const auto start=center(monitors[0].workArea);
        const auto logical=resolved->toLogical({double(start.x),double(start.y)},monitors[0].id);
        object.object.x=logical.x; object.object.y=logical.y;
        setObjectSize(object,imageWidth,imageHeight); object.basic.image->path=bitmap.wstring();
        object.basic.outline=OutlineComponent{true};
        object.basic.outline->options.explicitOptions=true;
        object.basic.outline->options.value.width=outlineWidth;
        object.basic.outline->resolved.width=outlineWidth;
        auto sentinel=SceneObject::create(sentinelId); sentinel.object.active=false;
        auto child=SceneObject::create(childId); child.object.active=false;
        auto grandchild=SceneObject::create(grandchildId); grandchild.object.active=false;
        ProbeState state; state.selectedId=sentinelId; state.responsiveLayout=reference;
        state.objects={saveObject(object),saveObject(sentinel),saveObject(child),saveObject(grandchild)};
        state.links={{movingId,childId},{childId,grandchildId}};
        require(SUCCEEDED(saveProbeState(statePath,state)),"isolated monitor fixture state could not be saved");
        RECT finalBounds{};
        {
            App app; app.start(executable,statePath);
            require(eventually([&] { return imageFits(app.inputBounds(),monitors[0]); }),"primary monitor fixture geometry is incorrect");
            verifyPixel(app); app.click(center(app.inputBounds()));
            for (std::size_t target=1;target<monitorCount;++target) {
                const auto& source=monitors[target-1]; const auto& destination=monitors[target];
                const auto sourceEdge=toward(source,destination);
                app.press(center(app.inputBounds()));
                const auto inside=edgePoint(source,sourceEdge); app.moveCursor(inside);
                require(resolved->monitorAt({double(inside.x),double(inside.y)}) &&
                    resolved->monitorAt({double(inside.x),double(inside.y)})->id==source.id,"source edge point is not on its monitor");
                require(eventually([&] { return croppedAtEdge(app.inputBounds(),source,sourceEdge); }),
                    "root was not allowed to extend past its original monitor edge");
                app.moveCursor(center(source.workArea));
                require(eventually([&] { return imageFits(app.inputBounds(),source); }),"root did not follow back into its original monitor");
                app.release(); waitForMonitor(statePath,source.id);
                app.press(center(app.inputBounds()));
                app.moveCursor(center(destination.workArea));
                require(eventually([&] { return imageFits(app.inputBounds(),destination); }),
                    "root did not transfer with the shared scene scale and destination monitor DPI");
                const auto destinationEdge=edgePoint(destination,Edge::Right); app.moveCursor(destinationEdge);
                require(eventually([&] { return croppedAtEdge(app.inputBounds(),destination,Edge::Right); }),
                    "root was not allowed to extend past the destination edge");
                app.moveCursor(center(destination.workArea));
                require(eventually([&] { return imageFits(app.inputBounds(),destination); }),"root did not follow back into the destination");
                app.release(); waitForMonitor(statePath,destination.id);
                verifyPixel(app); app.click(center(app.inputBounds()));
                require(GetForegroundWindow()==foreground,"isolated nonactivating HUD input changed the foreground application");
                std::cout<<"PASS: physical transfer to monitor "<<target<<", free edge placement, pixels and click location\n";
            }
            finalBounds=app.inputBounds(); app.close();
        }
        const auto saved=savedObject(statePath);
        const auto& finalMonitor=monitors[monitorCount-1];
        require(saved.transform.monitorId==finalMonitor.id,"final secondary-monitor placement was not saved");
        {
            App restarted; restarted.start(executable,statePath);
            require(eventually([&] {
                const auto bounds=restarted.inputBounds();
                return imageFits(bounds,finalMonitor) && std::abs(bounds.left-finalBounds.left)<=1 &&
                    std::abs(bounds.top-finalBounds.top)<=1 && std::abs(bounds.right-finalBounds.right)<=1 &&
                    std::abs(bounds.bottom-finalBounds.bottom)<=1;
            }),"normal restart did not restore the secondary monitor's physical placement");
            verifyPixel(restarted); restarted.click(center(restarted.inputBounds())); restarted.close();
        }
        const auto restored=savedObject(statePath);
        require(restored.transform.monitorId==saved.transform.monitorId && isNear(restored.transform.x,saved.transform.x) &&
            isNear(restored.transform.y,saved.transform.y) && isNear(restored.transform.scale,saved.transform.scale),
            "restart or an unmoved click changed the saved placement");
        {
            App hierarchy; hierarchy.start(executable,statePath);
            probe_test::selectObject(hierarchy.controls,childId);
            require(probe_test::detailObject(hierarchy.controls)==childId &&
                !savedObject(statePath,childId).transform.active && !savedObject(statePath,grandchildId).transform.active,
                "hierarchy inspection preserves the inactive descendants");
            const auto unchanged=savedObject(statePath);
            require(unchanged.transform.monitorId==restored.transform.monitorId && isNear(unchanged.transform.x,restored.transform.x) &&
                isNear(unchanged.transform.y,restored.transform.y) && isNear(unchanged.transform.scale,restored.transform.scale),
                "hierarchy inspection changed the saved monitor or placement");
            probe_test::selectObject(hierarchy.controls,movingId);
            probe_test::removeSelected(hierarchy.controls);
            require(eventually([&] { return probe_test::objectIds(hierarchy.controls)==std::vector<ObjectId>{sentinelId}; }),
                "root deletion left its ordinary child or grandchild in the native object list");
            hierarchy.close();
        }
        const auto deleted=loadProbeState(statePath);
        require(SUCCEEDED(deleted.code) && deleted.found && deleted.state.objects.size()==1 &&
            deleted.state.objects.front().id==sentinelId && deleted.state.links.empty(),
            "normal save after root deletion did not remove the complete ordinary hierarchy");
        require(GetForegroundWindow()==foreground,"monitor smoke changed the foreground application");
        std::cout<<"PASS: "<<monitorCount<<"-monitor physical input, normal restart, root preference ownership and recursive deletion\n";
        return 0;
    } catch (const std::exception& error) { std::cerr<<"FAIL: "<<error.what()<<'\n'; }
      catch (...) { std::cerr<<"FAIL: unexpected monitor UI smoke failure\n"; }
    return 1;
}
