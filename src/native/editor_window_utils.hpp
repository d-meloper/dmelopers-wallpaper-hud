#pragma once

#include <windows.h>
#include <commctrl.h>
#include "core/object.hpp"
#include "number.hpp"
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <span>
#include <vector>

namespace hud {

// User-facing windows must receive both client and caption input even where a
// HUD input proxy overlaps them. Hidden/minimized hosts leave no hole.
inline std::optional<PixelRect> visibleWindowInputBounds(HWND window) {
    RECT bounds{};
    if (!window || !IsWindowVisible(window) || IsIconic(window) || !GetWindowRect(window,&bounds)) return {};
    return PixelRect{bounds.left,bounds.top,bounds.right,bounds.bottom};
}

inline void appendVisibleWindowInputExclusions(std::vector<PixelRect>& exclusions,std::span<const HWND> windows) {
    for (const auto window:windows)
        if (const auto bounds=visibleWindowInputBounds(window)) exclusions.push_back(*bounds);
}

inline std::wstring editorWindowText(HWND control) {
    std::wstring value(static_cast<std::size_t>(GetWindowTextLengthW(control))+1,L'\0');
    value.resize(GetWindowTextW(control,value.data(),static_cast<int>(value.size())));
    return value;
}

namespace decimal_control {
inline constexpr UINT_PTR subclass=0x484454;
// A positive step has a clear sign bit. Use it to track the control's IME
// state while keeping the configured step in the existing subclass data.
inline constexpr DWORD_PTR composing=DWORD_PTR{1}<<(std::numeric_limits<DWORD_PTR>::digits-1);

inline bool canInsert(HWND window,std::wstring_view insertion) {
    auto candidate=editorWindowText(window);
    DWORD start{},end{};
    SendMessageW(window,EM_GETSEL,reinterpret_cast<WPARAM>(&start),reinterpret_cast<LPARAM>(&end));
    candidate.replace(std::min<std::size_t>(start,candidate.size()),end-start,insertion);
    return acceptsDecimalInput(candidate);
}

inline bool canPaste(HWND window) {
    if (!OpenClipboard(window)) return false;
    struct Clipboard { ~Clipboard() { CloseClipboard(); } } clipboard;
    const auto handle=GetClipboardData(CF_UNICODETEXT);
    if (!handle) return false;
    const auto value=static_cast<const wchar_t*>(GlobalLock(handle));
    if (!value) return false;
    struct Lock { HANDLE handle; ~Lock() { GlobalUnlock(handle); } } lock{handle};
    const auto size=GlobalSize(handle)/sizeof(wchar_t);
    const auto end=std::find(value,value+size,L'\0');
    return canInsert(window,std::wstring_view(value,static_cast<std::size_t>(end-value)));
}

inline void adjust(HWND window,double delta) {
    const auto text=editorWindowText(window);
    const auto value=parseEditableNumber(text);
    if (!value || !std::isfinite(*value+delta)) return;
    const auto candidate=editableNumber(*value+delta);
    if (candidate==text || candidate.size()>static_cast<std::size_t>(SendMessageW(window,EM_GETLIMITTEXT,0,0))) return;
    SendMessageW(window,EM_SETSEL,0,-1);
    SendMessageW(window,EM_REPLACESEL,TRUE,reinterpret_cast<LPARAM>(candidate.c_str()));
}

inline LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    if (message==WM_NCDESTROY) RemoveWindowSubclass(window,procedure,id);
    else if (message==WM_IME_STARTCOMPOSITION) SetWindowSubclass(window,procedure,id,data|composing);
    else if (message==WM_IME_ENDCOMPOSITION) SetWindowSubclass(window,procedure,id,data&~composing);
    else if (message==WM_GETDLGCODE && lp && !(data&composing)) {
        const auto& key=*reinterpret_cast<const MSG*>(lp);
        if (key.message==WM_KEYDOWN && (key.wParam==VK_UP || key.wParam==VK_DOWN))
            return DefSubclassProc(window,message,wp,lp)|DLGC_WANTARROWS;
    }
    try {
        if (message==WM_KEYDOWN && (wp==VK_UP || wp==VK_DOWN) && !(data&composing) &&
            GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_SHIFT)>=0 && GetKeyState(VK_MENU)>=0 &&
            IsWindowEnabled(window) && !(GetWindowLongPtrW(window,GWL_STYLE)&ES_READONLY)) {
            const auto step=std::bit_cast<double>(data);
            adjust(window,wp==VK_UP?step:-step);
            return 0;
        } else if (message==WM_PASTE || (message==WM_CHAR && wp==22)) {
            if (!canPaste(window)) return 0;
        } else if ((message==WM_CHAR || message==WM_IME_CHAR) && wp>=L' ') {
            const wchar_t character=static_cast<wchar_t>(wp);
            if (!canInsert(window,std::wstring_view(&character,1))) return 0;
        }
    } catch (...) { return 0; }
    return DefSubclassProc(window,message,wp,lp);
}
}

inline void setDecimalInput(HWND control,bool enabled=true,double step=defaultEditableDecimalStep) {
    if (!enabled) {
        RemoveWindowSubclass(control,decimal_control::procedure,decimal_control::subclass);
        return;
    }
    DWORD_PTR old{};
    GetWindowSubclass(control,decimal_control::procedure,decimal_control::subclass,&old);
    const auto configured=std::bit_cast<DWORD_PTR>(std::isfinite(step) && step>0?step:defaultEditableDecimalStep);
    SetWindowSubclass(control,decimal_control::procedure,decimal_control::subclass,
        configured|(old&decimal_control::composing));
}

inline std::wstring editorColorText(std::uint32_t value) {
    std::wostringstream out;
    out<<L'#'<<std::uppercase<<std::hex<<std::setw(6)<<std::setfill(L'0')<<value;
    return out.str();
}

struct EditorClientSizeDip { int width{},height{}; };

inline EditorClientSizeDip editorClientSizeDip(HWND window,UINT dpi) {
    RECT client{};
    GetClientRect(window,&client);
    return {std::max(1,MulDiv(client.right,96,static_cast<int>(dpi))),
        std::max(1,MulDiv(client.bottom,96,static_cast<int>(dpi)))};
}

struct EditorWindowPlacement { LONG x{},y{},width{},height{}; };

inline EditorWindowPlacement editorWindowPlacement(HWND owner,RECT bounds,int padding) {
    RECT anchor{};
    if (owner) GetWindowRect(owner,&anchor);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST),&monitor);
    const auto width=std::min(bounds.right-bounds.left,
        std::max(1L,monitor.rcWork.right-monitor.rcWork.left-padding));
    const auto height=std::min(bounds.bottom-bounds.top,
        std::max(1L,monitor.rcWork.bottom-monitor.rcWork.top-padding));
    const auto x=std::clamp(anchor.left+padding,monitor.rcWork.left,
        std::max(monitor.rcWork.left,monitor.rcWork.right-width));
    const auto y=std::clamp(anchor.top+padding,monitor.rcWork.top,
        std::max(monitor.rcWork.top,monitor.rcWork.bottom-height));
    return {x,y,width,height};
}

} // namespace hud
