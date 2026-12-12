#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shldisp.h>
#include <wrl/client.h>
#include "native/domains/persistence/probe_state.hpp"
#include "native/dev_session.hpp"
#include "native/slot_highlights.hpp"
#include "probe_ui_helpers.hpp"
#include <cwchar>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
struct ExposedDesktop {
    Microsoft::WRL::ComPtr<IShellDispatch2> shell;
    POINT cursor{};
    ExposedDesktop() {
        if (GetAsyncKeyState(VK_LBUTTON)&0x8000) throw std::runtime_error("physical pointer is already in use");
        GetCursorPos(&cursor);
        if (FAILED(CoCreateInstance(CLSID_Shell,nullptr,CLSCTX_INPROC_SERVER|CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&shell))) ||
            FAILED(shell->MinimizeAll())) throw std::runtime_error("expose isolated item audit fixture");
        Sleep(350);
    }
    ~ExposedDesktop() { if (shell) shell->UndoMinimizeALL(); SetCursorPos(cursor.x,cursor.y); }
};
int checks{},failures{};
void check(bool value,const char* name) { ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; } }
template<class F> bool eventually(F predicate,unsigned timeout=10000) {
    const auto end=GetTickCount64()+timeout;
    do { if (predicate()) return true; Sleep(20); } while (GetTickCount64()<end);
    return false;
}
const hud::SavedObject& object(const hud::ProbeState& state,hud::ObjectId id) {
    for (const auto& value:state.objects) if (value.id==id) return value;
    throw std::runtime_error("missing saved audit object");
}
std::string bytes(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    if (!input) throw std::runtime_error("read isolated audit state bytes");
    return {std::istreambuf_iterator<char>(input),{}};
}
bool childTextContains(HWND parent,std::wstring_view marker) {
    struct Search { std::wstring_view marker; bool found{}; } search{marker};
    EnumChildWindows(parent,[](HWND window,LPARAM data)->BOOL {
        auto& search=*reinterpret_cast<Search*>(data);
        std::wstring value(GetWindowTextLengthW(window)+1,L'\0');
        value.resize(SendMessageW(window,WM_GETTEXT,value.size(),reinterpret_cast<LPARAM>(value.data())));
        if (value.find(search.marker)!=value.npos) { search.found=true; return FALSE; }
        return TRUE;
    },reinterpret_cast<LPARAM>(&search));
    return search.found;
}
struct App {
    HANDLE process{}; DWORD pid{}; HWND controls{},surface{};
    ~App() {
        if (!process) return;
        if (WaitForSingleObject(process,0)==WAIT_TIMEOUT) {
            PostMessageW(controls,WM_CLOSE,0,0);
            if (WaitForSingleObject(process,10000)==WAIT_TIMEOUT) { TerminateProcess(process,1); WaitForSingleObject(process,2000); }
        }
        CloseHandle(process);
    }
    HWND find(const wchar_t* type) const {
        struct Search { DWORD pid; const wchar_t* type; HWND result{}; } search{pid,type};
        const auto visit=[](HWND window,LPARAM data)->BOOL {
            auto& search=*reinterpret_cast<Search*>(data); DWORD pid{}; GetWindowThreadProcessId(window,&pid);
            wchar_t type[128]{}; GetClassNameW(window,type,128);
            if (pid==search.pid && std::wstring_view(type)==search.type) search.result=window;
            return TRUE;
        };
        EnumWindows(visit,reinterpret_cast<LPARAM>(&search));
        if (!search.result) EnumChildWindows(GetDesktopWindow(),visit,reinterpret_cast<LPARAM>(&search));
        return search.result;
    }
    void start(const std::filesystem::path& executable,const std::filesystem::path& state,const std::filesystem::path& resume={},bool physicalInput=false) {
        auto command=L"\""+executable.wstring()+L"\" --image-probe --probe-state-file \""+state.wstring()+L"\"";
        if (!resume.empty()) command+=L" --dev-resume \""+resume.wstring()+L"\"";
        STARTUPINFOW startup{sizeof(startup)}; startup.dwFlags=STARTF_USESHOWWINDOW; startup.wShowWindow=SW_HIDE;
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&child))
            throw std::runtime_error("start isolated audit app");
        process=child.hProcess; pid=child.dwProcessId; CloseHandle(child.hThread);
        if (!eventually([&] {
            controls=find(L"DMeloper.WallpaperHUD.ImageProbe.Controls");
            surface=find(L"DMeloper.WallpaperHUD.ImageProbe.Desktop");
            if (!surface) surface=find(L"DMeloper.WallpaperHUD.ImageProbe.Image");
            return controls && surface && SendMessageW(controls,hud::devReadyQuery,0,0)==1;
        },20000)) throw std::runtime_error("isolated audit app readiness");
        if (physicalInput) {
            // The capacity fixture uses the visible Studio object-add menu.
            SetWindowPos(controls,nullptr,GetSystemMetrics(SM_CXSCREEN)-740,32,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
            ShowWindow(controls,SW_SHOWNOACTIVATE);
        }
    }
    void addOrdinaryObjectFromMenu() const {
        const auto add=GetDlgItem(controls,hud::ProjectStatusPanel::objectAddId);
        if (!add || !IsWindowEnabled(add) || !IsWindowVisible(add))
            throw std::runtime_error("capacity object-add button is visible and enabled");
        RECT button{}; GetWindowRect(add,&button);
        const POINT target{(button.left+button.right)/2,(button.top+button.bottom)/2};
        if (WindowFromPoint(target)!=add || !SetCursorPos(target.x,target.y))
            throw std::runtime_error("capacity object-add button belongs to the isolated audit app");
        INPUT activate[2]{};
        for (auto& input:activate) input.type=INPUT_MOUSE;
        activate[0].mi.dwFlags=MOUSEEVENTF_LEFTDOWN; activate[1].mi.dwFlags=MOUSEEVENTF_LEFTUP;
        if (SendInput(2,activate,sizeof(INPUT))!=2) throw std::runtime_error("open capacity object-add menu");
        const auto thread=GetWindowThreadProcessId(controls,nullptr);
        HWND popup{};
        if (!eventually([&] {
            GUITHREADINFO info{sizeof(info)};
            if (!GetGUIThreadInfo(thread,&info) || !(info.flags&GUI_INMENUMODE) || !(info.flags&GUI_POPUPMENUMODE)) return false;
            EnumThreadWindows(thread,[](HWND window,LPARAM data)->BOOL {
                wchar_t type[32]{}; GetClassNameW(window,type,32);
                if (std::wstring_view(type)==L"#32768" && IsWindowVisible(window)) {
                    *reinterpret_cast<HWND*>(data)=window; return FALSE;
                }
                return TRUE;
            },reinterpret_cast<LPARAM>(&popup));
            return popup!=nullptr;
        })) throw std::runtime_error("capacity object-add menu became active");
        RECT bounds{}; GetWindowRect(popup,&bounds);
        const POINT first{bounds.left+std::min(48L,(bounds.right-bounds.left)/2),
            bounds.top+2+GetSystemMetricsForDpi(SM_CYMENU,GetDpiForWindow(popup))/2};
        if (!IsWindowEnabled(popup) || WindowFromPoint(first)!=popup || !SetCursorPos(first.x,first.y))
            throw std::runtime_error("capacity first menu item belongs to the isolated audit app");
        INPUT click[2]{};
        for (auto& input:click) input.type=INPUT_MOUSE;
        click[0].mi.dwFlags=MOUSEEVENTF_RIGHTDOWN; click[1].mi.dwFlags=MOUSEEVENTF_RIGHTUP;
        if (SendInput(2,click,sizeof(INPUT))!=2) throw std::runtime_error("select capacity object-add menu item");
        if (!eventually([&] { return SendMessageW(controls,hud::devReadyQuery,0,0)==1; }))
            throw std::runtime_error("capacity object-add request finished");
    }
    bool close() const { PostMessageW(controls,WM_CLOSE,0,0); return WaitForSingleObject(process,15000)==WAIT_OBJECT_0; }
};
void bitmap(const std::filesystem::path& path) {
    BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER); file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=1; info.biPlanes=1; info.biBitCount=32;
    const DWORD pixel=0xff2288cc; std::ofstream output(path,std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file)); output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    output.write(reinterpret_cast<const char*>(&pixel),4);
}
}

