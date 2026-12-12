#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace hud {
// One user-initiated screen sample owned by the visible editor window.
class SettingsScreenColor {
public:
    using Reply=std::function<void(std::string,std::optional<COLORREF>,bool failed)>;

    bool start(HINSTANCE instance,HWND owner,std::string request,Reply reply) {
        if (window_ || GetForegroundWindow()!=owner) return false;
        const int width=GetSystemMetrics(SM_CXVIRTUALSCREEN),height=GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (width<=0 || height<=0) return false;
        WNDCLASSW type{};
        type.lpfnWndProc=procedure;
        type.hInstance=instance;
        type.hCursor=LoadCursorW(nullptr,IDC_CROSS);
        type.hbrBackground=static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        type.lpszClassName=L"WallpaperHUD.SettingsScreenColor";
        if (!RegisterClassW(&type) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
        window_=CreateWindowExW(WS_EX_TOPMOST|WS_EX_TOOLWINDOW|WS_EX_LAYERED,type.lpszClassName,L"",
            WS_POPUP,GetSystemMetrics(SM_XVIRTUALSCREEN),GetSystemMetrics(SM_YVIRTUALSCREEN),
            width,height,owner,nullptr,instance,this);
        if (!window_) return false;
        if (!SetLayeredWindowAttributes(window_,0,1,LWA_ALPHA)) {
            DestroyWindow(std::exchange(window_,nullptr));
            return false;
        }
        owner_=owner;
        request_=std::move(request);
        reply_=std::move(reply);
        ShowWindow(window_,SW_SHOW);
        SetForegroundWindow(window_);
        if (GetForegroundWindow()!=window_) {
            finish(false,false,true);
            return true;
        }
        armed_=true;
        return true;
    }

    void cancel() { finish(false,false); }
    void cancel(std::string_view request) {
        if (request_==request) finish(false,true);
    }

private:
    void finish(bool sample,bool restoreFocus,bool failed=false) {
        const auto window=std::exchange(window_,nullptr);
        if (!window) return;
        armed_=false;
        const auto owner=std::exchange(owner_,nullptr);
        auto request=std::exchange(request_,{});
        auto reply=std::exchange(reply_,{});
        const bool restore=restoreFocus && GetForegroundWindow()==window;
        POINT point{};
        const bool positioned=sample && GetCursorPos(&point);
        ShowWindow(window,SW_HIDE);
        std::optional<COLORREF> color;
        if (positioned) {
            // Wait for the capture layer to leave the desktop before reading its pixel.
            DwmFlush();
            if (const auto dc=GetDC(nullptr)) {
                const auto pixel=GetPixel(dc,point.x,point.y);
                ReleaseDC(nullptr,dc);
                if (pixel!=CLR_INVALID) color=pixel;
            }
        }
        DestroyWindow(window);
        if (restore && IsWindowVisible(owner) && !IsIconic(owner)) SetForegroundWindow(owner);
        if (reply) reply(std::move(request),color,failed || (sample && !color));
    }

    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM wp,LPARAM lp) {
        if (message==WM_NCCREATE) {
            const auto creation=reinterpret_cast<const CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        }
        auto* self=reinterpret_cast<SettingsScreenColor*>(GetWindowLongPtrW(window,GWLP_USERDATA));
        if (message==WM_NCDESTROY) SetWindowLongPtrW(window,GWLP_USERDATA,0);
        if (!self || !self->armed_ || self->window_!=window) return DefWindowProcW(window,message,wp,lp);
        switch (message) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: return 0;
        case WM_LBUTTONUP: self->finish(true,true); return 0;
        case WM_RBUTTONUP: case WM_CLOSE: self->finish(false,true); return 0;
        case WM_KEYDOWN:
            if (wp==VK_ESCAPE) {self->finish(false,true);return 0;}
            break;
        case WM_ACTIVATE:
            if (LOWORD(wp)==WA_INACTIVE) {self->finish(false,false);return 0;}
            break;
        case WM_DISPLAYCHANGE: case WM_CANCELMODE: self->finish(false,false); return 0;
        }
        return DefWindowProcW(window,message,wp,lp);
    }

    HWND window_{},owner_{};
    bool armed_{};
    std::string request_;
    Reply reply_;
};
}
