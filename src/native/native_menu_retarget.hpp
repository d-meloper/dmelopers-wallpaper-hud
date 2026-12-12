#pragma once

#include "hud_context_menu.hpp"

#include <optional>

namespace hud::canvas_menu {
namespace detail {

// TrackPopupMenuEx runs its own message loop. Return the outside right-button
// gesture or the captured shortcut to the canvas after the popup closes.
class NativeMenuRetarget {
public:
    NativeMenuRetarget(Retarget* result,ShortcutHandler shortcuts) noexcept : result_(result),shortcuts_(shortcuts) {
        if ((!result_ && !shortcuts_) || active_) return;
        hook_=SetWindowsHookExW(WH_MSGFILTER,filter,nullptr,GetCurrentThreadId());
        if (hook_) active_=this;
    }
    ~NativeMenuRetarget() {
        if (!hook_) return;
        active_=nullptr;
        UnhookWindowsHookEx(hook_);
    }
    NativeMenuRetarget(const NativeMenuRetarget&)=delete;
    NativeMenuRetarget& operator=(const NativeMenuRetarget&)=delete;
    std::optional<UINT> shortcutCommand() const noexcept { return shortcutCommand_; }

private:
    Retarget* result_;
    ShortcutHandler shortcuts_;
    HHOOK hook_{};
    std::optional<bool> outsideRightPress_;
    std::optional<UINT> shortcutCommand_;
    static inline thread_local NativeMenuRetarget* active_{};

    static bool insideMenu(POINT point) noexcept {
        const auto window=WindowFromPoint(point);
        if (!window || GetWindowThreadProcessId(window,nullptr)!=GetCurrentThreadId()) return false;
        wchar_t name[16]{};
        return GetClassNameW(window,name,static_cast<int>(sizeof(name)/sizeof(*name))) &&
            lstrcmpW(name,L"#32768")==0;
    }

    bool handle(const MSG& message) noexcept {
        if (shortcuts_) {
            const auto shortcut=shortcuts_(message);
            if (shortcut.action==ShortcutResult::Action::Consume) return true;
            if (shortcut.action==ShortcutResult::Action::Close) {
                if (EndMenu()) shortcutCommand_=shortcut.command;
                return true;
            }
        }
        if (!result_) return false;
        switch (message.message) {
        case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK:
        case WM_NCRBUTTONDOWN: case WM_NCRBUTTONDBLCLK:
            outsideRightPress_.reset();
            if (insideMenu(message.pt)) return false;
            outsideRightPress_=GetKeyState(VK_CONTROL)<0;
            return true;
        case WM_RBUTTONUP: case WM_NCRBUTTONUP: {
            if (!outsideRightPress_) return false;
            const bool control=*outsideRightPress_;
            const bool reopen=!insideMenu(message.pt);
            outsideRightPress_.reset();
            if (!EndMenu()) return false;
            if (reopen) *result_={message.pt,control,true};
            return true;
        }
        case WM_LBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        case WM_NCLBUTTONDOWN: case WM_NCMBUTTONDOWN: case WM_NCXBUTTONDOWN:
            outsideRightPress_.reset();
            return false;
        default:
            return false;
        }
    }

    static LRESULT CALLBACK filter(int code,WPARAM key,LPARAM data) noexcept {
        if (code==MSGF_MENU && data && active_ &&
            active_->handle(*reinterpret_cast<const MSG*>(data))) return TRUE;
        return CallNextHookEx(nullptr,code,key,data);
    }
};

} // namespace detail

inline UINT trackNativePopup(HMENU menu,UINT flags,HWND owner,POINT point,Retarget* retarget,
    ShortcutHandler shortcuts={}) {
    detail::NativeMenuRetarget input(retarget,shortcuts);
    const auto command=static_cast<UINT>(TrackPopupMenuEx(menu,flags,point.x,point.y,owner,nullptr));
    return input.shortcutCommand().value_or(command);
}

} // namespace hud::canvas_menu
