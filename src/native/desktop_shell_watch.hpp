#pragma once
#include "desktop_surface.hpp"
#include <array>
#include <unordered_map>
#include <utility>

namespace hud {
// Out-of-context notifications never enter Explorer or render in its callback.
// The top-level owner survives when Explorer destroys its wallpaper children.
class DesktopShellWatch {
public:
    enum Change : unsigned { Structure=1, Icons=2, Foreground=4, Geometry=8, Stacking=16, Appbar=32, DesktopOrder=64 };
    DesktopShellWatch(HWND owner,UINT message,const DesktopSurfaceParent& parent)
        :owner_(owner),message_(message),parent_(parent),shell_(GetShellWindow()) {
        GetWindowThreadProcessId(shell_,&process_);
        if (process_) {
            hooks_[0]=SetWinEventHook(EVENT_OBJECT_CREATE,EVENT_OBJECT_NAMECHANGE,nullptr,
                callback,process_,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
            hooks_[1]=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,nullptr,
                callback,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
            // Wallpaper siblings belong to another process, not Explorer.
            hooks_[2]=SetWinEventHook(EVENT_OBJECT_CREATE,EVENT_OBJECT_REORDER,nullptr,
                callback,0,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
            for (const auto hook:hooks_) if (hook) watches_.emplace(hook,this);
        }
    }
    ~DesktopShellWatch() {
        for (const auto hook:hooks_) if (hook) { watches_.erase(hook); UnhookWinEvent(hook); }
    }
    DWORD process() const { return process_; }
    unsigned takeChanges() { pending_=false; return std::exchange(changes_,0u); }
private:
    static void CALLBACK callback(HWINEVENTHOOK hook,DWORD event,HWND window,LONG object,LONG child,DWORD,DWORD) {
        const auto found=watches_.find(hook); if (found==watches_.end() || !window) return;
        auto& self=*found->second;
        unsigned change{};
        if (hook==self.hooks_[2]) {
            // A top-level Z-order change can report the desktop container as
            // its parent. Win+D may raise Progman after the foreground event.
            if (event==EVENT_OBJECT_REORDER && window==GetDesktopWindow() &&
                child==CHILDID_SELF && (object==OBJID_WINDOW || object==OBJID_CLIENT)) {
                change=DesktopOrder;
            } else {
                // SetWindowPos on a wallpaper child reports the parent client
                // area's reorder, not an OBJID_WINDOW event for that child.
                const bool windowObject=object==OBJID_WINDOW || (event==EVENT_OBJECT_REORDER && object==OBJID_CLIENT);
                if (!windowObject || child!=CHILDID_SELF ||
                    (event!=EVENT_OBJECT_CREATE && event!=EVENT_OBJECT_SHOW && event!=EVENT_OBJECT_REORDER) ||
                    !self.parent_.window || (window!=self.parent_.window && !IsChild(self.parent_.window,window) &&
                        window!=self.parent_.frontWindow && !IsChild(self.parent_.frontWindow,window))) return;
                change=Stacking;
            }
        } else if (event==EVENT_SYSTEM_FOREGROUND) {
            DWORD process{}; GetWindowThreadProcessId(window,&process);
            // Every foreground switch can settle its Z order after the event.
            // A folder window can share Explorer's PID with the desktop.
            // Its activation changes stacking, not the desktop icon cells.
            change=Foreground;
            if (process==self.process_ && (window==self.shell_ || window==self.parent_.window ||
                window==self.parent_.frontWindow || window==self.parent_.iconView ||
                (self.parent_.iconView && IsChild(self.parent_.iconView,window)))) change|=Icons;
        } else if (window==self.parent_.window || window==self.parent_.frontWindow || window==self.parent_.iconView || window==self.shell_) {
            if (event==EVENT_OBJECT_DESTROY || event==EVENT_OBJECT_CREATE || event==EVENT_OBJECT_SHOW || event==EVENT_OBJECT_HIDE)
                change=Structure|Icons;
            else if (event==EVENT_OBJECT_LOCATIONCHANGE) change=Geometry|Icons;
            else if (event==EVENT_OBJECT_REORDER || event==EVENT_OBJECT_NAMECHANGE) change=Icons;
        } else if (self.parent_.iconView && IsChild(self.parent_.iconView,window)) {
            if (event==EVENT_OBJECT_LOCATIONCHANGE || event==EVENT_OBJECT_REORDER || event==EVENT_OBJECT_NAMECHANGE ||
                event==EVENT_OBJECT_CREATE || event==EVENT_OBJECT_DESTROY) change=Icons;
        } else if (object==OBJID_WINDOW && child==CHILDID_SELF &&
            (event==EVENT_OBJECT_CREATE || event==EVENT_OBJECT_SHOW)) {
            wchar_t name[64]{}; GetClassNameW(window,name,64);
            if (!wcscmp(name,L"WorkerW") || !wcscmp(name,L"SHELLDLL_DefView")) change=Structure|Icons;
        }
        if (object==OBJID_WINDOW && child==CHILDID_SELF &&
            (event==EVENT_OBJECT_SHOW || event==EVENT_OBJECT_HIDE || event==EVENT_OBJECT_LOCATIONCHANGE)) {
            wchar_t name[64]{}; GetClassNameW(window,name,64);
            if (!wcscmp(name,L"Shell_TrayWnd") || !wcscmp(name,L"Shell_SecondaryTrayWnd")) change|=Appbar;
        }
        if (!change) return;
        self.changes_|=change;
        if (!self.pending_) self.pending_=PostMessageW(self.owner_,self.message_,0,0)!=FALSE;
    }
    HWND owner_{},shell_{};
    UINT message_{};
    DesktopSurfaceParent parent_{};
    DWORD process_{};
    std::array<HWINEVENTHOOK,3> hooks_{};
    unsigned changes_{};
    bool pending_{};
    inline static thread_local std::unordered_map<HWINEVENTHOOK,DesktopShellWatch*> watches_;
};
}
