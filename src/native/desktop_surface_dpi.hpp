#pragma once
#include <windows.h>
#include "core/object.hpp"
#include <cmath>
#include <optional>

namespace hud {
// Explorer can use a different DPI-awareness context from the controller.
// Create its child directly in that context instead of cross-process SetParent,
// which can reset DPI awareness. Restore our controller context on every exit.
class ScopedDesktopDpiContext {
public:
    explicit ScopedDesktopDpiContext(HWND reference) {
        if (const auto context=GetWindowDpiAwarenessContext(reference))
            previous_=SetThreadDpiAwarenessContext(context);
    }
    ~ScopedDesktopDpiContext() { if (previous_) SetThreadDpiAwarenessContext(previous_); }
    ScopedDesktopDpiContext(const ScopedDesktopDpiContext&)=delete;
    ScopedDesktopDpiContext& operator=(const ScopedDesktopDpiContext&)=delete;
    explicit operator bool() const { return previous_!=nullptr; }
private:
    DPI_AWARENESS_CONTEXT previous_{};
};

inline HWND createDesktopChildWindow(DWORD extendedStyle,LPCWSTR className,LPCWSTR title,
    DWORD style,HWND parent,HINSTANCE instance,void* parameter) {
    if (!IsWindow(parent)) return nullptr;
    ScopedDesktopDpiContext context(parent);
    if (!context) return nullptr;
    return CreateWindowExW(extendedStyle,className,title,(style&~WS_POPUP)|WS_CHILD,
        0,0,1,1,parent,nullptr,instance,parameter);
}

struct DesktopSurfacePlacement {
    POINT origin{}; // Parent client coordinates (or screen for a top-level HWND).
    SIZE size{};    // Raster coordinates before Windows applies DPI virtualization.
    float scaleX{1},scaleY{1}; // Physical scene -> window raster units.
    PixelRect screen{};

    PixelRect local(PixelRect physical) const {
        // Round outward so taskbar exclusions never retain a one-pixel seam.
        return {static_cast<int>(std::floor((double(physical.left)-screen.left)*size.cx/screen.width())),
            static_cast<int>(std::floor((double(physical.top)-screen.top)*size.cy/screen.height())),
            static_cast<int>(std::ceil((double(physical.right)-screen.left)*size.cx/screen.width())),
            static_cast<int>(std::ceil((double(physical.bottom)-screen.top)*size.cy/screen.height()))};
    }
};

inline std::optional<DesktopSurfacePlacement> desktopSurfacePlacement(HWND window,PixelRect screen) {
    if (!IsWindow(window) || screen.width()<=0 || screen.height()<=0) return std::nullopt;
    const auto parent=(GetWindowLongPtrW(window,GWL_STYLE)&WS_CHILD)?GetParent(window):nullptr;
    if ((GetWindowLongPtrW(window,GWL_STYLE)&WS_CHILD) && !IsWindow(parent)) return std::nullopt;
    // App-owned top-level surfaces use our PMv2 physical coordinate space.
    // Their initial HWND is only 1x1: PhysicalToLogicalPointForPerMonitorDPI
    // rejects screen corners outside that current window, even at 100% DPI.
    // No conversion is needed before sizing these PMv2 surfaces.
    if (!parent && GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window))==DPI_AWARENESS_PER_MONITOR_AWARE)
        return DesktopSurfacePlacement{{screen.left,screen.top},{screen.width(),screen.height()},1,1,screen};
    const auto reference=parent?parent:window;
    ScopedDesktopDpiContext context(reference);
    if (!context) return std::nullopt;
    POINT first{screen.left,screen.top},last{screen.right,screen.bottom};
    if (!PhysicalToLogicalPointForPerMonitorDPI(reference,&first) ||
        !PhysicalToLogicalPointForPerMonitorDPI(reference,&last)) return std::nullopt;
    if (parent && (!ScreenToClient(parent,&first) || !ScreenToClient(parent,&last))) return std::nullopt;
    const SIZE size{last.x-first.x,last.y-first.y};
    if (size.cx<=0 || size.cy<=0) return std::nullopt;
    return DesktopSurfacePlacement{first,size,float(size.cx)/screen.width(),float(size.cy)/screen.height(),screen};
}

// Incoming screen coordinates belong to the receiving HWND's DPI context.
// Scene hit testing always uses physical screen pixels, including negative origins.
inline std::optional<POINT> desktopScreenToPhysical(HWND window,POINT point) {
    if (!IsWindow(window)) return std::nullopt;
    // Per-monitor-aware coordinates already are physical, including padded
    // icon cells outside the HWND and captured pointer positions beyond it.
    if (GetAwarenessFromDpiAwarenessContext(GetWindowDpiAwarenessContext(window))!=DPI_AWARENESS_PER_MONITOR_AWARE &&
        !LogicalToPhysicalPointForPerMonitorDPI(window,&point)) return std::nullopt;
    return point;
}
inline std::optional<POINT> desktopClientToPhysical(HWND window,POINT point) {
    ScopedDesktopDpiContext context(window);
    if (!context || !ClientToScreen(window,&point)) return std::nullopt;
    return desktopScreenToPhysical(window,point);
}

// Icon-cell padding may cross the Shell view's client bounds. Clip it before
// conversion; an off-view margin must not invalidate all normal-mode input.
// An empty rectangle is a successful conversion with no visible exclusion.
inline std::optional<RECT> desktopClientRectToPhysical(HWND window,RECT rectangle) {
    ScopedDesktopDpiContext context(window);
    RECT client{},clipped{};
    if (!context || !GetClientRect(window,&client)) return std::nullopt;
    if (!IntersectRect(&clipped,&rectangle,&client)) return RECT{};
    const auto first=desktopClientToPhysical(window,{clipped.left,clipped.top});
    const auto last=desktopClientToPhysical(window,{clipped.right,clipped.bottom});
    if (!first || !last || last->x<=first->x || last->y<=first->y) return std::nullopt;
    return RECT{first->x,first->y,last->x,last->y};
}
}
