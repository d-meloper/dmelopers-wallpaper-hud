#include <windows.h>
#include <shlobj.h>
#include <shldisp.h>
#include <shellscalingapi.h>
#include <wrl/client.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/desktop_surface.hpp"
#include "native/dev_session.hpp"
#include "probe_ui_helpers.hpp"
#include <cwchar>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
template<class F> bool eventually(F test,unsigned timeout=5000) {
    const auto end=GetTickCount64()+timeout;
    do {
        MSG message{};
        while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
        if (test()) return true;
        Sleep(20);
    } while (GetTickCount64()<end);
    return false;
}
HWND findWindow(DWORD process,const wchar_t* name) {
    struct Search { DWORD process; const wchar_t* name; HWND window{}; } search{process,name};
    const auto visit=[](HWND window,LPARAM data)->BOOL {
        auto& search=*reinterpret_cast<Search*>(data);
        DWORD process{}; GetWindowThreadProcessId(window,&process);
        wchar_t name[128]{}; GetClassNameW(window,name,128);
        if (process==search.process && std::wstring_view(name)==search.name) search.window=window;
        return TRUE;
    };
    EnumWindows(visit,reinterpret_cast<LPARAM>(&search));
    return search.window;
}
struct App {
    HANDLE process{}; DWORD pid{}; HWND controls{},input{};
    ~App() {
        if (process) {
            if (WaitForSingleObject(process,0)==WAIT_TIMEOUT && controls) {
                PostMessageW(controls,WM_CANCELMODE,0,0); PostMessageW(controls,WM_CLOSE,0,0);
                WaitForSingleObject(process,15000);
            }
            CloseHandle(process);
        }
    }
    void start(const std::filesystem::path& executable,const std::filesystem::path& state) {
        auto command=L"\""+executable.wstring()+L"\" --image-probe --probe-state-file \""+state.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION child{};
        require(CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,
            nullptr,nullptr,&startup,&child)!=FALSE,"isolated app startup failed");
        process=child.hProcess; pid=child.dwProcessId; CloseHandle(child.hThread);
        require(eventually([&] {
            controls=findWindow(pid,L"DMeloper.WallpaperHUD.ImageProbe.Controls");
            input=findWindow(pid,L"DMeloper.WallpaperHUD.ImageProbe.Selection");
            return controls && input && SendMessageW(controls,hud::devReadyQuery,0,0)==1;
        },20000),"isolated app not ready");
    }
    void edit(bool enabled) {
        SendMessageW(GetDlgItem(controls,104),BM_SETCHECK,enabled?BST_CHECKED:BST_UNCHECKED,0);
        SendMessageW(controls,WM_COMMAND,MAKEWPARAM(104,BN_CLICKED),0);
    }
};
struct Desktop {
    Microsoft::WRL::ComPtr<IShellDispatch2> shell;
    POINT cursor{};
    Desktop() {
        GetCursorPos(&cursor);
        require(SUCCEEDED(CoCreateInstance(CLSID_Shell,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,
            IID_PPV_ARGS(&shell))),"Shell automation unavailable");
        require(SUCCEEDED(shell->MinimizeAll()),"desktop cannot be exposed");
        Sleep(350);
    }
    ~Desktop() { if (shell) shell->UndoMinimizeALL(); SetCursorPos(cursor.x,cursor.y); }
};
void mouse(POINT point,DWORD down,DWORD up) {
    require(SetCursorPos(point.x,point.y)!=FALSE,"physical pointer positioning failed");
    Sleep(80);
    INPUT inputs[2]{}; inputs[0].type=inputs[1].type=INPUT_MOUSE;
    inputs[0].mi.dwFlags=down; inputs[1].mi.dwFlags=up;
    require(SendInput(2,inputs,sizeof(INPUT))==2,"physical mouse input rejected");
}
bool popup(const App& app) {
    GUITHREADINFO info{sizeof(info)};
    return GetGUIThreadInfo(GetWindowThreadProcessId(app.controls,nullptr),&info) && (info.flags&GUI_INMENUMODE);
}
unsigned leftClicks{},rightClicks{};
LRESULT CALLBACK receiverProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    if (message==WM_LBUTTONDOWN) { ++leftClicks; return 0; }
    if (message==WM_RBUTTONDOWN) { ++rightClicks; return 0; }
    if (message==WM_CONTEXTMENU) return 0;
    return DefWindowProcW(window,message,wp,lp);
}
struct Receiver {
    HWND window{};
    ~Receiver() { if (IsWindow(window)) DestroyWindow(window); }
};
void cancelPopup(const App& app) {
    PostMessageW(app.controls,WM_CANCELMODE,0,0);
    require(eventually([&] { return !popup(app); }),"context menu did not close");
}
void physicalDrag(const App& app,HWND input,POINT first,POINT last,bool moves=true) {
    const auto beforeX=probe_test::fieldNumber(app.controls,L"좌표: X ");
    const auto beforeY=probe_test::fieldNumber(app.controls,L", Y ");
    const auto dpi=GetDpiForWindow(input)/96.0;
    require(SetCursorPos(first.x,first.y)!=FALSE,"physical drag starting point unavailable");
    Sleep(80);
    POINT startCursor{}; GetCursorPos(&startCursor);
    const auto initialHit=WindowFromPoint(first);
    const auto ready=startCursor.x==first.x && startCursor.y==first.y &&
        (initialHit==input || eventually([&] { return WindowFromPoint(first)==input; },1500));
    if (initialHit!=input || !ready) {
        const auto hit=WindowFromPoint(first);
        DWORD owner{}; GetWindowThreadProcessId(hit,&owner);
        wchar_t kind[128]{}; GetClassNameW(hit,kind,128);
        RECT bounds{}; GetWindowRect(input,&bounds);
        const auto region=CreateRectRgn(0,0,0,0);
        const auto regionType=GetWindowRgn(input,region);
        const auto inRegion=regionType>ERROR?PtInRegion(region,first.x-bounds.left,first.y-bounds.top):-1;
        DeleteObject(region);
        std::cerr<<"drag start diagnostic: cursor="<<startCursor.x<<','<<startCursor.y
            <<" target="<<first.x<<','<<first.y<<" owner="<<owner<<" fixture="<<app.pid
            <<" class="<<probe_test::utf8(kind)<<" input="<<input
            <<" rect="<<bounds.left<<','<<bounds.top<<','<<bounds.right<<','<<bounds.bottom
            <<" regionType="<<regionType<<" inRegion="<<inRegion
            <<" parent="<<GetParent(input)<<" ownerHwnd="<<GetWindow(input,GW_OWNER)
            <<" zPrev="<<GetWindow(input,GW_HWNDPREV)<<" zNext="<<GetWindow(input,GW_HWNDNEXT)
            <<" visible="<<IsWindowVisible(input)<<" menu="<<popup(app)
            <<" ready="<<SendMessageW(app.controls,hud::devReadyQuery,0,0)
            <<" recovered="<<ready<<'\n';
    }
    require(ready,
        "physical drag starting point is not on the fixture input proxy");
    INPUT down{}; down.type=INPUT_MOUSE; down.mi.dwFlags=MOUSEEVENTF_LEFTDOWN;
    require(SendInput(1,&down,sizeof(down))==1,"physical drag press failed");
    struct Release {
        bool active{true};
        ~Release() { if (active) { INPUT up{}; up.type=INPUT_MOUSE; up.mi.dwFlags=MOUSEEVENTF_LEFTUP; SendInput(1,&up,sizeof(up)); } }
    } release;
    const auto captured=eventually([&] {
        GUITHREADINFO thread{sizeof(thread)};
        return GetGUIThreadInfo(GetWindowThreadProcessId(input,nullptr),&thread) && thread.hwndCapture==input;
    });
    if (!captured) {
        POINT cursor{}; GetCursorPos(&cursor);
        GUITHREADINFO thread{sizeof(thread)};
        GetGUIThreadInfo(GetWindowThreadProcessId(input,nullptr),&thread);
        const auto hit=WindowFromPoint(cursor);
        DWORD owner{}; GetWindowThreadProcessId(hit,&owner);
        wchar_t kind[128]{}; GetClassNameW(hit,kind,128);
        std::cerr<<"drag capture diagnostic: cursor="<<cursor.x<<','<<cursor.y
            <<" target="<<first.x<<','<<first.y<<" owner="<<owner<<" fixture="<<app.pid
            <<" class="<<probe_test::utf8(kind)<<" input="<<input
            <<" actualCapture="<<thread.hwndCapture<<" visible="<<IsWindowVisible(input)<<'\n';
    }
    require(captured,"physical drag did not capture input");
    SetCursorPos(last.x,last.y);
    Sleep(80);
    POINT cursor{}; GetCursorPos(&cursor);
    require(cursor.x==last.x && cursor.y==last.y,"physical pointer left the isolated drag before release");
    INPUT up{}; up.type=INPUT_MOUSE; up.mi.dwFlags=MOUSEEVENTF_LEFTUP;
    require(SendInput(1,&up,sizeof(up))==1,"physical drag release failed");
    release.active=false;
    require(eventually([&] {
        GUITHREADINFO thread{sizeof(thread)};
        return GetGUIThreadInfo(GetWindowThreadProcessId(input,nullptr),&thread) && !thread.hwndCapture;
    }),"physical drag retained mouse capture");
    const auto moved=eventually([&] {
        const auto expectedX=beforeX+(moves?(last.x-first.x)/dpi:0);
        const auto expectedY=beforeY-(moves?(last.y-first.y)/dpi:0);
        return std::abs(probe_test::fieldNumber(app.controls,L"좌표: X ")-expectedX)<0.00001 &&
            std::abs(probe_test::fieldNumber(app.controls,L", Y ")-expectedY)<0.00001;
    });
    if (!moved) {
        GetCursorPos(&cursor); DWORD owner{}; GetWindowThreadProcessId(WindowFromPoint(cursor),&owner);
        std::cerr<<"drag delta diagnostic: cursor="<<cursor.x<<','<<cursor.y<<" target="<<last.x<<','<<last.y
            <<" hitOwner="<<owner<<" fixture="<<app.pid
            <<" detail="<<probe_test::fieldNumber(app.controls,L"좌표: X ")<<','<<probe_test::fieldNumber(app.controls,L", Y ")<<'\n';
    }
    require(moved,"physical drag did not preserve the expected position for the current mode");
}
}

