#pragma once

#include "core/fullscreen_playback.hpp"
#include "core/object.hpp"
#include <dwmapi.h>
#include <windows.h>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace hud {

class DesktopPlaybackPolicy {
public:
    DesktopPlaybackPolicy()=default;
    DesktopPlaybackPolicy(const DesktopPlaybackPolicy&)=delete;
    DesktopPlaybackPolicy& operator=(const DesktopPlaybackPolicy&)=delete;
    ~DesktopPlaybackPolicy() { unbind(); }

    bool bind(HWND receiver,UINT refreshMessage,UINT_PTR refreshTimer) {
        receiver_=receiver;message_=refreshMessage;timer_=refreshTimer;
        power_=RegisterPowerSettingNotification(receiver_,&GUID_SESSION_DISPLAY_STATUS,DEVICE_NOTIFY_WINDOW_HANDLE);
        return power_!=nullptr;
    }
    void unbind() {
        stopWatching();
        if (power_) UnregisterPowerSettingNotification(std::exchange(power_,nullptr));
        receiver_=nullptr;
    }
    bool configure(FullscreenPlayback setting) {
        setting_=setting;
        if (setting_==FullscreenPlayback::Continue) { stopWatching();return true; }
        if (!receiver_ || watching_) return true;
        watching_=true;
        hooks_[0]=watch(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND);
        hooks_[1]=watch(EVENT_SYSTEM_MINIMIZESTART,EVENT_SYSTEM_MINIMIZEEND);
        hooks_[2]=watch(EVENT_OBJECT_DESTROY,EVENT_OBJECT_HIDE);
        hooks_[3]=watch(EVENT_OBJECT_STATECHANGE,EVENT_OBJECT_LOCATIONCHANGE);
        hooks_[4]=watch(EVENT_OBJECT_CLOAKED,EVENT_OBJECT_UNCLOAKED);
        return std::ranges::all_of(hooks_,[](auto hook) { return hook!=nullptr; });
    }
    void cancelRefresh() {
        if (waiting_ && receiver_) KillTimer(receiver_,timer_);
        waiting_=posted_=false;
    }
    bool deferRefresh() {
        posted_=false;
        if (watching_ && !waiting_) waiting_=SetTimer(receiver_,timer_,50,nullptr)!=0;
        return waiting_ || !watching_;
    }
    bool displayPower(WPARAM event,LPARAM parameter) {
        if (event!=PBT_POWERSETTINGCHANGE || !parameter) return false;
        const auto& notice=*reinterpret_cast<const POWERBROADCAST_SETTING*>(parameter);
        if (!IsEqualGUID(notice.PowerSetting,GUID_SESSION_DISPLAY_STATUS) || notice.DataLength!=sizeof(DWORD)) return false;
        DWORD value{};
        std::memcpy(&value,notice.Data,sizeof(value));
        if (value>PowerMonitorDim) return false;
        displayOff_=value==PowerMonitorOff;
        return true;
    }
    void systemSuspended(bool value) { systemSuspended_=value; }
    bool screenOff() const { return displayOff_ || systemSuspended_; }
    bool refresh(const Screen& screen) {
        cancelRefresh();
        PlaybackMonitors next;
        foreground_=nullptr;
        if (!screenOff() && setting_!=FullscreenPlayback::Continue) {
            if (const auto current=GetForegroundWindow()) foreground_=GetAncestor(current,GA_ROOT);
            next=coveredMonitors(foreground_,screen);
        }
        const auto mode=screenOff()?FullscreenPlayback::Stop:next.empty()?FullscreenPlayback::Continue:setting_;
        const bool changed=mode!=applied_ || next!=covered_ || globalStop_!=screenOff();
        globalStop_=screenOff();applied_=mode;covered_=std::move(next);
        return changed;
    }
    bool restricted() const { return applied_!=FullscreenPlayback::Continue; }
    bool allStopped() const { return globalStop_; }
    bool stopping() const { return applied_==FullscreenPlayback::Stop; }
    bool anyRunning(const Screen& screen) const {
        return !restricted() || std::ranges::any_of(screen.monitors,[&](const auto& monitor) {
            return mode(monitor.id)==FullscreenPlayback::Continue;
        });
    }
    FullscreenPlayback mode(std::wstring_view monitor) const {
        return globalStop_ || covered_.contains(monitor)?applied_:FullscreenPlayback::Continue;
    }
    FullscreenPlayback mode(const Screen& screen,Point point) const {
        const auto* monitor=screen.monitorAt(point);
        return monitor?mode(monitor->id):globalStop_?FullscreenPlayback::Stop:FullscreenPlayback::Continue;
    }
    template<class Bounds> bool shows(const Screen& screen,const Bounds& bounds) const {
        if (!restricted()) return true;
        if (globalStop_) return false;
        return std::ranges::any_of(screen.monitors,[&](const auto& monitor) {
            const auto& pixels=monitor.pixels;
            return mode(monitor.id)==FullscreenPlayback::Continue && bounds.left<pixels.right &&
                bounds.right>pixels.left && bounds.top<pixels.bottom && bounds.bottom>pixels.top;
        });
    }

private:
    static PlaybackMonitors coveredMonitors(HWND window,const Screen& screen) {
        if (!window || window==GetDesktopWindow() || window==GetShellWindow() ||
            !IsWindowVisible(window) || IsIconic(window) ||
            (GetWindowLongPtrW(window,GWL_EXSTYLE)&(WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE))) return {};
        DWORD process{};
        if (!GetWindowThreadProcessId(window,&process) || process==GetCurrentProcessId()) return {};
        DWORD cloaked{};
        if (SUCCEEDED(DwmGetWindowAttribute(window,DWMWA_CLOAKED,&cloaked,sizeof(cloaked))) && cloaked) return {};
        wchar_t name[64]{};
        GetClassNameW(window,name,static_cast<int>(std::size(name)));
        const std::wstring_view type{name};
        if (type==L"Progman" || type==L"WorkerW" || type==L"Shell_TrayWnd" || type==L"Shell_SecondaryTrayWnd") return {};
        RECT frame{};
        if (FAILED(DwmGetWindowAttribute(window,DWMWA_EXTENDED_FRAME_BOUNDS,&frame,sizeof(frame))) &&
            !GetWindowRect(window,&frame)) return {};
        const PixelRect bounds{frame.left,frame.top,frame.right,frame.bottom};
        if (IsZoomed(window)) return playbackMonitorCoverage(screen,bounds,{},true);
        RECT client{};
        if (!GetClientRect(window,&client)) return {};
        POINT origin{client.left,client.top},end{client.right,client.bottom};
        if (!ClientToScreen(window,&origin) || !ClientToScreen(window,&end)) return {};
        return playbackMonitorCoverage(screen,bounds,PixelRect{origin.x,origin.y,end.x,end.y},false);
    }
    static void CALLBACK callback(HWINEVENTHOOK hook,DWORD event,HWND window,LONG object,LONG child,DWORD,DWORD) {
        const auto found=watches_.find(hook);
        if (found==watches_.end()) return;
        auto& self=*found->second;
        if (event>=EVENT_OBJECT_CREATE && (object!=OBJID_WINDOW || child!=CHILDID_SELF ||
            (window!=self.foreground_ && window!=GetForegroundWindow()))) return;
        if (!self.waiting_ && !self.posted_)
            self.posted_=PostMessageW(self.receiver_,self.message_,0,0)!=FALSE;
    }
    HWINEVENTHOOK watch(DWORD first,DWORD last) {
        const auto hook=SetWinEventHook(first,last,nullptr,callback,0,0,WINEVENT_OUTOFCONTEXT);
        if (hook) watches_.emplace(hook,this);
        return hook;
    }
    void stopWatching() {
        cancelRefresh();
        watching_=false;
        for (auto& hook:hooks_) if (hook) {
            watches_.erase(hook);UnhookWinEvent(std::exchange(hook,nullptr));
        }
    }

    inline static thread_local std::map<HWINEVENTHOOK,DesktopPlaybackPolicy*> watches_;
    HWND receiver_{},foreground_{};
    UINT message_{};
    UINT_PTR timer_{};
    HPOWERNOTIFY power_{};
    std::array<HWINEVENTHOOK,5> hooks_{};
    FullscreenPlayback setting_{FullscreenPlayback::Continue},applied_{FullscreenPlayback::Continue};
    PlaybackMonitors covered_;
    bool displayOff_{},systemSuspended_{},globalStop_{},watching_{},waiting_{},posted_{};
};

} // namespace hud
