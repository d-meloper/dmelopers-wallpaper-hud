#include "selection_overlay.hpp"
#include "native/desktop_surface.hpp"
#include "native/desktop_surface_dpi.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include <algorithm>
#include <memory>
#include <type_traits>
#include <utility>
namespace hud {
namespace {
struct DeleteRegion {
    void operator()(HRGN region) const noexcept { DeleteObject(region); }
};
using RegionOwner=std::unique_ptr<std::remove_pointer_t<HRGN>,DeleteRegion>;
}
void SelectionOverlay::reset() {
    if (dc_ && previous_) SelectObject(dc_,previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_=nullptr; bitmap_=nullptr; previous_=nullptr; pixels_=nullptr;
    std::vector<PixelRect>{}.swap(exclusions_);
    std::vector<PixelRect>{}.swap(positive_);
    std::vector<PixelRect>{}.swap(disabled_);
    std::vector<PixelRect>{}.swap(frontPositive_);
    std::vector<PixelRect>{}.swap(backExclusions_);
    fullScreen_=true; published_=false;
    screen_={}; window_=nullptr; parent_=nullptr; origin_={}; size_={};
}
void SelectionOverlay::hide(HWND window) {
    bool regionReleaseFailed=false;
    if (IsWindow(window)) {
        const bool visibleStyle=(GetWindowLongPtrW(window,GWL_STYLE)&WS_VISIBLE)!=0;
        const bool hadRegion=window_==window || visibleStyle;
        if (visibleStyle) ShowWindow(window,SW_HIDE);
        // SetWindowRgn transfers ownership to the OS. The hidden proxy no
        // longer needs its previous input region; update() installs a new one.
        if (hadRegion) regionReleaseFailed=!SetWindowRgn(window,nullptr,FALSE);
    }
    reset();
    if (regionReleaseFailed && IsWindow(window)) window_=window;
}
bool SelectionOverlay::update(HWND window,PixelRect screen,std::span<const PixelRect> exclusions,
    std::span<const PixelRect> positive,bool fullScreen,std::span<const PixelRect> disabled,
    std::span<const PixelRect> frontPositive,std::span<const PixelRect> backExclusions) {
    if (!IsWindow(window)) { reset(); return false; }
    if (!fullScreen && positive.empty() && frontPositive.empty()) { hide(window); return true; }
    const auto placement=desktopSurfacePlacement(window,screen); if (!placement) return false;
    ScopedDesktopDpiContext context(window); if (!context) return false;
    const bool wasVisible=IsWindowVisible(window)!=FALSE;
    const auto parent=GetParent(window);
    const auto origin=placement->origin; const auto size=placement->size;
    // Compare only inputs read by the region operation. In particular, an
    // unblocked full-screen proxy is unaffected by moving object geometry.
    if (fullScreen) {
        if (disabled.empty()) positive={};
        frontPositive={};
        backExclusions={};
    } else disabled={};
    const bool sameWindow=window_==window && parent_==parent;
    const bool sameSize=size_.cx==size.cx && size_.cy==size.cy;
    const bool samePlacement=published_ && pixels_ && sameWindow && sameSize && screen_==screen &&
        origin_.x==origin.x && origin_.y==origin.y && wasVisible;
    if (samePlacement && fullScreen_==fullScreen && std::ranges::equal(exclusions_,exclusions) &&
        std::ranges::equal(positive_,positive) && std::ranges::equal(disabled_,disabled) &&
        std::ranges::equal(frontPositive_,frontPositive) && std::ranges::equal(backExclusions_,backExclusions)) return true;
    std::vector<PixelRect> holes(exclusions.begin(),exclusions.end());
    std::vector<PixelRect> active(positive.begin(),positive.end());
    std::vector<PixelRect> inactive(disabled.begin(),disabled.end());
    std::vector<PixelRect> front(frontPositive.begin(),frontPositive.end()),backHoles(backExclusions.begin(),backExclusions.end());
    // Explorer-child replacement invalidates the old raster and region. The
    // owner also calls invalidate() on destruction to handle HWND reuse.
    if (!pixels_ || !sameWindow || !sameSize) {
        reset(); dc_=CreateCompatibleDC(nullptr); if (!dc_) return false;
        BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=size.cx; info.bmiHeader.biHeight=-size.cy;
        info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
        bitmap_=CreateDIBSection(dc_,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels_),nullptr,0);
        if (!bitmap_) { reset(); return false; }
        previous_=SelectObject(dc_,bitmap_);
        std::fill_n(pixels_,std::size_t(size.cx)*size.cy,0x01000000u);
    }
    std::vector<PixelRect> localActive;
    if (!fullScreen || !inactive.empty()) {
        localActive.reserve(active.size());
        for (const auto& rectangle:active) {
            auto local=placement->local(rectangle);
            local.left=std::clamp(local.left,0,static_cast<int>(size.cx));
            local.top=std::clamp(local.top,0,static_cast<int>(size.cy));
            local.right=std::clamp(local.right,0,static_cast<int>(size.cx));
            local.bottom=std::clamp(local.bottom,0,static_cast<int>(size.cy));
            if (local.width()>0 && local.height()>0) localActive.push_back(local);
        }
        if (!fullScreen && localActive.empty() && front.empty()) { hide(window); return true; }
    }
    RegionOwner region(fullScreen?CreateRectRgn(0,0,size.cx,size.cy):ImageRegions::create(localActive));
    if (!region) return false;
    if (!fullScreen) {
        // Icons cut only the back Desktop band. Front input is unioned after
        // those cuts; global appbar/controller/application holes still win.
        for (const auto& hole:backHoles) {
            const auto local=placement->local(hole);
            const RegionOwner part(CreateRectRgn(local.left,local.top,local.right,local.bottom));
            if (!part || CombineRgn(region.get(),region.get(),part.get(),RGN_DIFF)==ERROR) return false;
        }
        if (!front.empty()) {
            std::vector<PixelRect> localFront; localFront.reserve(front.size());
            for (const auto& rectangle:front) {
                auto r=placement->local(rectangle);
                r.left=std::clamp(r.left,0,static_cast<int>(size.cx)); r.right=std::clamp(r.right,0,static_cast<int>(size.cx));
                r.top=std::clamp(r.top,0,static_cast<int>(size.cy)); r.bottom=std::clamp(r.bottom,0,static_cast<int>(size.cy));
                if (r.width()>0 && r.height()>0) localFront.push_back(r);
            }
            const RegionOwner part(ImageRegions::create(localFront));
            if (!part || CombineRgn(region.get(),region.get(),part.get(),RGN_OR)==ERROR) return false;
        }
    }
    if (fullScreen && !inactive.empty()) {
        std::vector<PixelRect> localInactive; localInactive.reserve(inactive.size());
        for (const auto& rectangle:inactive) localInactive.push_back(placement->local(rectangle));
        const RegionOwner passThrough(ImageRegions::create(localInactive));
        const RegionOwner enabled(ImageRegions::create(localActive));
        if (!passThrough || !enabled || CombineRgn(passThrough.get(),passThrough.get(),enabled.get(),RGN_DIFF)==ERROR ||
            CombineRgn(region.get(),region.get(),passThrough.get(),RGN_DIFF)==ERROR) return false;
    }
    for (const auto& hole:holes) {
        const auto local=placement->local(hole);
        const RegionOwner part(CreateRectRgn(local.left,local.top,local.right,local.bottom));
        if (!part || CombineRgn(region.get(),region.get(),part.get(),RGN_DIFF)==ERROR) return false;
    }
    // After region transfer the window can have newer state than the cached
    // key even if positioning or the layered raster update fails.
    published_=false;
    if (!SetWindowRgn(window,region.get(),FALSE)) return false;
    region.release(); // The window owns the region after successful registration.
    window_=window;
    // The proxy bitmap has uniform alpha. Changing only the hit region
    // keeps its published pixels and placement valid.
    if (!samePlacement) {
        POINT source{}; auto rasterSize=size;
        if (!SetWindowPos(window,nullptr,origin.x,origin.y,size.cx,size.cy,SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOCOPYBITS)) return false;
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        // SetWindowPos uses parent client coordinates. ULW's destination uses screen
        // coordinates even for children, so leave it null after explicitly placing.
        if (!UpdateLayeredWindow(window,nullptr,nullptr,&rasterSize,dc_,&source,0,&blend,ULW_ALPHA)) return false;
        const bool child=(GetWindowLongPtrW(window,GWL_STYLE)&WS_CHILD)!=0;
        if (!SetWindowPos(window,child?HWND_BOTTOM:nullptr,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|(child?0:SWP_NOZORDER)|SWP_SHOWWINDOW)) return false;
        // Shell/foreground events handle later restacking. GIF alpha-mask updates
        // change the region without walking every top-level window on each frame.
        if (!wasVisible && !GetWindow(window,GW_OWNER) && !positionDesktopSurface(window)) return false;
    }
    exclusions_=std::move(holes); positive_=std::move(active); disabled_=std::move(inactive);
    fullScreen_=fullScreen;
    frontPositive_=std::move(front); backExclusions_=std::move(backHoles);
    screen_=screen; parent_=parent; origin_=origin; size_=size;
    published_=true;
    return true;
}
}
