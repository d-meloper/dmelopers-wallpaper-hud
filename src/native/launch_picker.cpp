#include "launch_picker.hpp"
#include "favorites.hpp"
#include "native/domains/editor/object_editor_png.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/scene/text_component.hpp"
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <memory>
#include <type_traits>
#include <mutex>
#include <utility>

namespace hud {
using Microsoft::WRL::ComPtr;
namespace {
std::wstring lower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return value;
}
LaunchPickerResult filePicker(HWND owner) {
    LaunchPickerResult result;
    ComPtr<IFileOpenDialog> dialog;
    result.code = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&dialog));
    if (FAILED(result.code)) return result;
    FILEOPENDIALOGOPTIONS options = FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR;
    options |= FOS_FILEMUSTEXIST | FOS_NODEREFERENCELINKS;
    dialog->SetOptions(options);
    dialog->SetTitle(L"실행할 파일 선택");
    dialog->SetOkButtonLabel(L"선택");
    result.code = dialog->Show(owner);
    if (result.code == HRESULT_FROM_WIN32(ERROR_CANCELLED)) { result.code = S_OK; return result; }
    ComPtr<IShellItem> item;
    if (SUCCEEDED(result.code)) result.code = dialog->GetResult(&item);
    PWSTR path{};
    if (SUCCEEDED(result.code)) result.code = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> ownedPath(path,CoTaskMemFree);
    if (SUCCEEDED(result.code)) {
        if (!path || !*path) return {E_INVALIDARG,{}};
        LaunchAction action;
        action.path = path;
        action.type = LaunchType::File;
        result.action = std::move(action);
    }
    return result;
}

int CALLBACK folderCallback(HWND window, UINT message, LPARAM, LPARAM initialPath) {
    if (message == BFFM_INITIALIZED) {
        SetWindowTextW(window, L"폴더 선택");
        if (initialPath) SendMessageW(window, BFFM_SETSELECTIONW, TRUE, initialPath);
    }
    return 0;
}

LaunchPickerResult folderPicker(HWND owner) {
    LaunchPickerResult result;
    std::wstring initial;
    PWSTR documents{};
    const auto documentsResult=SHGetKnownFolderPath(FOLDERID_Documents,KF_FLAG_DONT_VERIFY,nullptr,&documents);
    std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> ownedDocuments(documents,CoTaskMemFree);
    if (SUCCEEDED(documentsResult)) {
        initial = documents;
    }
    ownedDocuments.reset();
    wchar_t displayName[MAX_PATH]{};
    BROWSEINFOW browse{};
    browse.hwndOwner = owner;
    browse.pszDisplayName = displayName;
    browse.lpszTitle = L"실행할 폴더를 선택하세요.";
    browse.ulFlags = BIF_RETURNONLYFSDIRS; // compact tree style shown in the reference
    browse.lpfn = folderCallback;
    browse.lParam = initial.empty() ? 0 : reinterpret_cast<LPARAM>(initial.c_str());
    const auto id = SHBrowseForFolderW(&browse);
    std::unique_ptr<std::remove_pointer_t<decltype(id)>,decltype(&CoTaskMemFree)> ownedId(id,CoTaskMemFree);
    if (!id) return result;
    ComPtr<IShellItem> item;
    result.code = SHCreateItemFromIDList(id, IID_PPV_ARGS(&item));
    ownedId.reset();
    PWSTR path{};
    if (SUCCEEDED(result.code)) result.code = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
    const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> ownedPath(path,CoTaskMemFree);
    if (SUCCEEDED(result.code)) {
        LaunchAction action;
        action.path = path;
        action.type = LaunchType::Folder;
        result.action = std::move(action);
    }
    return result;
}

constexpr UINT catalogReady = WM_APP + 1;
constexpr int searchId = 100, listId = 101;
struct AppDialog {
    HWND window{}, search{}, list{}, status{}, choose{};
    HFONT font{};
    UINT dpi{96};
    bool done{}, loaded{}, closing{};
    std::mutex mutex;
    ApplicationCatalog catalog;
    std::vector<std::size_t> visible;
    LaunchPickerResult result;
    std::jthread worker;

