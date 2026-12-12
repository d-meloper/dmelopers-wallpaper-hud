#pragma once

#include "project_property.hpp"
#include <windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace hud {
namespace project_update_ms_prompt {
inline constexpr int inputId=3101,errorId=3102;
struct State {
    std::wstring subject;
    std::int32_t minimum{1};
    std::int32_t suggestion{1000};
    std::optional<std::int32_t> accepted;
    HFONT font{};
};
inline std::optional<std::int32_t> readValidInput(HWND input,std::int32_t minimum) {
    if (!input) return {};
    const auto length=GetWindowTextLengthW(input);
    std::wstring text(static_cast<std::size_t>(length)+1,L'\0');
    text.resize(GetWindowTextW(input,text.data(),length+1));
    std::wstring error;
    const auto parsed=parseProjectProperty(ProjectProperty::UpdateMs,text,error);
    const auto value=parsed?std::get_if<std::int64_t>(&parsed->value):nullptr;
    if (!value || *value<minimum || *value>maxObjectUpdateMs) return {};
    return static_cast<std::int32_t>(*value);
}
inline INT_PTR CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    auto* state=reinterpret_cast<State*>(GetWindowLongPtrW(window,DWLP_USER));
    if (message==WM_INITDIALOG) {
        state=reinterpret_cast<State*>(lp);
        SetWindowLongPtrW(window,DWLP_USER,lp);
        const auto dpi=GetDpiForWindow(window);
        const auto px=[=](int value){return MulDiv(value,dpi,96);};
        state->font=CreateFontW(-MulDiv(10,dpi,72),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,
            DEFAULT_CHARSET,0,0,0,0,L"Segoe UI");
        const auto add=[&](const wchar_t* kind,const std::wstring& label,DWORD style,int id,
            int x,int y,int width,int height) {
            const auto control=CreateWindowExW(std::wstring_view(kind)==L"EDIT"?WS_EX_CLIENTEDGE:0,
                kind,label.c_str(),WS_CHILD|WS_VISIBLE|style,px(x),px(y),px(width),px(height),
                window,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
            if (control && state->font)
                SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(state->font),TRUE);
            return control;
        };
        SetWindowTextW(window,L"UpdateMs 설정");
        RECT bounds{0,0,px(420),px(164)};
        AdjustWindowRectExForDpi(&bounds,GetWindowLongW(window,GWL_STYLE),FALSE,
            GetWindowLongW(window,GWL_EXSTYLE),dpi);
        const auto parent=GetParent(window);
        RECT owner{};GetWindowRect(parent,&owner);
        SetWindowPos(window,nullptr,owner.left+px(32),owner.top+px(42),
            bounds.right-bounds.left,bounds.bottom-bounds.top,SWP_NOZORDER);
        add(L"STATIC",state->subject,SS_LEFT,0,16,14,388,40);
        add(L"STATIC",L"UpdateMs",SS_LEFT,0,16,63,95,27);
        const auto input=add(L"EDIT",std::to_wstring(state->suggestion),
            WS_TABSTOP|ES_AUTOHSCROLL,inputId,112,57,135,31);
        add(L"STATIC",L"",SS_LEFT,errorId,16,96,388,29);
        add(L"BUTTON",L"적용",WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,210,127,92,28);
        add(L"BUTTON",L"취소",WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,312,127,92,28);
        if (input) {SetFocus(input);SendMessageW(input,EM_SETSEL,0,-1);}
        return FALSE;
    }
    if (message==WM_COMMAND && state) {
        if (LOWORD(wp)==IDCANCEL) {EndDialog(window,IDCANCEL);return TRUE;}
        if (LOWORD(wp)==IDOK) {
            const auto value=readValidInput(GetDlgItem(window,inputId),state->minimum);
            if (!value) {
                SetDlgItemTextW(window,errorId,
                    (L"UpdateMs는 "+std::to_wstring(state->minimum)+L"~86400000 ms여야 합니다.").c_str());
                SetFocus(GetDlgItem(window,inputId));
                return TRUE;
            }
            state->accepted=*value;
            EndDialog(window,IDOK);
            return TRUE;
        }
    }
    if (message==WM_DESTROY && state && state->font) {DeleteObject(state->font);state->font=nullptr;}
    return FALSE;
}
}
inline std::optional<std::int32_t> promptProjectUpdateMs(HWND owner,std::wstring subject,
    std::int32_t minimum=1,std::int32_t suggestion=1000) {
    if (!owner || !IsWindow(owner)) return {};
    struct alignas(DWORD) Template {DLGTEMPLATE value;WORD menu{},kind{},title{};} resource{};
    resource.value.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME;
    resource.value.dwExtendedStyle=WS_EX_CONTROLPARENT;
    resource.value.cx=250;resource.value.cy=100;
    project_update_ms_prompt::State state{std::move(subject),minimum,suggestion};
    const auto result=DialogBoxIndirectParamW(GetModuleHandleW(nullptr),&resource.value,owner,
        project_update_ms_prompt::procedure,reinterpret_cast<LPARAM>(&state));
    return result==IDOK?state.accepted:std::nullopt;
}
}