int wmain(int count,wchar_t** args) {
    using namespace hud;
    const bool separateEvidence=count==4 && std::wcscmp(args[2],L"--evidence-root")==0;
    if ((count!=2 && !separateEvidence) || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    struct Com { ~Com() { CoUninitialize(); } } com;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        const auto executable=std::filesystem::absolute(args[1]);
        auto project=executable.parent_path();
        while (!std::filesystem::exists(project/L"CMakeLists.txt")) project=project.parent_path();
        const auto evidenceRoot=separateEvidence?std::filesystem::absolute(args[3]):project/L"out/verification";
        const auto directory=evidenceRoot/(L"desktop-input-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(directory);
        const auto bitmap=directory/L"opaque.bmp",statePath=directory/L"state.bin";
        {
            BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
            BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32;
            const DWORD pixel=0xff2288cc; std::ofstream output(bitmap,std::ios::binary);
            output.write(reinterpret_cast<const char*>(&file),sizeof(file)); output.write(reinterpret_cast<const char*>(&info),sizeof(info));
            output.write(reinterpret_cast<const char*>(&pixel),sizeof(pixel));
        }
        const auto parent=findDesktopSurfaceParent(false);
        std::vector<RECT> icons;
        require(desktopIconExclusions(parent,icons),"normal-mode Shell icon snapshot failed");
        MONITORINFO monitor{sizeof(monitor)};
        const auto handle=MonitorFromPoint({0,0},MONITOR_DEFAULTTOPRIMARY);
        require(GetMonitorInfoW(handle,&monitor)!=FALSE,"primary monitor unavailable");
        UINT xDpi{},yDpi{};
        require(SUCCEEDED(GetDpiForMonitor(handle,MDT_EFFECTIVE_DPI,&xDpi,&yDpi)),"primary DPI unavailable");
        const Screen screen{{monitor.rcMonitor.left,monitor.rcMonitor.top,monitor.rcMonitor.right,monitor.rcMonitor.bottom},double(xDpi)};
        Desktop desktop;
        std::vector<POINT> points;
        for (int y=monitor.rcWork.top+180;y<monitor.rcWork.bottom-180 && points.size()<5;y+=140)
            for (int x=monitor.rcWork.left+800;x<monitor.rcWork.right-100 && points.size()<5;x+=180) {
                const RECT cell{x-45,y-45,x+45,y+45};
                const auto externalHudAt=[](POINT point) {
                    DWORD owner{}; const auto hit=WindowFromPoint(point); GetWindowThreadProcessId(hit,&owner);
                    wchar_t kind[128]{}; GetClassNameW(hit,kind,128);
                    return owner!=GetCurrentProcessId() &&
                        std::wstring_view(kind).starts_with(L"DMeloper.WallpaperHUD.ImageProbe.");
                };
                if (externalHudAt({x,y}) || externalHudAt({x+40,y})) continue;
                if (std::none_of(icons.begin(),icons.end(),[&](const auto& icon) { RECT overlap{}; return IntersectRect(&overlap,&cell,&icon)!=FALSE; }))
                    points.push_back({x,y});
            }
        require(points.size()==5,"five clear desktop fixture positions unavailable");
        ProbeState state; state.selectedId=104;
        for (unsigned index=0;index<points.size();++index) {
            auto object=index==1?SceneObject::create(101+index):SceneObject::createImage(101+index);
            if (index==1) object.basic.rectangle.emplace();
            const auto logical=screen.toLogical({double(points[index].x),double(points[index].y)});
            object.object.x=logical.x; object.object.y=logical.y;
            object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=index!=4;
            setObjectSize(object,64,64);
            if (object.basic.image) object.basic.image->path=bitmap.wstring();
            state.objects.push_back(saveObject(object));
            if (index==2) {
                auto disabled=object; disabled.id=201; disabled.object.leftClickAllowed=disabled.object.dragAllowed=disabled.object.rightClickAllowed=false; disabled.object.loadOrder=10;
                state.objects.push_back(saveObject(disabled));
            }
        }
        require(SUCCEEDED(saveProbeState(statePath,state)),"isolated state save failed");
        App app; app.start(executable,statePath);
        require(eventually([&] { return IsWindowVisible(app.input); }),"normal input proxy hidden");
        const auto normalHit=eventually([&] { return WindowFromPoint(points[0])==app.input; });
        if (!normalHit) {
            const auto hit=WindowFromPoint(points[0]); DWORD owner{}; wchar_t kind[128]{};
            GetWindowThreadProcessId(hit,&owner); GetClassNameW(hit,kind,128);
            std::cerr<<"Normal input diagnostics: point="<<points[0].x<<','<<points[0].y
                <<" hit="<<hit<<" class="<<probe_test::utf8(kind)<<" owner="<<owner
                <<" expected="<<app.input<<" fixture="<<app.pid<<'\n';
        }
        require(normalHit,"normal input does not reach HUD");
        mouse(points[0],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
        const auto normalSelected=eventually([&] { return probe_test::selectedObject(app.controls)==101; });
        if (!normalSelected) {
            const auto inspected=probe_test::selectedObject(app.controls);
            const auto durable=loadProbeState(statePath);
            std::cerr<<"normal selection observed: inspector="<<(inspected?std::to_string(*inspected):"none")
                <<" state="<<durable.state.selectedId<<" status="<<durable.code<<'\n';
        }
        require(normalSelected,"normal left-click selection failed");
        std::cout<<"PASS: normal physical left-click selection\n";
        mouse(points[0],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
        require(eventually([&] { return popup(app); }),"normal physical right-click menu failed");
        cancelPopup(app);
        std::cout<<"PASS: normal physical right-click context menu\n";
        physicalDrag(app,app.input,points[0],{points[0].x+40,points[0].y},false);
        std::cout<<"PASS: normal physical drag leaves position intact and releases capture\n";
        unsigned failures{};
        const auto verify=[&](auto test) {
            try { test(); }
            catch (const std::exception& error) {
                ++failures; std::cerr<<"FAIL: "<<error.what()<<'\n';
                if (popup(app)) cancelPopup(app);
            }
        };
        verify([&] {
            require(WindowFromPoint(points[1])==app.input,"image-free placeholder has no normal input region");
            mouse(points[1],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
            require(eventually([&] { return probe_test::selectedObject(app.controls)==102; }),"image-free placeholder cannot be selected");
            mouse(points[1],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
            require(eventually([&] { return popup(app); }),"image-free placeholder context menu failed"); cancelPopup(app);
            std::cout<<"PASS: image-free placeholder selection and context menu\n";
        });
        verify([&] {
            require(WindowFromPoint(points[2])==app.input,"disabled object blocks enabled object beneath it");
            mouse(points[2],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
            require(eventually([&] { return probe_test::selectedObject(app.controls)==103; }),"disabled foreground object masks enabled input owner");
            std::cout<<"PASS: disabled object passes input to enabled object beneath it\n";
        });
        require(WindowFromPoint(points[4])!=app.input,"disabled-only normal region captures desktop input");
        app.edit(true); ShowWindow(app.controls,SW_SHOWNOACTIVATE);
        require(eventually([&] { return IsWindowVisible(app.input); }),"edit input proxy hidden");
        mouse(points[3],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
        require(eventually([&] { return probe_test::selectedObject(app.controls)==104; }),"edit-mode physical selection failed");
        mouse(points[3],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
        require(eventually([&] { return popup(app); }),"edit-mode physical context menu failed"); cancelPopup(app);
        physicalDrag(app,app.input,points[3],{points[3].x+40,points[3].y});
        physicalDrag(app,app.input,{points[3].x+40,points[3].y},points[3]);
        mouse(points[2],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
        const auto overlapSelected=eventually([&] { return probe_test::selectedObject(app.controls)==103; });
        if (!overlapSelected) {
            const auto inspected=probe_test::selectedObject(app.controls);
            const auto durable=loadProbeState(statePath);
            POINT cursor{}; GetCursorPos(&cursor); DWORD owner{};
            GetWindowThreadProcessId(WindowFromPoint(points[2]),&owner);
            std::cerr<<"edit overlap diagnostic: inspector="<<(inspected?std::to_string(*inspected):"none")
                <<" state="<<durable.state.selectedId<<" cursor="<<cursor.x<<','<<cursor.y
                <<" target="<<points[2].x<<','<<points[2].y<<" hitOwner="<<owner<<" fixture="<<app.pid<<'\n';
        }
        require(overlapSelected,"disabled overlap blocks edit-mode input");
        mouse(points[2],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
        require(eventually([&] { return popup(app); }),"disabled overlap blocks edit-mode context menu"); cancelPopup(app);
        require(WindowFromPoint(points[4])!=app.input,"disabled-only edit region starts marquee instead of passing input");
        app.edit(false);
        require(eventually([&] { return WindowFromPoint(points[0])==app.input; }),"edit exit did not restore normal input");
        std::cout<<"PASS: edit-mode physical selection/menu and normal-mode restoration\n";
        PostMessageW(app.controls,WM_CLOSE,0,0);
        require(WaitForSingleObject(app.process,15000)==WAIT_OBJECT_0,"isolated app did not save and close normally");
        const auto saved=loadProbeState(statePath);
        require(SUCCEEDED(saved.code),"scene can be read after normal close");
        require(failures==0,"desktop input regressions above");
        WNDCLASSEXW receiverClass{sizeof(receiverClass)};
        receiverClass.hInstance=GetModuleHandleW(nullptr); receiverClass.lpfnWndProc=receiverProc;
        receiverClass.lpszClassName=L"HUD.Isolated.InputReceiver";
        receiverClass.hbrBackground=GetSysColorBrush(COLOR_WINDOW);
        require(RegisterClassExW(&receiverClass)!=0,"receiver class registration failed");
        Receiver receiver{CreateWindowExW(WS_EX_TOOLWINDOW,receiverClass.lpszClassName,L"Isolated external click receiver",
            WS_POPUP,points[0].x-60,points[0].y-60,500,120,nullptr,nullptr,receiverClass.hInstance,nullptr)};
        require(receiver.window!=nullptr,"external receiver creation failed");
        for (const auto position:{ObjectPosition::Normal,ObjectPosition::Topmost}) {
            ProbeState layerState; layerState.selectedId=102;
            for (unsigned index=0;index<3;++index) {
                auto object=SceneObject::createImage(101+index);
                const auto logical=screen.toLogical({double(points[index].x),double(points[index].y)});
                object.object.x=logical.x; object.object.y=logical.y; object.object.position=position;
                object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=index!=1;
                setObjectSize(object,64,64); object.basic.image->path=bitmap.wstring();
                layerState.objects.push_back(saveObject(object));
            }
            const auto layerStatePath=directory/(position==ObjectPosition::Normal?L"normal.bin":L"topmost.bin");
            require(SUCCEEDED(saveProbeState(layerStatePath,layerState)),"layer input fixture save failed");
            App layer; layer.start(executable,layerStatePath);
            const auto display=findWindow(layer.pid,position==ObjectPosition::Normal?L"DMeloper.WallpaperHUD.ImageProbe.Image":L"DMeloper.WallpaperHUD.ImageProbe.Topmost");
            const auto input=findWindow(layer.pid,position==ObjectPosition::Normal?L"DMeloper.WallpaperHUD.ImageProbe.NormalInput":L"DMeloper.WallpaperHUD.ImageProbe.TopmostInput");
            require(display && input && GetWindow(input,GW_OWNER)==display,"layer input proxy lost render-window ownership");
            SetWindowPos(receiver.window,HWND_TOP,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW);
            SetForegroundWindow(receiver.window);
            SetWindowPos(display,position==ObjectPosition::Normal?HWND_TOP:HWND_TOPMOST,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE);
            require(eventually([&] { return WindowFromPoint(points[0])==input; }),"enabled layer object does not receive physical input");
            mouse(points[0],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
            const auto layerSelected=eventually([&] { return probe_test::selectedObject(layer.controls)==101; });
            if (!layerSelected) {
                const auto inspected=probe_test::selectedObject(layer.controls);
                const auto durable=loadProbeState(layerStatePath);
                std::cerr<<"layer selection observed: position="<<static_cast<int>(position)
                    <<" inspector="<<(inspected?std::to_string(*inspected):"none")
                    <<" state="<<durable.state.selectedId<<" status="<<durable.code<<'\n';
            }
            require(layerSelected,"layer proxy left-click failed");
            mouse(points[0],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
            require(eventually([&] { return popup(layer); }),"layer proxy right-click failed"); cancelPopup(layer);
            physicalDrag(layer,input,points[0],{points[0].x+40,points[0].y},false);
            const auto disabledHit=WindowFromPoint(points[1]);
            if (disabledHit!=receiver.window) {
                DWORD owner{}; GetWindowThreadProcessId(disabledHit,&owner);
                wchar_t kind[128]{}; GetClassNameW(disabledHit,kind,128);
                std::cerr<<"disabled layer hit diagnostic: position="<<static_cast<int>(position)
                    <<" owner="<<owner<<" fixture="<<layer.pid<<" receiver="<<GetCurrentProcessId()
                    <<" class="<<probe_test::utf8(kind)<<" point="<<points[1].x<<','<<points[1].y<<'\n';
            }
            require(disabledHit==receiver.window,"disabled layer object still blocks external hit testing");
            const auto dc=GetDC(nullptr); const auto pixel=GetPixel(dc,points[1].x,points[1].y); ReleaseDC(nullptr,dc);
            if (pixel!=RGB(0x22,0x88,0xcc))
                std::cerr<<"Disabled layer pixel diagnostic: position="<<static_cast<int>(position)
                    <<" point="<<points[1].x<<','<<points[1].y<<" actual="<<pixel
                    <<" expected="<<RGB(0x22,0x88,0xcc)<<'\n';
            require(pixel==RGB(0x22,0x88,0xcc),"disabled layer object lost visible pixels");
            const auto leftBefore=leftClicks,rightBefore=rightClicks;
            mouse(points[1],MOUSEEVENTF_LEFTDOWN,MOUSEEVENTF_LEFTUP);
            require(eventually([&] { return leftClicks==leftBefore+1; }),"disabled layer object consumes external left-click");
            mouse(points[1],MOUSEEVENTF_RIGHTDOWN,MOUSEEVENTF_RIGHTUP);
            require(eventually([&] { return rightClicks==rightBefore+1; }),"disabled layer object consumes external right-click");
            PostMessageW(layer.controls,WM_CLOSE,0,0);
            require(WaitForSingleObject(layer.process,15000)==WAIT_OBJECT_0,"layer fixture did not close normally");
            std::cout<<"PASS: "<<(position==ObjectPosition::Normal?"Normal":"Topmost")<<" enabled selection/menu, disabled external clicks and visible pixels\n";
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';
        return 1;
    }
}