    int px(int value) const { return MulDiv(value, static_cast<int>(dpi), 96); }
    HWND child(const wchar_t* kind, const wchar_t* label, DWORD style, int id) {
        auto control = CreateWindowExW(std::wstring(kind) == L"EDIT" ? WS_EX_CLIENTEDGE : 0,
            kind,label,WS_CHILD|WS_VISIBLE|style,0,0,1,1,window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        return control;
    }
    void populate() {
        const auto length = GetWindowTextLengthW(search);
        std::wstring query(static_cast<std::size_t>(length)+1,L'\0');
        GetWindowTextW(search,query.data(),length+1); query.resize(length); query=lower(std::move(query));
        SendMessageW(list,WM_SETREDRAW,FALSE,0);
        SendMessageW(list,LB_RESETCONTENT,0,0); visible.clear();
        for (std::size_t i=0;i<catalog.apps.size();++i) {
            if (!query.empty() && lower(catalog.apps[i].name).find(query)==std::wstring::npos) continue;
            visible.push_back(i);
            SendMessageW(list,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(catalog.apps[i].name.c_str()));
        }
        if (!visible.empty()) SendMessageW(list,LB_SETCURSEL,0,0);
        EnableWindow(choose,loaded && !visible.empty() && !closing);
        SendMessageW(list,WM_SETREDRAW,TRUE,0); InvalidateRect(list,nullptr,TRUE);
        if (loaded) SetWindowTextW(status,FAILED(catalog.code) ? L"앱 목록을 불러오지 못했습니다. 창을 다시 열어 주세요." :
            (visible.empty() ? L"일치하는 앱이 없습니다." :
             L"현재 설치된 앱 · "+std::to_wstring(visible.size())+L"개").c_str());
    }
    void close() {
        closing=true;
        if (loaded) DestroyWindow(window);
        else {
            worker.request_stop();
            EnableWindow(search,FALSE); EnableWindow(list,FALSE); EnableWindow(choose,FALSE);
            SetWindowTextW(status,L"닫는 중…");
        }
    }
    LRESULT message(UINT message, WPARAM wp, LPARAM lp) {
        switch(message) {
        case WM_CREATE: {
            dpi=GetDpiForWindow(window);
            font=CreateFontW(-MulDiv(10,static_cast<int>(dpi),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                DEFAULT_PITCH,L"Segoe UI");
            auto label=child(L"STATIC",L"프로그램 검색",SS_LEFT,0);
            search=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,searchId);
            list=child(L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|WS_BORDER|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,listId);
            status=child(L"STATIC",L"설치된 앱을 불러오는 중…",SS_LEFT,0);
            choose=child(L"BUTTON",L"선택",WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK);
            auto cancel=child(L"BUTTON",L"취소",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
            auto move=[&](HWND w,int x,int y,int width,int height) {
                MoveWindow(w,px(x),px(y),px(width),px(height),FALSE);
            };
            move(label,18,18,110,24); move(search,130,14,452,29);
            move(list,18,56,564,350); move(status,18,420,350,30);
            move(choose,388,416,90,32); move(cancel,492,416,90,32);
            EnableWindow(choose,FALSE);
            worker=std::jthread([this](std::stop_token stop) {
                const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
                ApplicationCatalog next;
                try { if (SUCCEEDED(com)) next=enumerateApplications(stop); else next.code=com; }
                catch (...) { next.code=E_FAIL; }
                { std::lock_guard lock(mutex); catalog=std::move(next); }
                if (SUCCEEDED(com)) CoUninitialize();
                PostMessageW(window,catalogReady,0,0);
            });
            return 0;
        }
        case catalogReady: {
            { std::lock_guard lock(mutex); loaded=true; }
            if (closing) DestroyWindow(window);
            else populate();
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp)==IDCANCEL) { close(); return 0; }
            if (LOWORD(wp)==searchId && HIWORD(wp)==EN_CHANGE && loaded && !closing) {
                populate(); return 0;
            }
            if ((LOWORD(wp)==IDOK || (LOWORD(wp)==listId && HIWORD(wp)==LBN_DBLCLK)) &&
                loaded && !closing) {
                const auto selection=SendMessageW(list,LB_GETCURSEL,0,0);
                if (selection!=LB_ERR && static_cast<std::size_t>(selection)<visible.size()) {
                    const auto& app=catalog.apps[visible[selection]];
                    LaunchAction action;
                    action.path=app.name; action.type=LaunchType::Application; action.shellId=app.shellId;
                    result.action=std::move(action); close();
                }
                return 0;
            }
            break;
        case WM_CLOSE: close(); return 0;
        case WM_DESTROY: done=true; return 0;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto app=reinterpret_cast<AppDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            app=static_cast<AppDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            app->window=window; SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(app));
        }
        if (!app) return DefWindowProcW(window,message,wp,lp);
        try { return app->message(message,wp,lp); }
        catch (...) { app->result.code=E_FAIL; app->close(); return 0; }
    }
};
template<class Dialog>
LaunchPickerResult showPicker(HWND owner,const wchar_t* className,const wchar_t* title,int heightDip,Dialog& dialog) {
    WNDCLASSW klass{};
    klass.hInstance=GetModuleHandleW(nullptr); klass.lpfnWndProc=Dialog::proc;
    klass.lpszClassName=className; klass.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    klass.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);
    RegisterClassW(&klass);
    const auto dpi=GetDpiForWindow(owner);
    RECT client{0,0,MulDiv(600,dpi,96),MulDiv(heightDip,dpi,96)}, parent{};
    constexpr DWORD style=WS_POPUP|WS_CAPTION|WS_SYSMENU;
    constexpr DWORD extended=WS_EX_DLGMODALFRAME|WS_EX_CONTROLPARENT;
    AdjustWindowRectExForDpi(&client,style,FALSE,extended,dpi);
    GetWindowRect(owner,&parent);
    const auto monitor=MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)}; GetMonitorInfoW(monitor,&info);
    const auto width=client.right-client.left, height=client.bottom-client.top;
    const auto x=std::clamp(parent.left+(parent.right-parent.left-width)/2,info.rcWork.left,
        std::max(info.rcWork.left,info.rcWork.right-width));
    const auto y=std::clamp(parent.top+(parent.bottom-parent.top-height)/2,info.rcWork.top,
        std::max(info.rcWork.top,info.rcWork.bottom-height));
    if (!CreateWindowExW(extended,klass.lpszClassName,title,style,x,y,width,height,
                         owner,nullptr,klass.hInstance,&dialog)) return {HRESULT_FROM_WIN32(GetLastError()),{}};
    EnableWindow(owner,FALSE);
    ShowWindow(dialog.window,SW_SHOW); SetFocus(dialog.search);
    MSG message{};
    bool quit{};
    int quitCode{};
    while (!dialog.done) {
        const auto received=GetMessageW(&message,nullptr,0,0);
        if (received<=0) {
            quit=received==0; quitCode=static_cast<int>(message.wParam); dialog.close();
            if (!dialog.done) continue;
            break;
        }
        if (!IsDialogMessageW(dialog.window,&message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    if (dialog.worker.joinable()) dialog.worker.join();
    EnableWindow(owner,TRUE); SetActiveWindow(owner);
    if (dialog.font) DeleteObject(dialog.font);
    if (quit) PostQuitMessage(quitCode);
    return std::move(dialog.result);
}
template<class Dialog>
LaunchPickerResult showPicker(HWND owner,const wchar_t* className,const wchar_t* title,int heightDip) {
    Dialog dialog;
    return showPicker(owner,className,title,heightDip,dialog);
}
LaunchPickerResult appPicker(HWND owner) {
    return showPicker<AppDialog>(owner,L"DMeloper.WallpaperHUD.InstalledApps",L"프로그램 선택",466);
}

constexpr int objectModeId=301;
struct ObjectDialog {
    HWND window{},search{},mode{},choose{};
    HFONT font{};
    UINT dpi{96};
    bool done{};
    std::jthread worker;
    LaunchPickerResult result;
    std::span<const LaunchObjectChoice> objects;
    std::optional<ObjectActionTarget> initial;
    int px(int value) const { return MulDiv(value,static_cast<int>(dpi),96); }
    HWND child(const wchar_t* kind,const wchar_t* label,DWORD style,int id,int x,int y,int width,int height) {
        auto control=CreateWindowExW(0,kind,label,WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(width),px(height),window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        return control;
    }
    void close() { DestroyWindow(window); }
    LRESULT message(UINT message,WPARAM wp,LPARAM lp) {
        switch (message) {
        case WM_CREATE: {
            dpi=GetDpiForWindow(window);
            font=CreateFontW(-MulDiv(10,static_cast<int>(dpi),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
            child(L"STATIC",L"동작을 적용할 객체 · 비활성 객체도 선택할 수 있습니다.",SS_LEFT,0,18,18,564,24);
            search=child(L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|WS_HSCROLL|WS_BORDER|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,
                listId,18,50,564,300);
            std::size_t selected{};
            for (std::size_t i=0;i<objects.size();++i) {
                SendMessageW(search,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(objects[i].label.c_str()));
                if (initial && objects[i].id==initial->id) selected=i;
            }
            if (!objects.empty()) SendMessageW(search,LB_SETCURSEL,selected,0);
            child(L"STATIC",L"동작",SS_LEFT,0,18,370,76,24);
            mode=child(L"COMBOBOX",L"",WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,objectModeId,100,366,482,140);
            for (const auto label:{L"켜기/끄기 전환",L"켜기",L"끄기"})
                SendMessageW(mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
            SendMessageW(mode,CB_SETCURSEL,initial?static_cast<unsigned>(initial->mode):0,0);
            child(L"STATIC",L"대상 객체의 Active를 변경합니다. 부모의 Active 설정은 유지됩니다.",SS_LEFT,0,18,408,564,28);
            choose=child(L"BUTTON",L"선택",WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,388,448,90,32);
            child(L"BUTTON",L"취소",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,492,448,90,32);
            EnableWindow(choose,!objects.empty());
            return 0;
        }
        case WM_COMMAND:
            if (LOWORD(wp)==IDCANCEL) { close(); return 0; }
            if (LOWORD(wp)==IDOK || (LOWORD(wp)==listId && HIWORD(wp)==LBN_DBLCLK)) {
                const auto selected=SendMessageW(search,LB_GETCURSEL,0,0),operation=SendMessageW(mode,CB_GETCURSEL,0,0);
                if (selected!=LB_ERR && static_cast<std::size_t>(selected)<objects.size() && operation>=0 && operation<=2) {
                    result.action=makeObjectAction({objects[selected].id,static_cast<ObjectActionMode>(operation)});
                    close();
                }
                return 0;
            }
            break;
        case WM_CLOSE: close(); return 0;
        case WM_DESTROY: done=true; return 0;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto dialog=reinterpret_cast<ObjectDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            dialog=static_cast<ObjectDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            dialog->window=window; SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(dialog));
        }
        if (!dialog) return DefWindowProcW(window,message,wp,lp);
        try { return dialog->message(message,wp,lp); }
        catch (...) { dialog->result.code=E_FAIL; dialog->close(); return 0; }
    }
};
LaunchPickerResult objectPicker(HWND owner,std::span<const LaunchObjectChoice> objects,const LaunchAction* current) {
    ObjectDialog dialog; dialog.objects=objects;
    if (current && isObjectAction(*current)) dialog.initial=parseObjectAction(current->path);
    return showPicker(owner,L"DMeloper.WallpaperHUD.ObjectAction",L"객체 활성화 제어",498,dialog);
}

std::wstring controlText(HWND window) {
    const auto size=GetWindowTextLengthW(window);
    std::wstring value(static_cast<std::size_t>(size)+1,L'\0');
    GetWindowTextW(window,value.data(),size+1); value.resize(size);
    const auto begin=value.find_first_not_of(L" \t\r\n");
    return begin==value.npos ? L"" : value.substr(begin,value.find_last_not_of(L" \t\r\n")-begin+1);
}
constexpr int favoriteAddId=201,favoriteDeleteId=202,favoriteTypeId=203;
struct FavoritesDialog {
    HWND window{},search{},name{},target{},type{},add{},remove{},choose{},status{};
    HFONT font{};
    UINT dpi{96};
    bool done{},loaded{},busy{},closing{},readOnly{};
    std::mutex mutex;
    FavoriteCatalog completed;
    std::vector<Favorite> entries;
    LaunchAction draft;
    LaunchPickerResult result;
    std::size_t preferred{};
    std::jthread worker;
    int px(int value) const { return MulDiv(value,static_cast<int>(dpi),96); }
    HWND child(const wchar_t* kind,const wchar_t* label,DWORD style,int id=0) {
        auto control=CreateWindowExW(std::wstring(kind)==L"EDIT"?WS_EX_CLIENTEDGE:0,
            kind,label,WS_CHILD|WS_VISIBLE|style,0,0,1,1,window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font),TRUE);
        return control;
    }
    std::optional<std::size_t> selection() const {
        const auto index=SendMessageW(search,LB_GETCURSEL,0,0);
        if (index==LB_ERR || static_cast<std::size_t>(index)>=entries.size()) return {};
        return static_cast<std::size_t>(index);
    }
    void controls() {
        const auto selected=selection();
        EnableWindow(search,loaded&&!busy&&!closing);
        EnableWindow(choose,selected.has_value()&&!busy&&!closing);
        EnableWindow(remove,selected && !entries[*selected].builtIn && !busy && !readOnly && !closing);
        for (auto control:{name,target,type,add}) EnableWindow(control,loaded&&!busy&&!readOnly&&!closing);
        if (busy) SetWindowTextW(status,loaded?L"저장 중…":L"즐겨찾기를 불러오는 중…");
        else if (readOnly) SetWindowTextW(status,L"저장된 목록을 읽지 못했습니다. 원본을 보존하며 기본 항목만 표시합니다.");
        else if (selected) SetWindowTextW(status,entries[*selected].action.path.c_str());
    }
    void refresh() {
        SendMessageW(search,WM_SETREDRAW,FALSE,0); SendMessageW(search,LB_RESETCONTENT,0,0);
        for (const auto& entry:entries) {
            const auto label=entry.name+(entry.builtIn?L"  (기본)":L"");
            SendMessageW(search,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
        }
        if (!entries.empty()) SendMessageW(search,LB_SETCURSEL,std::min(preferred,entries.size()-1),0);
        SendMessageW(search,WM_SETREDRAW,TRUE,0); InvalidateRect(search,nullptr,TRUE); controls();
    }
    void work(std::optional<std::vector<Favorite>> changed={}) {
        busy=true; controls();
        worker=std::jthread([this,changed=std::move(changed)](std::stop_token) mutable {
            FavoriteCatalog next;
            const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
            try {
                if (FAILED(com)) throw com;
                if (changed) {
                    next.code=saveFavorites(
#if WALLPAPER_HUD_STUDIO
                        favoritesPath().parent_path()/L"studio"/L"favorites.bin",
#else
                        favoritesPath(),
#endif
                        *changed);
                    if (SUCCEEDED(next.code)) next.entries=std::move(*changed);
                } else {
                    next.entries=builtInFavorites();
                    auto users=loadFavorites(
#if WALLPAPER_HUD_STUDIO
                        favoritesPath().parent_path()/L"studio"/L"favorites.bin"
#else
                        favoritesPath()
#endif
                    ); next.code=users.code;
                    next.entries.insert(next.entries.end(),
                        std::make_move_iterator(users.entries.begin()),std::make_move_iterator(users.entries.end()));
                }
            } catch (HRESULT hr) { next.code=hr; } catch (...) { next.code=E_FAIL; }
            { std::lock_guard lock(mutex); completed=std::move(next); }
            if (SUCCEEDED(com)) CoUninitialize();
            PostMessageW(window,catalogReady,0,0);
        });
    }
    void close() {
        closing=true;
        if (!busy) DestroyWindow(window);
        else { controls(); SetWindowTextW(status,L"작업을 마치고 닫는 중…"); }
    }
    LRESULT message(UINT message,WPARAM wp,LPARAM lp) {
        switch(message) {
        case WM_CREATE: {
            dpi=GetDpiForWindow(window);
            font=CreateFontW(-MulDiv(10,static_cast<int>(dpi),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
                DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,
                DEFAULT_PITCH,L"Segoe UI");
            search=child(L"LISTBOX",L"",WS_TABSTOP|WS_VSCROLL|WS_BORDER|LBS_NOTIFY|LBS_NOINTEGRALHEIGHT,listId);
            status=child(L"STATIC",L"",SS_LEFT|SS_PATHELLIPSIS);
            auto heading=child(L"STATIC",L"새 즐겨찾기",SS_LEFT);
            auto nameLabel=child(L"STATIC",L"이름",SS_LEFT);
            auto targetLabel=child(L"STATIC",L"실행 대상",SS_LEFT);
            name=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL);
            target=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL);
            SendMessageW(name,EM_SETLIMITTEXT,32767,0); SendMessageW(target,EM_SETLIMITTEXT,32767,0);
            type=child(L"BUTTON",L"유형 선택…",WS_TABSTOP|BS_PUSHBUTTON,favoriteTypeId);
            add=child(L"BUTTON",L"추가",WS_TABSTOP|BS_PUSHBUTTON,favoriteAddId);
            remove=child(L"BUTTON",L"삭제",WS_TABSTOP|BS_PUSHBUTTON,favoriteDeleteId);
            choose=child(L"BUTTON",L"선택",WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK);
            auto cancel=child(L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL);
            auto move=[&](HWND control,int x,int y,int width,int height) {
                MoveWindow(control,px(x),px(y),px(width),px(height),FALSE);
            };
            move(search,18,18,564,218); move(status,18,246,564,30);
            move(heading,18,288,564,24); move(nameLabel,18,326,74,24);
            move(name,100,322,482,29); move(targetLabel,18,366,74,24);
            move(target,100,362,368,29); move(type,480,362,102,30);
            move(add,18,410,90,32); move(remove,120,410,90,32);
            move(choose,388,454,90,32); move(cancel,492,454,90,32);
            work(); return 0;
        }
        case catalogReady: {
            FavoriteCatalog next;
            { std::lock_guard lock(mutex); next=std::move(completed); }
            const bool first=!loaded;
            busy=false; loaded=true;
            if (first || SUCCEEDED(next.code)) entries=std::move(next.entries);
            if (first) readOnly=FAILED(next.code);
            if (closing) DestroyWindow(window);
            else {
                refresh();
                if (!first && FAILED(next.code)) SetWindowTextW(status,L"저장하지 못했습니다. 기존 즐겨찾기는 유지됩니다.");
                else if (!first) {
                    SetWindowTextW(name,L""); SetWindowTextW(target,L""); draft={};
                }
            }
            return 0;
        }
        case WM_COMMAND: {
            const auto command=LOWORD(wp);
            if (command==IDCANCEL) { close(); return 0; }
            if (busy||closing) return 0;
            if (command==listId && HIWORD(wp)==LBN_SELCHANGE) { controls(); return 0; }
            if (command==IDOK || (command==listId && HIWORD(wp)==LBN_DBLCLK)) {
                if (const auto selected=selection()) { result.action=entries[*selected].action; close(); }
                return 0;
            }
            if (readOnly) return 0;
            if (command==favoriteTypeId) {
                auto picked=chooseLaunchTarget(window,type,false);
                if (picked.action) {
                    draft=std::move(*picked.action); SetWindowTextW(target,draft.path.c_str());
                    if (controlText(name).empty()) {
                        auto label=draft.type==LaunchType::Application?draft.path:
                            std::filesystem::path(draft.path).filename().wstring();
                        SetWindowTextW(name,(label.empty()?draft.path:label).c_str());
                    }
                } else if (FAILED(picked.code)) SetWindowTextW(status,L"실행 대상을 선택하지 못했습니다.");
                return 0;
            }
            if (command==favoriteAddId) {
                const auto label=controlText(name),path=controlText(target);
                if (label.empty()||path.empty()) {
                    SetWindowTextW(status,L"이름과 실행 대상을 입력하세요."); return 0;
                }
                auto action=draft;
                if (action.path!=path) action=LaunchAction{path};
                auto next=entries; next.push_back({label,std::move(action),false});
                preferred=next.size()-1; work(std::move(next)); return 0;
            }
            if (command==favoriteDeleteId) {
                if (const auto selected=selection(); selected&&!entries[*selected].builtIn) {
                    auto next=entries; next.erase(next.begin()+*selected);
                    preferred=*selected; work(std::move(next));
                }
                return 0;
            }
            break;
        }
        case WM_CLOSE: close(); return 0;
        case WM_DESTROY: done=true; return 0;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
    static LRESULT CALLBACK proc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto dialog=reinterpret_cast<FavoritesDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            dialog=static_cast<FavoritesDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            dialog->window=window; SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(dialog));
        }
        if (!dialog) return DefWindowProcW(window,message,wp,lp);
        try { return dialog->message(message,wp,lp); }
        catch (...) { dialog->result.code=E_FAIL; dialog->close(); return 0; }
    }
};
LaunchPickerResult favoritesPicker(HWND owner) {
    return showPicker<FavoritesDialog>(owner,L"DMeloper.WallpaperHUD.Favorites",L"즐겨찾기",504);
}
}

ApplicationCatalog enumerateApplications(std::stop_token stop) {
    ApplicationCatalog result;
    if (stop.stop_requested()) return result;
    ComPtr<IShellItem> folder;
    result.code=SHGetKnownFolderItem(FOLDERID_AppsFolder,KF_FLAG_DEFAULT,nullptr,IID_PPV_ARGS(&folder));
    ComPtr<IEnumShellItems> items;
    if (SUCCEEDED(result.code)) result.code=folder->BindToHandler(nullptr,BHID_EnumItems,IID_PPV_ARGS(&items));
    if (FAILED(result.code)) return result;
    for (;;) {
        if (stop.stop_requested()) { result.apps.clear(); return result; }
        ComPtr<IShellItem> item;
        const auto next=items->Next(1,&item,nullptr);
        if (next==S_FALSE) break;
        if (FAILED(next)) { result.code=next; break; }
        PWSTR name{};
        const auto named=item->GetDisplayName(SIGDN_NORMALDISPLAY,&name);
        const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> ownedName(name,CoTaskMemFree);
        PIDLIST_ABSOLUTE id{};
        const auto identified=SUCCEEDED(named)?SHGetIDListFromObject(item.Get(),&id):named;
        const std::unique_ptr<std::remove_pointer_t<decltype(id)>,decltype(&CoTaskMemFree)> ownedId(id,CoTaskMemFree);
        if (SUCCEEDED(named) && SUCCEEDED(identified) && id) {
            const auto size=ILGetSize(id);
            const auto bytes=reinterpret_cast<const unsigned char*>(id);
            if (name && *name) result.apps.push_back({name,{bytes,bytes+size}});
        }
    }
    std::sort(result.apps.begin(),result.apps.end(),[](const auto& a,const auto& b) {
        return CompareStringOrdinal(a.name.c_str(),-1,b.name.c_str(),-1,TRUE)==CSTR_LESS_THAN;
    });
    return result;
}

namespace {
std::string applicationPickerIcon(const InstalledApplication& app,ComPtr<IWICImagingFactory>& factory) {
    SHFILEINFOW info{};
    const auto result=SHGetFileInfoW(reinterpret_cast<PCWSTR>(app.shellId.data()),0,&info,sizeof(info),
        SHGFI_PIDL|SHGFI_ICON|SHGFI_LARGEICON);
    const std::unique_ptr<std::remove_pointer_t<HICON>,decltype(&DestroyIcon)> icon(info.hIcon,DestroyIcon);
    if (!result || !icon) return {};
    if (!factory && FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        return {};
    ComPtr<IWICBitmap> bitmap;
    if (FAILED(factory->CreateBitmapFromHICON(icon.get(),&bitmap))) return {};
    return encodeObjectEditorPng(*factory.Get(),*bitmap.Get(),64*1024);
}
}

ApplicationPickerWorker::ApplicationPickerWorker(HWND owner,UINT readyMessage):
    owner_(owner),readyMessage_(readyMessage),worker_([this](std::stop_token stopping){run(stopping);}) {}

ApplicationPickerWorker::~ApplicationPickerWorker() { resetCatalog(); }

std::shared_ptr<const ApplicationCatalog> ApplicationPickerWorker::open(std::uint64_t ticket) {
    std::stop_source stop;
    {
        std::lock_guard lock(mutex_);
        cancelViewLocked();
        viewStop_=std::move(stop);
        activeTicket_=ticket;
        if (catalog_) return catalog_;
        busy_=true;
        if (catalogStop_.stop_possible()) return {};
        catalogStop_=std::stop_source{};
        pending_=Work{ticket,catalogStop_.get_token(),{},{}};
    }
    wake_.notify_one();
    return {};
}

bool ApplicationPickerWorker::requestIcons(std::uint64_t ticket,std::shared_ptr<const ApplicationCatalog> catalog,
    std::vector<std::size_t> indices) {
    if (!catalog || indices.empty() || indices.size()>iconBatchLimit ||
        std::ranges::any_of(indices,[&](std::size_t index){return index>=catalog->apps.size();})) return false;
    {
        std::lock_guard lock(mutex_);
        if (activeTicket_!=ticket || busy_) return false;
        busy_=true;
        pending_=Work{ticket,viewStop_.get_token(),std::move(catalog),std::move(indices)};
    }
    wake_.notify_one();
    return true;
}

void ApplicationPickerWorker::cancelView() noexcept {
    std::lock_guard lock(mutex_);
    cancelViewLocked();
}

void ApplicationPickerWorker::cancelViewLocked() noexcept {
    viewStop_.request_stop();
    activeTicket_=0;
    busy_=false;
    // Enumeration belongs to edit mode. Icon work belongs to the open modal.
    if (pending_ && pending_->catalog) pending_.reset();
    result_.reset();
}

void ApplicationPickerWorker::resetCatalog() noexcept {
    std::lock_guard lock(mutex_);
    cancelViewLocked();
    catalogStop_.request_stop();
    catalogStop_=std::stop_source{std::nostopstate};
    pending_.reset();
    catalog_.reset();
}

std::optional<ApplicationPickerWorker::Result> ApplicationPickerWorker::take() {
    std::lock_guard lock(mutex_);
    if (!result_) return {};
    busy_=false;
    return std::exchange(result_,std::nullopt);
}

void ApplicationPickerWorker::run(std::stop_token stopping) {
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    struct ComScope { HRESULT code; ~ComScope(){if (SUCCEEDED(code)) CoUninitialize();} } apartment{com};
    ComPtr<IWICImagingFactory> factory;
    while (!stopping.stop_requested()) {
        const auto work=[&]() -> std::optional<Work> {
            std::unique_lock lock(mutex_);
            if (!wake_.wait(lock,stopping,[&]{return pending_.has_value();})) return {};
            return std::exchange(pending_,std::nullopt);
        }();
        if (!work) break;
        Result result{work->ticket,!work->catalog};
        try {
            if (result.listing && SUCCEEDED(com)) {
                auto catalog=enumerateApplications(work->stop);
                std::erase_if(catalog.apps,[](const auto& app) {
                    return app.name.size()>stateLimits::stringUnits || !validTextString(app.name) ||
                        app.shellId.size()>stateLimits::pidlBytes || !validLaunchPidl(app.shellId);
                });
                result.catalog=std::make_shared<ApplicationCatalog>(std::move(catalog));
            } else if (!result.listing) for (const auto index:work->indices) {
                if (work->stop.stop_requested()) break;
                std::string source;
                if (SUCCEEDED(com))
                    try { source=applicationPickerIcon(work->catalog->apps[index],factory); } catch (...) {}
                result.icons.push_back({index,std::move(source)});
            }
        } catch (...) {}
        if (stopping.stop_requested() || work->stop.stop_requested()) continue;
        std::lock_guard lock(mutex_);
        if (work->stop.stop_requested()) continue;
        if (result.listing) {
            catalogStop_=std::stop_source{std::nostopstate};
            if (result.catalog && SUCCEEDED(result.catalog->code)) catalog_=result.catalog;
            if (!activeTicket_) continue;
            result.ticket=activeTicket_;
        } else if (activeTicket_!=work->ticket) continue;
        result_=std::move(result);
        if (!PostMessageW(owner_,readyMessage_,0,0)) {
            result_.reset();
            busy_=false;
        }
    }
}

LaunchPickerResult chooseExternalLaunchTarget(HWND owner,std::string_view type) {
    if (type=="file") return filePicker(owner);
    if (type=="folder") return folderPicker(owner);
    if (type=="application") return appPicker(owner);
    return {E_INVALIDARG,{}};
}

LaunchPickerResult chooseLaunchTarget(HWND owner,HWND button,bool includeFavorites,
    std::span<const LaunchObjectChoice> objects,const LaunchAction* current,bool includeDirectText) {
    const auto menu=CreatePopupMenu();
    if (!menu) return {HRESULT_FROM_WIN32(GetLastError()),{}};
    AppendMenuW(menu,MF_STRING,1,L"파일…");
    AppendMenuW(menu,MF_STRING,2,L"프로그램…");
    AppendMenuW(menu,MF_STRING,3,L"폴더…");
    if (includeFavorites) AppendMenuW(menu,MF_STRING,4,L"즐겨찾기…");
    if (includeDirectText) AppendMenuW(menu,MF_STRING,6,L"직접 경로 입력…");
    if (!objects.empty()) {
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        AppendMenuW(menu,MF_STRING,5,L"객체 활성화 제어 (켜기/끄기/전환)…");
    }
    RECT bounds{}; GetWindowRect(button,&bounds);
    const auto selected=TrackPopupMenuEx(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_LEFTALIGN,
        bounds.left,bounds.bottom,owner,nullptr);
    DestroyMenu(menu);
    if (selected==2) return appPicker(owner);
    if (selected==1) return filePicker(owner);
    if (selected==3) return folderPicker(owner);
    if (selected==4) return favoritesPicker(owner);
    if (selected==5) return objectPicker(owner,objects,current);
    if (selected==6) return {S_OK,LaunchAction{}};
    return {};
}
}
