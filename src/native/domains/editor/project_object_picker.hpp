#pragma once
#include "native/editor_window_utils.hpp"
#include "native/domains/scene/scene_object.hpp"
#include <commctrl.h>
#include <algorithm>
#include <cwctype>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace hud {

struct ProjectObjectPickerEntry {
    ObjectId id{};
    std::wstring label;
    int depth{};
};

// Presents scene objects without owning selection or scene state. The caller
// validates and commits the chosen ID through its existing edit request.
class ProjectObjectPicker {
public:
    using Choose=std::function<void(ObjectId)>;
    ProjectObjectPicker()=default;
    ~ProjectObjectPicker() { close(); }
    ProjectObjectPicker(const ProjectObjectPicker&)=delete;
    ProjectObjectPicker& operator=(const ProjectObjectPicker&)=delete;

    void show(HWND owner,const std::wstring& title,std::vector<ProjectObjectPickerEntry> entries,Choose choose) {
        if (!owner || !IsWindow(owner)) return;
        close();
        owner_=owner;
        entries_=std::move(entries);
        choose_=std::move(choose);
        dpi_=GetDpiForWindow(owner);
        INITCOMMONCONTROLSEX common{sizeof(common),ICC_LISTVIEW_CLASSES};
        if (!InitCommonControlsEx(&common)) return;
        WNDCLASSEXW kind{sizeof(kind)};
        kind.lpfnWndProc=procedure;
        kind.hInstance=GetModuleHandleW(nullptr);
        kind.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        kind.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
        kind.lpszClassName=className;
        if (!RegisterClassExW(&kind) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        constexpr DWORD style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
        RECT bounds{0,0,px(520),px(420)};
        AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_CONTROLPARENT,dpi_);
        const auto placement=editorWindowPlacement(owner,bounds,px(24));
        const auto window=CreateWindowExW(WS_EX_CONTROLPARENT,className,title.c_str(),style,
            placement.x,placement.y,placement.width,placement.height,owner,nullptr,
            GetModuleHandleW(nullptr),this);
        if (!window) return;
        ShowWindow(window,SW_SHOWNORMAL);
        SetForegroundWindow(window);
        if (search_) SetFocus(search_);
    }

    void close() {
        if (window_ && IsWindow(window_)) DestroyWindow(window_);
    }
    bool isOpen() const { return window_ && IsWindow(window_); }

    // The host's IsDialogMessage call is for its settings HWND. Keep keyboard
    // navigation and Enter/Escape inside this owned top-level window.
    bool routeMessage(const MSG& message) {
        if (!isOpen() || (message.hwnd!=window_ && !IsChild(window_,message.hwnd))) return false;
        if (message.message==WM_IME_STARTCOMPOSITION) composing_=true;
        if (message.message==WM_IME_ENDCOMPOSITION) composing_=false;
        if (message.message==WM_KEYDOWN && !composing_) {
            if (message.wParam==VK_ESCAPE) { close(); return true; }
            if (message.wParam==VK_RETURN) { chooseSelected(); return true; }
        }
        MSG routed=message;
        return IsDialogMessageW(window_,&routed)!=FALSE;
    }

private:
    inline static constexpr wchar_t className[]=L"WallpaperHUD.ProjectObjectPicker";
    static constexpr int searchId=6201,listId=6202,chooseId=6203,cancelId=6204;
    HWND owner_{},window_{},search_{},list_{},hint_{},chooseButton_{},cancelButton_{};
    HFONT font_{};
    UINT dpi_{96};
    std::vector<ProjectObjectPickerEntry> entries_;
    std::vector<std::size_t> visible_;
    Choose choose_;
    bool updating_{},composing_{},choosing_{};

