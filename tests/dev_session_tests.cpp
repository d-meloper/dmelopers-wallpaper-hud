#include <windows.h>
#include <objbase.h>
#include "native/dev_session.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/image.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace {
int failures{},checks{};
void check(bool value,const char* name) { ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; } }
template<class F> bool eventually(F test,unsigned timeout=10000) {
    const auto end=GetTickCount64()+timeout; do { if (test()) return true; Sleep(20); } while (GetTickCount64()<end); return false;
}
struct Child {
    HANDLE process{}; DWORD pid{}; HWND window{};
    ~Child() {
        if (!process) return;
        if (WaitForSingleObject(process,0)==WAIT_TIMEOUT) {
            PostMessageW(window,hud::devShutdownRequest,0,0);
            if (WaitForSingleObject(process,5000)==WAIT_TIMEOUT) { TerminateProcess(process,1); WaitForSingleObject(process,2000); }
        }
        CloseHandle(process);
    }
    HWND find() {
        struct Find { DWORD pid; HWND result{}; } search{pid};
        EnumWindows([](HWND current,LPARAM data)->BOOL {
            auto& search=*reinterpret_cast<Find*>(data); DWORD pid{}; GetWindowThreadProcessId(current,&pid);
            if (pid!=search.pid) return TRUE;
            wchar_t name[128]{}; GetClassNameW(current,name,128);
            if (std::wstring_view(name)==L"DMeloper.WallpaperHUD.ImageProbe.Controls") search.result=current;
            return TRUE;
        },reinterpret_cast<LPARAM>(&search)); return search.result;
    }
    void start(const std::filesystem::path& executable,const std::filesystem::path& state,const std::filesystem::path& resume) {
        auto command=L"\""+executable.wstring()+L"\" --image-probe --probe-state-file \""+state.wstring()+L"\" --dev-resume \""+resume.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child)) throw std::runtime_error("start development checkpoint test");
        process=child.hProcess; pid=child.dwProcessId; CloseHandle(child.hThread);
        if (!eventually([&] { window=find(); return window && SendMessageW(window,hud::devReadyQuery,0,0)==1; })) throw std::runtime_error("development app readiness");
    }
    LRESULT request(const std::filesystem::path& path) {
        auto value=path.wstring(); COPYDATASTRUCT packet{hud::devProtocol,static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)),value.data()};
        return SendMessageW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&packet));
    }
};
}
int wmain(int count,wchar_t** args) {
    using namespace hud;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (count!=2 || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    try {
        const auto executable=std::filesystem::absolute(args[1]);
        auto project=executable.parent_path(); while (!std::filesystem::exists(project/L"CMakeLists.txt")) project=project.parent_path();
        const auto root=project/L"out/dev-live/sessions"/(L"native-test-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        const auto image=root/L"source.gif",state=root/L"state.bin",seed=root/L"seed.bin",handoff=root/L"handoff-test.bin";
        {
            const unsigned char data[]{'G','I','F','8','9','a',1,0,1,0,0x80,0,0,255,0,0,0,255,0,
                0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0,
                0x21,0xf9,4,4,5,0,0,0,0x2c,0,0,0,0,1,0,1,0,0,2,2,0x44,1,0,
                0x21,0xf9,4,4,15,0,0,0,0x2c,0,0,0,0,1,0,1,0,0,2,2,0x4c,1,0,0x3b};
            std::ofstream out(image,std::ios::binary); out.write(reinterpret_cast<const char*>(data),sizeof(data));
        }
        std::wstring asset;
        { ImageCache cache(root/L"images"); asset=cache.load(image.wstring())->storagePath; }
        ProbeState scene; scene.selectedId=7;
        auto imageObject=SceneObject::createImage(7);
        imageObject.object={300,300,1};
        imageObject.basic.image->path=asset;
        imageObject.basic.image->animation.emplace();
        imageObject.basic.image->animation->playback.speed=0;
        scene.objects.push_back(saveObject(imageObject));
        scene.objects.push_back(saveObject(SceneObject::create(8)));
        const auto prepared=saveProbeState(state,scene);
        if (FAILED(prepared)) std::cerr<<"dev session fixture save HRESULT="<<prepared<<'\n';
        check(SUCCEEDED(prepared),"prepare paused GIF scene");
        DevSession initial; initial.position={120,140}; initial.detail=4; initial.measurement=false; initial.selected=7;
        initial.selection={7,8}; initial.settingsTab=1;
        initial.drafts={L"12.5-draft",L"300",L"1",L"unapplied launch draft",L"0",L"60"};
        initial.animations.push_back({7,asset,175,0,false});
        check(saveDevSession(seed,initial) && loadDevSession(seed)->drafts==initial.drafts,"development checkpoint text/phase round trip");
        {
            Child app; app.start(executable,state,seed);
            check(SendMessageW(app.window,devProtocolQuery,0,0)==devControlProtocol,"live development control protocol available");
            check(!IsWindowVisible(app.window) && !GetDlgItem(app.window,187) && !GetDlgItem(app.window,162),
                  "a resumed checkpoint leaves verification panels unopened");
            SendMessageW(app.window,WM_CLOSE,0,0);
            check(WaitForSingleObject(app.process,0)==WAIT_TIMEOUT && SendMessageW(app.window,devReadyQuery,0,0)==1,
                  "closing the hidden verification hub leaves the HUD running");
            check(app.request(handoff)==1 && WaitForSingleObject(app.process,10000)==WAIT_OBJECT_0,"reload request saves and closes cleanly");
        }
        const auto saved=loadDevSession(handoff);
        check(saved && saved->drafts[5]==initial.drafts[5] &&
              std::all_of(saved->drafts.begin(),saved->drafts.begin()+5,[](const auto& value){return value.empty();}) &&
              saved->animations.size()==1 && saved->animations[0].position==175 &&
              saved->selected==7 && saved->selection==initial.selection && saved->detail==4 && !saved->measurement && saved->settingsTab==1u &&
              saved->position.x==120 && saved->position.y==140,"checkpoint preserves paused GIF phase, multi-selection and unopened verification settings");
        check(loadProbeState(state).state.objects[0].transform.x==300,"unapplied edit remains a draft and does not corrupt the durable scene");
        {
            Child app; app.start(executable,state,handoff);
            check(!IsWindowVisible(app.window) && !GetDlgItem(app.window,187) &&
                  app.request(root/L"handoff-second.bin")==1 &&
                  WaitForSingleObject(app.process,10000)==WAIT_OBJECT_0,"replacement app resumes checkpoint and can be updated again");
        }
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected live development failure"); }
    CoUninitialize(); std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" development handoff checks\n"; return failures?1:0;
}
