#include <windows.h>
#include <objbase.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "probe_ui_helpers.hpp"
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace {
int checks{},failures{};
void check(bool value,const char* name) { ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; } }
template<class F> bool eventually(F test,unsigned timeout=5000) {
    const auto end=GetTickCount64()+timeout;
    do { if (test()) return true; Sleep(20); } while (GetTickCount64()<end);
    return false;
}
struct App {
    HANDLE process{}; DWORD pid{}; HWND controls{},surface{},input{};
    ~App() {
        if (!process) return;
        if (WaitForSingleObject(process,0)==WAIT_TIMEOUT) {
            PostMessageW(controls,WM_CLOSE,0,0);
            if (WaitForSingleObject(process,5000)==WAIT_TIMEOUT) { TerminateProcess(process,1); WaitForSingleObject(process,2000); }
        }
        CloseHandle(process);
    }
    void discover() {
        const auto visit=[](HWND window,LPARAM data)->BOOL {
            auto& app=*reinterpret_cast<App*>(data); DWORD pid{}; GetWindowThreadProcessId(window,&pid);
            if (pid!=app.pid) return TRUE;
            wchar_t name[128]{}; GetClassNameW(window,name,128);
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.Controls") app.controls=window;
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.Image") app.surface=window;
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.NormalInput") app.input=window;
            return TRUE;
        };
        EnumWindows(visit,reinterpret_cast<LPARAM>(this));
        if (!input) EnumChildWindows(GetDesktopWindow(),visit,reinterpret_cast<LPARAM>(this));
    }
    bool restored(bool expectInput) {
        return controls && SendMessageW(controls,hud::devReadyQuery,0,0)==1 &&
            GetDlgItem(controls,hud::ProjectStatusPanel::treeId) && (!expectInput || input);
    }
    void start(const std::filesystem::path& executable,const std::filesystem::path& state,bool expectInput=true) {
        auto command=L"\""+executable.wstring()+L"\" --image-probe --probe-state-file \""+state.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child)) throw std::runtime_error("start scene app");
        process=child.hProcess; pid=child.dwProcessId; CloseHandle(child.hThread);
        if (!eventually([&] { discover(); return restored(expectInput); },15000)) throw std::runtime_error("scene restore readiness");
    }
    double number(std::wstring_view prefix) { return probe_test::fieldNumber(controls,prefix); }
    void select(hud::ObjectId id) { probe_test::selectObject(controls,id); }
    void transform(const wchar_t* x,const wchar_t* y,const wchar_t* scale) {
        if (number(L"좌표: X ")!=std::wcstod(x,nullptr)) probe_test::editField(controls,L"좌표: X ",x);
        if (number(L", Y ")!=std::wcstod(y,nullptr)) probe_test::editField(controls,L", Y ",y);
        if (number(L"배율: ")!=std::wcstod(scale,nullptr)) probe_test::editField(controls,L"배율: ",scale);
    }
    RECT rectangle() {
        // Render hosts cover the virtual desktop; the input region follows content.
        if (!input) throw std::runtime_error("scene NormalInput window unavailable");
        const auto region=CreateRectRgn(0,0,0,0); RECT result{}; POINT origin{};
        const auto regionType=region?GetWindowRgn(input,region):ERROR;
        if (!region || regionType==ERROR || GetRgnBox(region,&result)==ERROR || !ClientToScreen(input,&origin)) {
            if (region) DeleteObject(region); throw std::runtime_error("scene input region unavailable, type="+std::to_string(regionType));
        }
        DeleteObject(region); OffsetRect(&result,origin.x,origin.y); return result;
    }
    void configureParent(const wchar_t* parent,bool dimensions=false) {
        probe_test::editField(controls,L"부모 객체 ID: ",parent);
        if (dimensions) {
            probe_test::editField(controls,L"너비: ",L"60");
            probe_test::editField(controls,L"높이: ",L"20");
            probe_test::editField(controls,L"동적 재생: ",L"0");
        }
    }
    bool close() { PostMessageW(controls,WM_CLOSE,0,0); return WaitForSingleObject(process,15000)==WAIT_OBJECT_0; }
};
}
int wmain(int count,wchar_t** args) {
    using namespace hud;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (count!=2 || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    try {
        const auto executable=std::filesystem::absolute(args[1]);
        const auto root=executable.parent_path().parent_path()/L"scene-ui"/(std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        const auto bitmap=root/L"원본 😶.bmp",path=root/L"state.bin";
        {
            BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
            BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32;
            const DWORD pixel=0xff2288cc; std::ofstream out(bitmap,std::ios::binary);
            out.write(reinterpret_cast<const char*>(&file),sizeof(file)); out.write(reinterpret_cast<const char*>(&info),sizeof(info)); out.write(reinterpret_cast<const char*>(&pixel),4);
        }
        // Generic image children exercise arbitrary hierarchy editing. Slot
        // items now deliberately route Inspector selection to their slot and
        // may no longer be detached through the ordinary object-selection UI.
        auto group=SceneObject::create(1); group.object={300,300,2}; group.object.position=ObjectPosition::Normal;
        group.object.leftClickAllowed=group.object.dragAllowed=group.object.rightClickAllowed=false; // Isolate descendant image bounds from the common-size root hitbox.
        auto parentImage=SceneObject::createImage(2); parentImage.object={10,-10,.5};
        parentImage.object.leftClickAllowed=parentImage.object.dragAllowed=parentImage.object.rightClickAllowed=true;
        parentImage.object.hoverEnabled=true;parentImage.object.position=ObjectPosition::Normal;
        parentImage.basic.image->path=bitmap.wstring(); setObjectSize(parentImage,80,60);
        auto childImage=SceneObject::createImage(3); childImage.object={0,0,1}; childImage.object.position=ObjectPosition::Normal;
        childImage.basic.image->path=bitmap.wstring(); setObjectSize(childImage,40,30); childImage.basic.image->animation.emplace();
        // Measure image-host geometry in normal mode so the editor's 4px
        // selection decoration does not alter the bounding HWND under test.
        ProbeState state; state.selectedId=1;
        state.objects={saveObject(group),saveObject(parentImage),saveObject(childImage)}; state.links={{1,2},{2,3}};
        check(SUCCEEDED(saveProbeState(path,state)),"prepare typed hierarchy for actual app");
        {
            App app; app.start(executable,path);
            app.select(1);
            check(app.number(L"좌표: X ")==300 &&
                probe_test::objectInfo(app.controls).find(L"기본 컴포넌트\r\n· 없음")!=std::wstring::npos &&
                !(GetWindowLongPtrW(GetDlgItem(app.controls,ProjectStatusPanel::imageLoadId),GWL_STYLE)&WS_VISIBLE),
                "bare object properties show placement without an image edit button");
            const auto dpi=GetDpiForWindow(app.surface);
            auto rect=app.rectangle();
            if (rect.right-rect.left!=MulDiv(80,dpi,96) || rect.bottom-rect.top!=MulDiv(60,dpi,96))
                std::cerr<<"initial region="<<rect.right-rect.left<<'x'<<rect.bottom-rect.top<<" dpi="<<dpi<<'\n';
            check(rect.right-rect.left==MulDiv(80,dpi,96) && rect.bottom-rect.top==MulDiv(60,dpi,96),"relative image dimensions determine actual native surface");
            app.transform(L"400",L"350",L"3"); rect=app.rectangle();
            if (rect.right-rect.left!=MulDiv(120,dpi,96) || rect.bottom-rect.top!=MulDiv(90,dpi,96))
                std::cerr<<"scaled region="<<rect.right-rect.left<<'x'<<rect.bottom-rect.top<<" dpi="<<dpi<<'\n';
            check(rect.right-rect.left==MulDiv(120,dpi,96) && rect.bottom-rect.top==MulDiv(90,dpi,96),"actual parent scale updates the whole rendered subtree");
            app.select(3); check(app.number(L"좌표: X ")==0 && app.number(L", Y ")==0 && app.number(L"배율: ")==1,"generic image child fields show local placement");
            app.configureParent(L"1",true);
            check(app.number(L"좌표: X ")==10 && app.number(L", Y ")==-10 && app.number(L"배율: ")==.5 &&
                probe_test::objectInfo(app.controls).find(L"동적 재생: 꺼짐")!=std::wstring::npos,
                  "reparent preserves world placement, edits fixed size and removes dynamic playback data");
            app.configureParent(L"");
            check(app.number(L"좌표: X ")==430 && app.number(L", Y ")==320 && app.number(L"배율: ")==1.5,"detach converts local placement to unchanged world placement");
            app.configureParent(L"2"); check(app.number(L"좌표: X ")==0 && app.number(L", Y ")==0 && app.number(L"배율: ")==1,"attach restores relative placement without a jump");
            app.select(2); app.transform(L"10",L"-10",L".6666666666666666"); rect=app.rectangle();
            check(rect.right-rect.left==MulDiv(160,dpi,96) && rect.bottom-rect.top==MulDiv(120,dpi,96),"reparented image parent continues to move/scale its child");
            app.select(3); probe_test::removeImageComponent(app.controls); rect=app.rectangle();
            check(IsWindowVisible(app.surface) && rect.right-rect.left==MulDiv(160,dpi,96),"removing a child image keeps transparent geometry and the generic parent relationship");
            app.select(1); probe_test::removeSelected(app.controls);
            check(probe_test::objectIds(app.controls).empty() && !IsWindowVisible(app.input),"deleting a parent removes its complete ordinary subtree");
            check(app.close(),"typed scene closes and flushes latest hierarchy changes");
        }
        const auto saved=loadProbeState(path);
        check(SUCCEEDED(saved.code) && saved.state.objects.empty() && saved.state.links.empty(),
              "ordinary parent deletion persists a complete empty hierarchy");
        {
            App restarted; restarted.start(executable,path,false);
            check(probe_test::objectIds(restarted.controls).empty() && restarted.close(),"actual restart restores the empty scene");
        }
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected scene UI failure"); }
    CoUninitialize(); std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" hierarchy/component UI checks\n";
    return failures?1:0;
}