    int px(int dip) const { return MulDiv(dip,static_cast<int>(dpi_),96); }
    HWND child(const wchar_t* type,const wchar_t* label,DWORD style,int id,DWORD extended=0) {
        const auto control=CreateWindowExW(extended,type,label,WS_CHILD|WS_VISIBLE|style,
            0,0,1,1,window_,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
            GetModuleHandleW(nullptr),nullptr);
        if (control) SendMessageW(control,WM_SETFONT,
            reinterpret_cast<WPARAM>(font_?font_:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return control;
    }
    void setFont() {
        const auto next=CreateFontW(-MulDiv(10,static_cast<int>(dpi_),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if (!next) return;
        for (auto control:{search_,list_,hint_,chooseButton_,cancelButton_})
            if (control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (font_) DeleteObject(font_);
        font_=next;
    }
    bool createControls() {
        search_=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,searchId,WS_EX_CLIENTEDGE);
        list_=child(WC_LISTVIEWW,L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,listId);
        hint_=child(L"STATIC",L"객체를 선택한 뒤 적용하세요.",SS_LEFT|SS_NOPREFIX,0);
        chooseButton_=child(L"BUTTON",L"선택 적용",WS_TABSTOP|BS_DEFPUSHBUTTON,chooseId);
        cancelButton_=child(L"BUTTON",L"취소",WS_TABSTOP|BS_PUSHBUTTON,cancelId);
        if (!search_ || !list_ || !hint_ || !chooseButton_ || !cancelButton_) return false;
        SendMessageW(search_,EM_SETLIMITTEXT,255,0);
        ListView_SetExtendedListViewStyle(list_,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW column{};column.mask=LVCF_TEXT|LVCF_WIDTH;
        column.pszText=const_cast<wchar_t*>(L"객체");column.cx=px(360);ListView_InsertColumn(list_,0,&column);
        column.pszText=const_cast<wchar_t*>(L"ID");column.cx=px(100);ListView_InsertColumn(list_,1,&column);
        setFont();
        populate();
        layout();
        return true;
    }
    static std::wstring fold(std::wstring value) {
        std::transform(value.begin(),value.end(),value.begin(),[](wchar_t c) { return std::towlower(c); });
        return value;
    }
    static std::wstring oneLine(std::wstring value) {
        std::replace(value.begin(),value.end(),L'\r',L' ');
        std::replace(value.begin(),value.end(),L'\n',L' ');
        return value;
    }
    std::optional<ObjectId> selectedId() const {
        if (!list_) return {};
        const auto row=ListView_GetNextItem(list_,-1,LVNI_SELECTED);
        if (row<0 || static_cast<std::size_t>(row)>=visible_.size()) return {};
        return entries_[visible_[static_cast<std::size_t>(row)]].id;
    }
    void presentSelection() {
        if (!hint_ || !chooseButton_) return;
        if (const auto id=selectedId()) {
            const auto prompt=L"선택한 객체 #"+std::to_wstring(*id)+L"의 ID를 적용합니다.";
            SetWindowTextW(hint_,prompt.c_str());
            EnableWindow(chooseButton_,TRUE);
        } else {
            SetWindowTextW(hint_,visible_.empty()?L"일치하는 객체가 없습니다.":L"객체를 선택한 뒤 적용하세요.");
            EnableWindow(chooseButton_,FALSE);
        }
    }
    void populate() {
        if (!list_) return;
        const auto preserve=selectedId();
        const auto query=fold(editorWindowText(search_));
        updating_=true;
        SendMessageW(list_,WM_SETREDRAW,FALSE,0);
        ListView_DeleteAllItems(list_);
        visible_.clear();
        for (std::size_t index=0;index<entries_.size();++index) {
            const auto& entry=entries_[index];
            const auto idText=std::to_wstring(entry.id);
            if (!query.empty() && fold(entry.label).find(query)==std::wstring::npos &&
                idText.find(query)==std::wstring::npos) continue;
            auto label=std::wstring(static_cast<std::size_t>(std::clamp(entry.depth,0,20))*2,L' ')+
                oneLine(entry.label);
            LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=static_cast<int>(visible_.size());
            item.pszText=label.data();
            const auto row=ListView_InsertItem(list_,&item);
            if (row<0) continue;
            auto shownId=idText;
            ListView_SetItemText(list_,row,1,shownId.data());
            visible_.push_back(index);
            if (preserve && *preserve==entry.id)
                ListView_SetItemState(list_,row,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        }
        SendMessageW(list_,WM_SETREDRAW,TRUE,0);
        InvalidateRect(list_,nullptr,TRUE);
        updating_=false;
        presentSelection();
    }
    void layout() {
        if (!window_ || !search_ || !list_) return;
        RECT client{};GetClientRect(window_,&client);
        const int width=client.right,height=client.bottom;
        const int margin=px(16),gap=px(10);
        const int buttonHeight=px(30),buttonWidth=px(92);
        const int buttonTop=height-margin-buttonHeight;
        const int hintTop=buttonTop-px(30);
        const int listTop=margin+px(29)+gap;
        MoveWindow(search_,margin,margin,std::max(1,width-2*margin),px(29),TRUE);
        MoveWindow(list_,margin,listTop,std::max(1,width-2*margin),
            std::max(px(100),hintTop-gap-listTop),TRUE);
        MoveWindow(hint_,margin,hintTop,std::max(1,width-2*margin),px(22),TRUE);
        MoveWindow(cancelButton_,width-margin-buttonWidth,buttonTop,buttonWidth,buttonHeight,TRUE);
        MoveWindow(chooseButton_,width-margin-2*buttonWidth-gap,buttonTop,buttonWidth,buttonHeight,TRUE);
        const int columnWidth=std::max(px(130),(width-2*margin-px(18))*76/100);
        ListView_SetColumnWidth(list_,0,columnWidth);
        ListView_SetColumnWidth(list_,1,std::max(px(70),width-2*margin-px(18)-columnWidth));
    }
    void chooseSelected() {
        if (choosing_ || !choose_) return;
        const auto id=selectedId();
        if (!id) return;
        const auto handler=choose_;
        const auto owner=owner_;
        choosing_=true;
        close();
        choosing_=false;
        try { handler(*id); }
        catch (...) {
            if (owner && IsWindow(owner)) MessageBoxW(owner,L"선택한 객체를 적용하지 못했습니다.",
                L"객체 선택",MB_OK|MB_ICONERROR);
        }
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<ProjectObjectPicker*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            self=static_cast<ProjectObjectPicker*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
            self->window_=window;
        }
        if (!self) return DefWindowProcW(window,message,wp,lp);
        switch (message) {
        case WM_CREATE:if (!self->createControls()) return -1;return 0;
        case WM_SIZE:self->layout();return 0;
        case WM_DPICHANGED: {
            self->dpi_=HIWORD(wp);
            const auto* bounds=reinterpret_cast<RECT*>(lp);
            SetWindowPos(window,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,
                SWP_NOZORDER|SWP_NOACTIVATE);
            self->setFont();self->layout();return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* size=reinterpret_cast<MINMAXINFO*>(lp);
            size->ptMinTrackSize={self->px(390),self->px(300)};
            return 0;
        }
        case WM_NOTIFY: {
            const auto* notice=reinterpret_cast<NMHDR*>(lp);
            if (!notice || notice->hwndFrom!=self->list_) break;
            if (notice->code==LVN_ITEMCHANGED && !self->updating_) {
                self->presentSelection();return 0;
            }
            if (notice->code==NM_DBLCLK && !self->updating_) {
                if (reinterpret_cast<NMITEMACTIVATE*>(lp)->iItem>=0) self->chooseSelected();
                return 0;
            }
            break;
        }
        case WM_COMMAND:
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==chooseId) {self->chooseSelected();return 0;}
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==cancelId) {self->close();return 0;}
            if (HIWORD(wp)==EN_CHANGE && reinterpret_cast<HWND>(lp)==self->search_ && !self->updating_) {
                self->populate();return 0;
            }
            break;
        case WM_CLOSE:self->close();return 0;
        case WM_NCDESTROY:
            self->window_=self->search_=self->list_=self->hint_=self->chooseButton_=self->cancelButton_=nullptr;
            if (self->font_) {DeleteObject(self->font_);self->font_=nullptr;}
            self->entries_.clear();self->visible_.clear();self->choose_={};
            SetWindowLongPtrW(window,GWLP_USERDATA,0);
            break;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
};

} // namespace hud