int wmain(int count,wchar_t** args) {
    using namespace hud;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool separateEvidence=count==4 && std::wcscmp(args[2],L"--evidence-root")==0;
    if ((count!=2 && !separateEvidence) || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    try {
        ExposedDesktop desktopFixture;
        const auto executable=std::filesystem::absolute(args[1]);
        auto project=executable.parent_path();
        while (!std::filesystem::exists(project/L"CMakeLists.txt")) {
            const auto next=project.parent_path(); if (next==project) throw std::runtime_error("find audit project root"); project=next;
        }
        const auto evidenceRoot=separateEvidence?std::filesystem::absolute(args[3]):project/L"out/dev-live/sessions";
        const auto root=evidenceRoot/(L"item-audit-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(root);
        const auto image=root/L"neutral.bmp"; bitmap(image);
        const auto highlight=makeSlotHighlight(20,L"A",image.wstring());
        const auto selectionPath=root/L"selection.bin";
        auto single=SceneObject::createImage(1); single.basic.image->path=image.wstring();
        ProbeState selection; selection.selectedId=1; selection.selectedHighlight=20;
        selection.objects={saveObject(single),saveObject(highlight)};
        check(SUCCEEDED(saveProbeState(selectionPath,selection)),"prepare ordinary object plus managed highlight");
        {
            App app; app.start(executable,selectionPath);
            probe_test::selectObject(app.controls,1); probe_test::removeSelected(app.controls);
            const auto inspected=probe_test::selectedObject(app.controls);
            check((!inspected || *inspected==20) &&
                TreeView_GetCount(GetDlgItem(app.controls,ProjectStatusPanel::treeId))==1,
                "deleting the final ordinary object leaves only the managed highlight in the project tree");
            check(app.close(),"managed-only scene closes normally");
        }
        const auto deleted=loadProbeState(selectionPath).state;
        if (deleted.objects.size()!=1 || deleted.selectedId!=UINT64_MAX || deleted.selectedHighlight!=20)
            std::cerr<<"Managed delete diagnostic: objects="<<deleted.objects.size()
                <<" selected="<<deleted.selectedId<<" highlight="
                <<(deleted.selectedHighlight?std::to_string(*deleted.selectedHighlight):"none")<<'\n';
        check(deleted.objects.size()==1 && deleted.selectedId==UINT64_MAX && deleted.selectedHighlight==20,
            "managed highlight remains owned by environment settings while ordinary selection stays empty");
        selection.selectedId=20;
        check(SUCCEEDED(saveProbeState(selectionPath,selection)),"prepare a previously saved managed-object selection");
        const auto resumePath=root/L"handoff-managed.bin";
        DevSession resume; resume.selected=20; resume.selection={20}; resume.drafts={L"999",L"888",L"2",L"bad",L"1",L"73-draft"};
        check(SUCCEEDED(saveDevSession(resumePath,resume)),"prepare a managed-selection Studio checkpoint");
        {
            App app; app.start(executable,selectionPath,resumePath);
            const auto inspected=probe_test::selectedObject(app.controls);
            check((!inspected || *inspected==20) &&
                TreeView_GetCount(GetDlgItem(app.controls,ProjectStatusPanel::treeId))==2,
                "saved managed-object selection does not create an ordinary object");
            std::wstring fpsDraft(128,L'\0');
            fpsDraft.resize(SendMessageW(GetDlgItem(app.controls,162),WM_GETTEXT,fpsDraft.size(),reinterpret_cast<LPARAM>(fpsDraft.data())));
            check(fpsDraft==L"73-draft","global FPS input draft survives a Studio restore without an ordinary selection");
            check(app.close(),"managed-selection handoff restores and closes normally");
        }
        const auto managedRestored=loadProbeState(selectionPath);
        check(SUCCEEDED(managedRestored.code) && managedRestored.state.objects.size()==2 &&
            managedRestored.state.selectedHighlight==20,
            "Studio handoff preserves the ordinary object and the managed highlight");

        const auto capacityPath=root/L"capacity.bin";
        ProbeState capacity; capacity.selectedId=0;
        for (ObjectId id=0;id<4096;++id)
            capacity.objects.push_back(saveObject(id?SceneObject::create(id):SceneObject::createImage(id)));
        check(SUCCEEDED(saveProbeState(capacityPath,capacity)),"prepare the maximum valid scene without user data");
        std::string capacityBefore;
        {
            App app; app.start(executable,capacityPath,{},true);
            check(TreeView_GetCount(GetDlgItem(app.controls,ProjectStatusPanel::treeId))==4096,
                "maximum scene capacity remains inspectable in the project tree");
            capacityBefore=bytes(capacityPath);
            app.addOrdinaryObjectFromMenu();
            const bool rejected=childTextContains(app.controls,L"장면의 객체 저장 한도(4096개)를 초과합니다.");
            if (!rejected) EnumChildWindows(app.controls,[](HWND window,LPARAM)->BOOL {
                wchar_t kind[32]{}; GetClassNameW(window,kind,32);
                if (std::wstring_view(kind)!=L"Static") return TRUE;
                std::wstring caption(GetWindowTextLengthW(window)+1,L'\0');
                caption.resize(SendMessageW(window,WM_GETTEXT,caption.size(),reinterpret_cast<LPARAM>(caption.data())));
                if (!caption.empty() && caption.size()<200) std::cerr<<"capacity status: "<<probe_test::utf8(caption)<<'\n';
                return TRUE;
            },0);
            check(rejected,
                "the native object-add request reports the 4096-object rejection");
            check(TreeView_GetCount(GetDlgItem(app.controls,ProjectStatusPanel::treeId))==4096 &&
                bytes(capacityPath)==capacityBefore,
                "rejected object-add request preserves the tree and persistent scene bytes");
            check(app.close(),"capacity scene allows a normal save and shutdown");
        }
        const auto limited=loadProbeState(capacityPath);
        check(SUCCEEDED(limited.code) && limited.state.objects.size()==4096 && object(limited.state,0).basic.image &&
            bytes(capacityPath)==capacityBefore,
            "rejected maximum-capacity scene remains byte-identical after a normal shutdown");
    } catch (const std::exception& error) { check(false,error.what()); }
    CoUninitialize();
    std::cout<<(failures?"FAILED: ":"PASS: ")<<checks<<" Studio selection and capacity UI audit checks\n";
    return failures?1:0;
}
