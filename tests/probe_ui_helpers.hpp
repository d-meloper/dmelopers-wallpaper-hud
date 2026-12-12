#pragma once
#include <windows.h>
#include <commctrl.h>
#include "core/object_graph.hpp"
#include "native/project_status_panel.hpp"
#include <algorithm>
#include <climits>
#include <cwchar>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace probe_test {
inline constexpr int settingsTabsId=187;
inline std::string utf8(std::wstring_view value) {
    const auto count=WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),nullptr,0,nullptr,nullptr);
    std::string result(count,'\0');
    if (count) WideCharToMultiByte(CP_UTF8,0,value.data(),static_cast<int>(value.size()),result.data(),count,nullptr,nullptr);
    return result;
}
inline std::string inputDesktopState() {
    const auto desktopName=[](HDESK desktop) {
        if (!desktop) return std::string("unavailable");
        wchar_t name[256]{}; DWORD needed{};
        if (!GetUserObjectInformationW(desktop,UOI_NAME,name,sizeof(name),&needed))
            return std::string("unreadable:")+std::to_string(GetLastError());
        return utf8(name);
    };
    const auto threadName=desktopName(GetThreadDesktop(GetCurrentThreadId()));
    const auto input=OpenInputDesktop(0,FALSE,DESKTOP_READOBJECTS);
    const auto openError=input?0:GetLastError();
    const auto inputName=desktopName(input);
    if (input) CloseDesktop(input);
    return "threadDesktop="+threadName+" inputDesktop="+inputName+
        " openError="+std::to_string(openError);
}
inline std::wstring detailText(HWND controls) {
    const auto details=GetDlgItem(controls,hud::ProjectStatusPanel::detailsId);
    if (!details) throw std::runtime_error("project detail unavailable");
    std::wstring value(131073,L'\0');
    value.resize(static_cast<std::size_t>(SendMessageW(details,WM_GETTEXT,value.size(),reinterpret_cast<LPARAM>(value.data()))));
    return value;
}
inline std::optional<hud::ObjectId> detailObject(HWND controls) {
    const auto value=detailText(controls);
    const auto marker=value.rfind(L'#');
    if (marker==value.npos) return {};
    const auto* begin=value.c_str()+marker+1; wchar_t* end{};
    const auto id=std::wcstoull(begin,&end,10);
    if (end==begin || *end!=L'\0')
        throw std::runtime_error("project detail has invalid stable ID");
    return id;
}
inline std::wstring windowText(HWND window) {
    // GetWindowTextLength cannot read another process's child-control text.
    const auto length=SendMessageW(window,WM_GETTEXTLENGTH,0,0);
    std::wstring value(static_cast<std::size_t>(length)+1,L'\0');
    value.resize(static_cast<std::size_t>(SendMessageW(window,WM_GETTEXT,value.size(),reinterpret_cast<LPARAM>(value.data()))));
    return value;
}
inline std::wstring_view propertyLabel(std::wstring_view prefix) {
    if (prefix==L"좌표: X ") return L"좌표 X";
    if (prefix==L", Y ") return L"좌표 Y";
    if (prefix==L"배율: ") return L"배율";
    if (prefix==L"부모 객체 ID: ") return L"부모 객체 ID (비우면 부모 없음)";
    if (prefix==L"너비: ") return L"너비";
    if (prefix==L"높이: ") return L"높이";
    if (prefix==L"실행 대상: ") return L"실행 대상";
    if (prefix==L"실행 전 확인: ") return L"실행 전 확인";
    if (prefix==L"24시 체계: ") return L"24시 체계";
    if (prefix==L"오전·오후 표시: ") return L"오전·오후 표시";
    throw std::runtime_error("field belongs to a different component editor");
}
inline int propertyButton(std::wstring_view prefix) {
    if (prefix==L"24시 체계: " || prefix==L"오전·오후 표시: ")
        return hud::ProjectStatusPanel::clockTextEditId;
    // Image playback belongs to the separate native ImageEditor. This generic
    // ObjectProperties fixture cannot drive the retired image-properties route.
    if (prefix==L"동적 재생: " || prefix==L"배속: ")
        throw std::runtime_error("image playback fields require the native ImageEditor fixture");
    return hud::ProjectStatusPanel::propertiesEditId;
}
struct ObjectProperties {
    HWND window{},list{},caption{},input{},multiline{},toggle{},hint{};
    explicit ObjectProperties(HWND controls,int buttonId=hud::ProjectStatusPanel::propertiesEditId) {
        const auto button=GetDlgItem(controls,buttonId);
        if (!button || !(GetWindowLongPtrW(button,GWL_STYLE)&WS_VISIBLE) || !IsWindowEnabled(button))
            throw std::runtime_error("properties button unavailable");
        SendMessageW(button,BM_CLICK,0,0);
        DWORD pid{};GetWindowThreadProcessId(controls,&pid);
        struct Search { HWND owner;DWORD pid;HWND result{}; } search{controls,pid};
        const auto deadline=GetTickCount64()+3000;
        do {
            EnumWindows([](HWND candidate,LPARAM data)->BOOL {
                auto& search=*reinterpret_cast<Search*>(data);
                DWORD owner{};GetWindowThreadProcessId(candidate,&owner);
                wchar_t kind[96]{};GetClassNameW(candidate,kind,96);
                if (owner==search.pid && GetWindow(candidate,GW_OWNER)==search.owner &&
                    std::wstring_view(kind)==L"WallpaperHUD.ProjectComponentDialog") search.result=candidate;
                return TRUE;
            },reinterpret_cast<LPARAM>(&search));
            if (!search.result) Sleep(10);
        } while (!search.result && GetTickCount64()<deadline);
        window=search.result;
        list=GetDlgItem(window,6101);input=GetDlgItem(window,6102);multiline=GetDlgItem(window,6103);toggle=GetDlgItem(window,6107);
        if (!window || !list || !input || !multiline || !toggle) {
            if (window) SendMessageW(window,WM_CLOSE,0,0);
            throw std::runtime_error("object properties dialog unavailable");
        }
        RECT inputBounds{};GetWindowRect(input,&inputBounds);
        struct StaticSearch { LONG inputTop;HWND caption{},hint{};LONG highest{LONG_MAX},lowest{LONG_MIN}; } labels{inputBounds.top};
        EnumChildWindows(window,[](HWND candidate,LPARAM data)->BOOL {
            auto& labels=*reinterpret_cast<StaticSearch*>(data);
            wchar_t kind[32]{};GetClassNameW(candidate,kind,32);
            if (std::wstring_view(kind)!=L"Static") return TRUE;
            RECT bounds{};GetWindowRect(candidate,&bounds);
            if (bounds.top<labels.inputTop && bounds.top<labels.highest) {
                labels.highest=bounds.top;labels.caption=candidate;
            }
            if (bounds.top>labels.inputTop && bounds.top>labels.lowest) {
                labels.lowest=bounds.top;labels.hint=candidate;
            }
            return TRUE;
        },reinterpret_cast<LPARAM>(&labels));
        caption=labels.caption;hint=labels.hint;
        if (!caption || !hint) {
            SendMessageW(window,WM_CLOSE,0,0);
            throw std::runtime_error("object properties labels unavailable");
        }
    }
    ~ObjectProperties() { if (window && IsWindow(window)) SendMessageW(window,WM_CLOSE,0,0); }
    ObjectProperties(const ObjectProperties&)=delete;
    ObjectProperties& operator=(const ObjectProperties&)=delete;
    bool toggleChecked() const {
        if (!IsWindowVisible(toggle)) throw std::runtime_error("object property checkbox unavailable");
        return SendMessageW(toggle,BM_GETCHECK,0,0)==BST_CHECKED;
    }
    void setToggle(bool checked) const {
        if (!IsWindowEnabled(toggle)) throw std::runtime_error("object property checkbox disabled");
        if (toggleChecked()!=checked) SendMessageW(toggle,BM_CLICK,0,0);
        if (toggleChecked()!=checked) throw std::runtime_error("object property checkbox did not change");
    }
    void select(std::wstring_view label) const {
        const auto count=static_cast<int>(SendMessageW(list,LVM_GETITEMCOUNT,0,0));
        // LVM_GETITEMTEXT uses a process-local pointer in the scene UI test.
        // Navigate the real list and read the selected field's STATIC label.
        SendMessageW(list,WM_KEYDOWN,VK_HOME,1);
        for (int row=0;row<count;++row) {
            if (windowText(caption)==label) return;
            SendMessageW(list,WM_KEYDOWN,VK_DOWN,1);
        }
        throw std::runtime_error("object property field unavailable: "+utf8(label));
    }
};
inline void settingsTab(HWND controls,unsigned index);
inline std::wstring objectInfo(HWND controls) {
    settingsTab(controls,0);
    ObjectProperties properties(controls);
    properties.select(L"객체 전체 정보 (읽기 전용)");
    if (!(GetWindowLongPtrW(properties.multiline,GWL_STYLE)&WS_VISIBLE) ||
        !(GetWindowLongPtrW(properties.multiline,GWL_STYLE)&ES_READONLY))
        throw std::runtime_error("copyable object information unavailable");
    return windowText(properties.multiline);
}
inline std::vector<HTREEITEM> treeItems(HWND controls) {
    const auto tree=GetDlgItem(controls,hud::ProjectStatusPanel::treeId);
    if (!tree) throw std::runtime_error("project tree unavailable");
    std::vector<HTREEITEM> pending,result;
    if (const auto root=TreeView_GetRoot(tree)) pending.push_back(root);
    while (!pending.empty()) {
        const auto item=pending.back(); pending.pop_back(); result.push_back(item);
        if (const auto sibling=TreeView_GetNextSibling(tree,item)) pending.push_back(sibling);
        if (const auto child=TreeView_GetChild(tree,item)) pending.push_back(child);
    }
    return result;
}
inline void settingsTab(HWND controls,unsigned index) {
    const auto tabs=GetDlgItem(controls,settingsTabsId);
    if (!tabs || index>4) throw std::runtime_error("settings tab unavailable");
    if (TabCtrl_GetCurSel(tabs)==static_cast<int>(index)) return;
    // TCM_SETCURFOCUS on a normal tab control changes selection and sends its
    // parent notification inside the HUD process. Never pass a test-process
    // NMHDR pointer to the HUD with a cross-process WM_NOTIFY.
    if (TabCtrl_GetCurFocus(tabs)==static_cast<int>(index)) TabCtrl_SetCurFocus(tabs,index?0:1);
    TabCtrl_SetCurFocus(tabs,index);
}
inline std::vector<hud::ObjectId> objectIds(HWND controls) {
    settingsTab(controls,0);
    const auto tree=GetDlgItem(controls,hud::ProjectStatusPanel::treeId);
    const auto original=TreeView_GetSelection(tree);
    std::vector<hud::ObjectId> result;
    for (const auto item:treeItems(controls)) {
        TreeView_SelectItem(tree,item);
        const auto id=detailObject(controls);
        if (!id) throw std::runtime_error("project tree item has no stable detail ID");
        result.push_back(*id);
    }
    TreeView_SelectItem(tree,original);
    return result;
}
inline void selectObject(HWND controls,hud::ObjectId id) {
    settingsTab(controls,0);
    const auto tree=GetDlgItem(controls,hud::ProjectStatusPanel::treeId);
    for (const auto item:treeItems(controls)) {
        TreeView_SelectItem(tree,item);
        if (detailObject(controls)==id) return;
    }
    throw std::runtime_error("requested object ID is not in the project tree");
}
inline std::optional<hud::ObjectId> selectedObject(HWND controls) {
    settingsTab(controls,0);
    const auto tree=GetDlgItem(controls,hud::ProjectStatusPanel::treeId);
    return TreeView_GetSelection(tree)?detailObject(controls):std::nullopt;
}
inline std::wstring fieldText(HWND controls,std::wstring_view prefix) {
    settingsTab(controls,0);
    ObjectProperties properties(controls,propertyButton(prefix));
    properties.select(propertyLabel(prefix));
    if (IsWindowVisible(properties.toggle)) return properties.toggleChecked()?L"1":L"0";
    return windowText(properties.input);
}
inline double fieldNumber(HWND controls,std::wstring_view prefix) {
    const auto value=fieldText(controls,prefix);
    return std::wcstod(value.c_str(),nullptr);
}
inline void removeImageComponent(HWND controls) {
    settingsTab(controls,0);
    const auto remove=GetDlgItem(controls,hud::ProjectStatusPanel::imageRemoveId);
    if (!remove || !(GetWindowLongPtrW(remove,GWL_STYLE)&WS_VISIBLE) || !IsWindowEnabled(remove))
        throw std::runtime_error("image component removal button unavailable");
    SendMessageW(remove,BM_CLICK,0,0);
}
inline void editField(HWND controls,std::wstring_view prefix,const wchar_t* value) {
    settingsTab(controls,0);
    ObjectProperties properties(controls,propertyButton(prefix));
    properties.select(propertyLabel(prefix));
    if (IsWindowVisible(properties.toggle)) {
        if (std::wstring_view(value)!=L"0" && std::wstring_view(value)!=L"1")
            throw std::runtime_error("object property checkbox requires 0 or 1");
        properties.setToggle(std::wstring_view(value)==L"1");
    } else SendMessageW(properties.input,WM_SETTEXT,0,reinterpret_cast<LPARAM>(value));
    const auto apply=GetDlgItem(properties.window,6104);
    if (!apply || !IsWindowEnabled(apply)) throw std::runtime_error("object property apply button unavailable");
    SendMessageW(apply,BM_CLICK,0,0);
    if (!windowText(properties.hint).starts_with(L"적용됨"))
        throw std::runtime_error("object property edit rejected: "+utf8(windowText(properties.hint)));
}
inline void removeSelected(HWND controls) {
    settingsTab(controls,0);
    DWORD pid{}; GetWindowThreadProcessId(controls,&pid);
    PostMessageW(controls,WM_COMMAND,MAKEWPARAM(hud::ProjectStatusPanel::objectRemoveId,BN_CLICKED),0);
    const auto deadline=GetTickCount64()+3000;
    HWND dialog{};
    while (!dialog && GetTickCount64()<deadline) {
        struct Search { DWORD pid; HWND result{}; } search{pid};
        EnumWindows([](HWND window,LPARAM data)->BOOL {
            auto& search=*reinterpret_cast<Search*>(data); DWORD owner{};
            GetWindowThreadProcessId(window,&owner);
            wchar_t title[64]{}; GetWindowTextW(window,title,64);
            if (owner==search.pid && std::wstring_view(title)==L"객체 삭제") search.result=window;
            return TRUE;
        },reinterpret_cast<LPARAM>(&search));
        dialog=search.result;
        if (!dialog) Sleep(10);
    }
    if (!dialog) {
        const auto inspected=detailObject(controls);
        throw std::runtime_error("project delete confirmation did not open: tab="+
            std::to_string(TabCtrl_GetCurSel(GetDlgItem(controls,settingsTabsId)))+
            " inspected="+(inspected?std::to_string(*inspected):"none")+
            " enabled="+std::to_string(IsWindowEnabled(GetDlgItem(controls,hud::ProjectStatusPanel::objectRemoveId))));
    }
    SendMessageW(dialog,WM_COMMAND,IDOK,0);
    while (IsWindow(dialog) && GetTickCount64()<deadline) Sleep(10);
    if (IsWindow(dialog)) throw std::runtime_error("project delete confirmation did not close");
}
}
