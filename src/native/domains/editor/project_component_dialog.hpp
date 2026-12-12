#pragma once
#include "native/editor_window_utils.hpp"
#include "component_clipboard_actions.hpp"
#include <commctrl.h>
#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace hud {

struct ProjectComponentDialogField {
    std::wstring label,display,input;
    bool editable{true};
    bool multiline{};
    bool objectReference{};
    std::wstring pickerLabel;
    bool toggle{};
    bool decimal{};
};

// A modeless view of one selected object's fields. The caller owns scene
// identity, validation and persistence; this window owns only unsaved input.
class ProjectComponentDialog {
public:
    using Apply=std::function<std::wstring(std::size_t,const std::wstring&)>;
    using Pick=std::function<void(std::size_t)>;
    ProjectComponentDialog()=default;
    ~ProjectComponentDialog() { close(); }
    ProjectComponentDialog(const ProjectComponentDialog&)=delete;
    ProjectComponentDialog& operator=(const ProjectComponentDialog&)=delete;

    void show(HWND owner,const std::wstring& title,std::vector<ProjectComponentDialogField> fields,Apply apply,Pick pick={}) {
        if (!owner || !IsWindow(owner)) return;
        owner_=owner;
        apply_=std::move(apply);
        pick_=std::move(pick);
        if (window_) {
            const bool sameTitle=title_==title;
            title_=title;
            SetWindowTextW(window_,title.c_str());
            if (sameTitle) update(std::move(fields));
            else {
                fields_=std::move(fields);
                drafts_.clear();
                for (const auto& field:fields_) drafts_.push_back(field.input);
                selected_=0;
                populate();
            }
            error_.clear();
            presentHint();
            ShowWindow(window_,SW_SHOWNORMAL);
            SetForegroundWindow(window_);
            if (list_) SetFocus(list_);
            return;
        }
        title_=title;
        fields_=std::move(fields);
        drafts_.clear();
        for (const auto& field:fields_) drafts_.push_back(field.input);
        selected_=0;
        error_.clear();
        INITCOMMONCONTROLSEX common{sizeof(common),ICC_LISTVIEW_CLASSES};
        InitCommonControlsEx(&common);
        WNDCLASSEXW kind{sizeof(kind)};
        kind.lpfnWndProc=procedure;
        kind.hInstance=GetModuleHandleW(nullptr);
        kind.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        kind.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
        kind.lpszClassName=className;
        if (!RegisterClassExW(&kind) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        dpi_=GetDpiForWindow(owner);
        RECT bounds{0,0,px(620),px(490)};
        constexpr DWORD style=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
        AdjustWindowRectExForDpi(&bounds,style,FALSE,WS_EX_CONTROLPARENT,dpi_);
        const auto [x,y,width,height]=editorWindowPlacement(owner,bounds,px(24));
        const auto window=CreateWindowExW(WS_EX_CONTROLPARENT,className,title.c_str(),style,
            x,y,width,height,owner,nullptr,GetModuleHandleW(nullptr),this);
        if (window) {
            ShowWindow(window,SW_SHOWNORMAL);
            SetForegroundWindow(window);
            if (list_) SetFocus(list_);
        }
    }

    // Native edits may refresh synchronously inside Apply. Preserve unrelated
    // typed drafts and the selected row while replacing accepted values.
    void update(std::vector<ProjectComponentDialogField> fields) {
        if (!window_) { fields_=std::move(fields);return; }
        const auto focus=GetFocus();
        const bool editing=focus==singleInput_ || focus==multiInput_;
        DWORD selectionStart{},selectionEnd{};
        if (editing) SendMessageW(focus,EM_GETSEL,reinterpret_cast<WPARAM>(&selectionStart),reinterpret_cast<LPARAM>(&selectionEnd));
        const auto previous=fields_;
        const auto drafts=drafts_;
        const auto oldSelection=selected_;
        const auto selectedLabel=oldSelection<previous.size()?previous[oldSelection].label:std::wstring{};
        fields_=std::move(fields);
        drafts_.clear();
        drafts_.reserve(fields_.size());
        for (std::size_t i=0;i<fields_.size();++i) {
            auto value=fields_[i].input;
            const auto old=std::find_if(previous.begin(),previous.end(),[&](const auto& entry) {
                return entry.label==fields_[i].label;
            });
            if (old!=previous.end()) {
                const auto index=static_cast<std::size_t>(old-previous.begin());
                if (index<drafts.size() && ((drafts[index]!=old->input &&
                    !(submitting_ && index==oldSelection)) ||
                    (submitting_ && editing && index==oldSelection))) value=drafts[index];
            }
            drafts_.push_back(std::move(value));
        }
        if (fields_.empty()) selected_=0;
        else {
            const auto same=std::find_if(fields_.begin(),fields_.end(),[&](const auto& entry) {
                return entry.label==selectedLabel;
            });
            selected_=same==fields_.end()?std::min(oldSelection,fields_.size()-1):
                static_cast<std::size_t>(same-fields_.begin());
        }
        populate();
        if (editing && GetFocus()==focus && selected_<fields_.size() && fields_[selected_].label==selectedLabel)
            SendMessageW(focus,EM_SETSEL,selectionStart,selectionEnd);
    }

    void close() {
        if (window_) DestroyWindow(window_);
    }
    bool isOpen() const { return window_ && IsWindow(window_); }
    HWND handle() const { return isOpen()?window_:nullptr; }
    HWND pickerButton() const { return isOpen()?pickButton_:nullptr; }
    void setClipboardActions(ComponentClipboardActions actions) {
        clipboard_=std::move(actions);refreshClipboard();layout();
    }
    void discardDrafts() {
        if (!isOpen()) return;
        for (std::size_t i=0;i<fields_.size();++i) drafts_[i]=fields_[i].input;
        writeSelected();
    }
    void showError(const std::wstring& error) {
        if (!isOpen()) return;
        error_=error;
        presentHint();
    }
    void applyPickedValue(std::size_t index,const std::wstring& input) {
        if (!isOpen() || index>=fields_.size() || index>=drafts_.size() ||
            !fields_[index].editable || !fields_[index].objectReference) return;
        selected_=index;
        if (list_) {
            updating_=true;
            ListView_SetItemState(list_,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_SetItemState(list_,static_cast<int>(index),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_EnsureVisible(list_,static_cast<int>(index),FALSE);
            updating_=false;
        }
        drafts_[index]=input;
        error_.clear();
        writeSelected();
        applySelected();
    }

    // The host handles messages for its own settings HWND separately. Route
    // this owned top-level window here so Tab and Enter stay in this editor.
    bool routeMessage(const MSG& message) {
        if (!isOpen() || (message.hwnd!=window_ && !IsChild(window_,message.hwnd))) return false;
        if (message.message==WM_IME_STARTCOMPOSITION) composing_=true;
        if (message.message==WM_IME_ENDCOMPOSITION) {composing_=false;scheduleApply();}
        if (message.message==WM_KEYDOWN) {
            if (composing_) return false;
            if (message.wParam==VK_ESCAPE) {
                if (selected_<fields_.size() && selected_<drafts_.size() &&
                    drafts_[selected_]!=fields_[selected_].input) {
                    drafts_[selected_]=fields_[selected_].input;
                    writeSelected();
                    error_.clear();
                    presentHint();
                } else close();
                return true;
            }
            if (message.wParam==VK_RETURN) {
                if (message.hwnd==multiInput_ && !(GetKeyState(VK_CONTROL)&0x8000)) return false;
                applySelected();
                return true;
            }
        }
        MSG routed=message;
        return IsDialogMessageW(window_,&routed)!=FALSE;
    }

private:
    inline static constexpr wchar_t className[]=L"WallpaperHUD.ProjectComponentDialog";
    static constexpr UINT autoApplyMessage=WM_APP+91;
    static constexpr int listId=6101,singleId=6102,multiId=6103,applyId=6104,closeId=6105,pickId=6106,copyId=6108,pasteId=6109;
    HWND owner_{},window_{},list_{},caption_{},singleInput_{},multiInput_{},toggleInput_{},hint_{},applyButton_{},closeButton_{},pickButton_{};
    HWND copyButton_{},pasteButton_{};
    ComponentClipboardActions clipboard_;
    HFONT font_{};
    UINT dpi_{96};
    std::vector<ProjectComponentDialogField> fields_;
    std::vector<std::wstring> drafts_;
    std::size_t selected_{};
    Apply apply_;
    Pick pick_;
    std::wstring title_,error_;
    bool updating_{},submitting_{},composing_{},autoApplyPosted_{};

    int px(int dip) const { return MulDiv(dip,static_cast<int>(dpi_),96); }
    HWND child(const wchar_t* type,const wchar_t* label,DWORD style,int id,DWORD extended=0) {
        const auto control=CreateWindowExW(extended,type,label,WS_CHILD|WS_VISIBLE|style,
            0,0,1,1,window_,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        if (control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(font_?font_:GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        return control;
    }
    void setFont() {
        const auto next=CreateFontW(-MulDiv(10,static_cast<int>(dpi_),72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,DEFAULT_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        if (!next) return;
        for (auto control:{list_,caption_,singleInput_,multiInput_,toggleInput_,hint_,applyButton_,closeButton_,pickButton_,copyButton_,pasteButton_})
            if (control) SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE);
        if (font_) DeleteObject(font_);
        font_=next;
    }
    void createControls() {
        list_=child(WC_LISTVIEWW,L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,listId);
        if (list_) {
            ListView_SetExtendedListViewStyle(list_,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
            LVCOLUMNW column{};column.mask=LVCF_TEXT|LVCF_WIDTH;
            column.pszText=const_cast<wchar_t*>(L"항목");column.cx=px(230);ListView_InsertColumn(list_,0,&column);
            column.pszText=const_cast<wchar_t*>(L"현재 값");column.cx=px(320);ListView_InsertColumn(list_,1,&column);
        }
        caption_=child(L"STATIC",L"",SS_LEFT|SS_NOPREFIX,0);
        singleInput_=child(L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,singleId,WS_EX_CLIENTEDGE);
        multiInput_=child(L"EDIT",L"",WS_TABSTOP|WS_VSCROLL|ES_MULTILINE|ES_AUTOVSCROLL|ES_WANTRETURN,multiId,WS_EX_CLIENTEDGE);
        toggleInput_=child(L"BUTTON",L"활성화",WS_TABSTOP|BS_AUTOCHECKBOX,6107);
        hint_=child(L"STATIC",L"값을 변경하면 바로 적용됩니다.",SS_LEFT|SS_NOPREFIX,0);
        applyButton_=child(L"BUTTON",L"적용",WS_TABSTOP|BS_DEFPUSHBUTTON,applyId);
        ShowWindow(applyButton_,SW_HIDE);
        closeButton_=child(L"BUTTON",L"닫기",WS_TABSTOP|BS_PUSHBUTTON,closeId);
        pickButton_=child(L"BUTTON",L"객체 선택…",WS_TABSTOP|BS_PUSHBUTTON,pickId);
        copyButton_=child(L"BUTTON",L"속성 복사",WS_TABSTOP|BS_PUSHBUTTON,copyId);
        pasteButton_=child(L"BUTTON",L"속성 붙여넣기",WS_TABSTOP|BS_PUSHBUTTON,pasteId);
        refreshClipboard();
        for (auto input:{singleInput_,multiInput_}) if (input) SendMessageW(input,EM_SETLIMITTEXT,32767,0);
        setFont();
        populate();
        layout();
    }
    static std::wstring oneLine(std::wstring value) {
        std::replace(value.begin(),value.end(),L'\r',L' ');
        std::replace(value.begin(),value.end(),L'\n',L' ');
        return value;
    }
    void populate() {
        if (!list_) return;
        updating_=true;
        SendMessageW(list_,WM_SETREDRAW,FALSE,0);
        ListView_DeleteAllItems(list_);
        for (std::size_t i=0;i<fields_.size();++i) {
            LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=static_cast<int>(i);
            item.pszText=fields_[i].label.data();
            const auto row=ListView_InsertItem(list_,&item);
            auto display=oneLine(fields_[i].display);
            if (fields_[i].toggle && (display==L"1" || display==L"0"))
                display=display==L"1"?L"켜짐":L"꺼짐";
            ListView_SetItemText(list_,row,1,display.data());
        }
        if (!fields_.empty()) {
            selected_=std::min(selected_,fields_.size()-1);
            ListView_SetItemState(list_,static_cast<int>(selected_),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
            ListView_EnsureVisible(list_,static_cast<int>(selected_),FALSE);
        }
        SendMessageW(list_,WM_SETREDRAW,TRUE,0);
        InvalidateRect(list_,nullptr,TRUE);
        updating_=false;
        writeSelected();
    }
    void writeSelected() {
        if (!caption_ || !singleInput_ || !multiInput_ || !toggleInput_) return;
        updating_=true;
        const bool valid=selected_<fields_.size() && selected_<drafts_.size();
        const bool multiline=valid && fields_[selected_].multiline;
        const bool toggle=valid && fields_[selected_].toggle;
        SetWindowTextW(caption_,valid?fields_[selected_].label.c_str():L"편집할 항목이 없습니다.");
        const auto current=valid?drafts_[selected_]:std::wstring{};
        const auto input=multiline?multiInput_:singleInput_;
        setDecimalInput(singleInput_,valid && fields_[selected_].decimal);
        if (editorWindowText(input)!=current) SetWindowTextW(input,current.c_str());
        SendMessageW(toggleInput_,BM_SETCHECK,current==L"1"?BST_CHECKED:BST_UNCHECKED,0);
        ShowWindow(singleInput_,multiline || toggle?SW_HIDE:SW_SHOWNA);
        ShowWindow(multiInput_,multiline?SW_SHOWNA:SW_HIDE);
        ShowWindow(toggleInput_,toggle?SW_SHOWNA:SW_HIDE);
        SendMessageW(singleInput_,EM_SETREADONLY,valid && !fields_[selected_].editable,0);
        SendMessageW(multiInput_,EM_SETREADONLY,valid && !fields_[selected_].editable,0);
        // Read-only values remain selectable so IDs and diagnostics can be copied.
        EnableWindow(singleInput_,valid);
        EnableWindow(multiInput_,valid);
        EnableWindow(toggleInput_,valid && fields_[selected_].editable);
        EnableWindow(applyButton_,valid && fields_[selected_].editable && static_cast<bool>(apply_));
        const bool canPick=valid && !fields_[selected_].pickerLabel.empty() && static_cast<bool>(pick_);
        if (canPick) SetWindowTextW(pickButton_,fields_[selected_].pickerLabel.c_str());
        ShowWindow(pickButton_,canPick?SW_SHOWNA:SW_HIDE);
        EnableWindow(pickButton_,canPick);
        updating_=false;
        layout();
        presentHint();
    }
    void presentHint() {
        if (!hint_) return;
        const wchar_t* help=selected_<fields_.size() && !fields_[selected_].editable?
            L"읽기 전용 · 선택하여 복사할 수 있습니다.":
            selected_<fields_.size() && fields_[selected_].multiline?
            L"자동 적용 · Enter: 줄바꿈 · Esc: 입력 복원 / 닫기":
            selected_<fields_.size() && fields_[selected_].toggle?
            L"체크 상태를 바꾸면 바로 적용됩니다.":
            L"유효한 값은 자동 적용 · Esc: 입력 복원 / 닫기";
        SetWindowTextW(hint_,error_.empty()?help:error_.c_str());
    }
    void layout() {
        if (!window_ || !list_) return;
        RECT client{};GetClientRect(window_,&client);
        const int width=client.right, height=client.bottom;
        const int margin=px(16), gap=px(10), bottom=height-margin;
        const int buttonHeight=px(30), buttonWidth=px(88);
        const int buttonTop=bottom-buttonHeight;
        const int hintTop=buttonTop-px(27);
        const int editHeight=selected_<fields_.size() && fields_[selected_].multiline?px(82):px(29);
        const int inputTop=hintTop-gap-editHeight;
        const int captionTop=inputTop-px(27);
        const int listBottom=captionTop-gap;
        const int listTop=margin+(clipboard_.copy?px(40):0);
        MoveWindow(copyButton_,margin,margin,px(134),px(30),TRUE);
        MoveWindow(pasteButton_,margin+px(144),margin,px(170),px(30),TRUE);
        MoveWindow(list_,margin,listTop,std::max(1,width-2*margin),std::max(px(90),listBottom-listTop),TRUE);
        MoveWindow(caption_,margin,captionTop,std::max(1,width-2*margin),px(22),TRUE);
        MoveWindow(singleInput_,margin,inputTop,std::max(1,width-2*margin),px(29),TRUE);
        MoveWindow(multiInput_,margin,inputTop,std::max(1,width-2*margin),px(82),TRUE);
        MoveWindow(toggleInput_,margin,inputTop,std::max(1,width-2*margin),px(29),TRUE);
        MoveWindow(hint_,margin,hintTop,std::max(1,width-2*margin),px(22),TRUE);
        MoveWindow(closeButton_,width-margin-buttonWidth,buttonTop,buttonWidth,buttonHeight,TRUE);
        MoveWindow(applyButton_,width-margin-2*buttonWidth-gap,buttonTop,buttonWidth,buttonHeight,TRUE);
        MoveWindow(pickButton_,margin,buttonTop,px(145),buttonHeight,TRUE);
        const int columnWidth=std::max(px(120),(width-2*margin-px(18))*42/100);
        ListView_SetColumnWidth(list_,0,columnWidth);
        ListView_SetColumnWidth(list_,1,std::max(px(80),width-2*margin-px(18)-columnWidth));
    }
    void scheduleApply() {
        if (!window_ || updating_ || submitting_ || composing_ || autoApplyPosted_ ||
            selected_>=fields_.size() || selected_>=drafts_.size() ||
            !fields_[selected_].editable || drafts_[selected_]==fields_[selected_].input) return;
        autoApplyPosted_=PostMessageW(window_,autoApplyMessage,0,0)!=FALSE;
    }
    void refreshClipboard() {
        if (!copyButton_ || !pasteButton_) return;
        ShowWindow(copyButton_,clipboard_.copy?SW_SHOWNA:SW_HIDE);
        ShowWindow(pasteButton_,clipboard_.paste?SW_SHOWNA:SW_HIDE);
        SetWindowTextW(copyButton_,clipboard_.copyLabel.c_str());
        SetWindowTextW(pasteButton_,clipboard_.pasteLabel.c_str());
        EnableWindow(pasteButton_,clipboard_.paste && clipboard_.canPaste && clipboard_.canPaste());
    }
    void invokeClipboard(bool paste) {
        if (submitting_ || composing_) return;
        if (!paste) {applySelected();if (!error_.empty()) return;}
        const auto callback=paste?clipboard_.paste:clipboard_.copy;
        if (!callback) return;
        const auto window=window_;submitting_=true;
        try {error_=callback();} catch (...) {error_=L"컴포넌트 속성을 처리하지 못했습니다.";}
        submitting_=false;
        if (!window_ || window_!=window) return;
        if (paste && error_.empty()) discardDrafts();
        refreshClipboard();presentHint();
        if (error_.empty()) SetWindowTextW(hint_,paste?L"컴포넌트 속성 붙여넣음 · 저장 상태는 상단에서 확인하세요.":L"컴포넌트 속성 복사됨");
    }
    void applySelected() {
        autoApplyPosted_=false;
        if (submitting_ || composing_ || selected_>=fields_.size() || selected_>=drafts_.size() ||
            !fields_[selected_].editable || !apply_ || drafts_[selected_]==fields_[selected_].input) return;
        const auto index=selected_;
        const auto candidate=drafts_[index];
        if (fields_[index].decimal && !parseEditableNumber(candidate)) {
            showError(L"숫자를 소수점 둘째 자리까지 입력하세요.");
            return;
        }
        const auto window=window_;
        const auto handler=apply_;
        submitting_=true;
        std::wstring error;
        try { error=handler(index,candidate); }
        catch (...) { error=L"값을 적용하지 못했습니다."; }
        submitting_=false;
        if (!window_ || window_!=window) return;
        if (error.empty()) {
            if (index<fields_.size() && index<drafts_.size() && selected_==index) {
                // A caller update may already have installed its canonical value.
                if (fields_[index].input!=candidate && drafts_[index]==candidate) {
                    fields_[index].input=candidate;
                    fields_[index].display=candidate;
                    auto display=fields_[index].toggle?(candidate==L"1"?L"켜짐":L"꺼짐"):oneLine(candidate);
                    ListView_SetItemText(list_,static_cast<int>(index),1,display.data());
                }
            }
            error_=L"적용됨 · 저장 상태는 상단에서 확인하세요.";
        } else error_=std::move(error);
        presentHint();
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        auto* self=reinterpret_cast<ProjectComponentDialog*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCCREATE) {
            self=static_cast<ProjectComponentDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
            self->window_=window;
        }
        if (!self) return DefWindowProcW(window,message,wp,lp);
        switch (message) {
        case WM_CREATE:self->dpi_=GetDpiForWindow(window);self->createControls();return 0;
        case WM_SIZE:self->layout();return 0;
        case autoApplyMessage:
            if (self->autoApplyPosted_) self->applySelected();
            return 0;
        case WM_DPICHANGED: {
            self->dpi_=HIWORD(wp);
            const auto* bounds=reinterpret_cast<RECT*>(lp);
            SetWindowPos(window,nullptr,bounds->left,bounds->top,bounds->right-bounds->left,bounds->bottom-bounds->top,
                SWP_NOZORDER|SWP_NOACTIVATE);
            self->setFont();self->layout();return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* size=reinterpret_cast<MINMAXINFO*>(lp);
            size->ptMinTrackSize={self->px(470),self->px(350)};
            return 0;
        }
        case WM_NOTIFY: {
            const auto* notice=reinterpret_cast<NMHDR*>(lp);
            if (notice && notice->hwndFrom==self->list_ && notice->code==LVN_ITEMCHANGED && !self->updating_) {
                const auto* changed=reinterpret_cast<NMLISTVIEW*>(lp);
                if (changed->iItem>=0 && (changed->uNewState&LVIS_SELECTED) &&
                    static_cast<std::size_t>(changed->iItem)<self->fields_.size()) {
                    const auto label=self->fields_[static_cast<std::size_t>(changed->iItem)].label;
                    self->applySelected();
                    if (!self->window_ || self->window_!=window) return 0;
                    const auto selected=std::find_if(self->fields_.begin(),self->fields_.end(),[&](const auto& field){return field.label==label;});
                    if (selected==self->fields_.end()) return 0;
                    self->selected_=static_cast<std::size_t>(selected-self->fields_.begin());
                    self->updating_=true;
                    ListView_SetItemState(self->list_,-1,0,LVIS_SELECTED|LVIS_FOCUSED);
                    ListView_SetItemState(self->list_,static_cast<int>(self->selected_),LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
                    self->updating_=false;
                    self->error_.clear();
                    self->writeSelected();
                }
            }
            return 0;
        }
        case WM_ACTIVATE:self->refreshClipboard();return 0;
        case WM_COMMAND:
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==copyId) {self->invokeClipboard(false);return 0;}
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==pasteId) {self->invokeClipboard(true);return 0;}
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==applyId) {self->applySelected();return 0;}
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==closeId) {self->applySelected();self->close();return 0;}
            if (HIWORD(wp)==BN_CLICKED && LOWORD(wp)==pickId && self->pick_ &&
                self->selected_<self->fields_.size() && !self->fields_[self->selected_].pickerLabel.empty()) {
                self->pick_(self->selected_);return 0;
            }
            if (HIWORD(wp)==BN_CLICKED && reinterpret_cast<HWND>(lp)==self->toggleInput_ &&
                self->selected_<self->drafts_.size()) {
                self->drafts_[self->selected_]=SendMessageW(self->toggleInput_,BM_GETCHECK,0,0)==BST_CHECKED?L"1":L"0";
                self->error_.clear();self->presentHint();self->scheduleApply();return 0;
            }
            if (HIWORD(wp)==EN_CHANGE && !self->updating_ && self->selected_<self->drafts_.size() &&
                (reinterpret_cast<HWND>(lp)==self->singleInput_ || reinterpret_cast<HWND>(lp)==self->multiInput_)) {
                self->drafts_[self->selected_]=editorWindowText(reinterpret_cast<HWND>(lp));
                self->error_.clear();self->presentHint();self->scheduleApply();return 0;
            }
            if (HIWORD(wp)==EN_KILLFOCUS && !self->updating_ &&
                (reinterpret_cast<HWND>(lp)==self->singleInput_ || reinterpret_cast<HWND>(lp)==self->multiInput_)) {
                self->applySelected();return 0;
            }
            break;
        case WM_CLOSE:self->applySelected();self->close();return 0;
        case WM_NCDESTROY:
            self->window_=self->list_=self->caption_=self->singleInput_=self->multiInput_=self->toggleInput_=nullptr;
            self->hint_=self->applyButton_=self->closeButton_=self->pickButton_=nullptr;
            self->copyButton_=self->pasteButton_=nullptr;self->clipboard_={};
            if (self->font_) {DeleteObject(self->font_);self->font_=nullptr;}
            self->fields_.clear();self->drafts_.clear();
            self->apply_={};self->pick_={};self->owner_=nullptr;
            self->title_.clear();self->error_.clear();
            self->autoApplyPosted_=self->composing_=false;
            SetWindowLongPtrW(window,GWLP_USERDATA,0);
            break;
        }
        return DefWindowProcW(window,message,wp,lp);
    }
};

} // namespace hud
