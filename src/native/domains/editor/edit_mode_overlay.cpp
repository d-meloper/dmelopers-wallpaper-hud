#include "edit_mode_overlay.hpp"
#include "native/desktop_surface.hpp"
#include "native/desktop_surface_dpi.hpp"
#include "native/logging_system.hpp"
#include "native/domains/rendering/rectangle.hpp"
#include "native/domains/animation/animation_system.hpp"
#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>
#include <shellapi.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace hud {
constexpr wchar_t overlayClass[]=L"DMeloper.WallpaperHUD.EditModeOverlay";
constexpr UINT overlayAnimationMessage=WM_APP+1;
constexpr UINT taskbarChangedMessage=WM_APP+2;
constexpr unsigned hologramPart=67;
constexpr std::uint32_t hologramColor=0x238be9;
constexpr float hologramOpacity=0.20f;
constexpr int bannerWidth=279,bannerHeight=87;
constexpr int bannerInset=16,bannerHeaderHeight=46,bannerButtonHeight=32,bannerButtonTop=46;
struct EditModeTaskbarWatcher {
    HWND target{},taskbar{};
    std::array<HWINEVENTHOOK,2> hooks{};
    bool pending{};
    inline static thread_local std::unordered_map<HWINEVENTHOOK,EditModeTaskbarWatcher*> watchers;

    EditModeTaskbarWatcher(HWND window,HWND bar):target(window),taskbar(bar) {
        DWORD process{};
        if (!taskbar || !GetWindowThreadProcessId(taskbar,&process) || !process) return;
        auto& registered=watchers;
        // Listen only to Explorer, then filter to the taskbar's own window.
        hooks[0]=SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE,EVENT_OBJECT_LOCATIONCHANGE,nullptr,
            eventProc,process,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
        hooks[1]=SetWinEventHook(EVENT_OBJECT_SHOW,EVENT_OBJECT_HIDE,nullptr,
            eventProc,process,0,WINEVENT_OUTOFCONTEXT|WINEVENT_SKIPOWNPROCESS);
        try {
            for (const auto hook:hooks) if (hook) registered.emplace(hook,this);
        } catch (...) {
            for (const auto hook:hooks) if (hook) { registered.erase(hook); UnhookWinEvent(hook); }
            throw;
        }
    }
    ~EditModeTaskbarWatcher() {
        for (const auto hook:hooks) if (hook) { watchers.erase(hook); UnhookWinEvent(hook); }
        if (watchers.empty()) decltype(watchers){}.swap(watchers);
    }
    static void CALLBACK eventProc(HWINEVENTHOOK hook,DWORD,HWND window,LONG object,LONG child,DWORD,DWORD) {
        const auto found=watchers.find(hook);
        if (found==watchers.end()) return;
        auto& self=*found->second;
        if (window!=self.taskbar || object!=OBJID_WINDOW || child!=CHILDID_SELF || self.pending) return;
        // Coalesce movement bursts and leave rendering out of the callback.
        self.pending=PostMessageW(self.target,taskbarChangedMessage,0,0)!=FALSE;
    }
};
struct EditModeFrame {
    MonitorViewport monitor;
    PixelRect workArea;
    std::array<std::shared_ptr<const DecodedImage>,8> images;
    std::array<PixelRect,8> rectangles;
    std::unique_ptr<EditModeTaskbarWatcher> taskbarWatcher;
};
static PixelRect visibleWorkArea(const MonitorViewport& screen,HWND taskbar,UINT edge) {
    const RECT bounds{screen.pixels.left,screen.pixels.top,screen.pixels.right,screen.pixels.bottom};
    const auto monitor=MonitorFromRect(&bounds,MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    auto area=screen.workArea.width()>0 && screen.workArea.height()>0?screen.workArea:screen.pixels;
    if (GetMonitorInfoW(monitor,&monitorInfo))
        area={monitorInfo.rcWork.left,monitorInfo.rcWork.top,monitorInfo.rcWork.right,monitorInfo.rcWork.bottom};
    if (!taskbar) return area;
    // An auto-hidden bar does not reserve its shown height in rcWork. Restore
    // even its reveal strip, then exclude only the portion actually on screen.
    switch (edge) {
    case ABE_LEFT: area.left=bounds.left; break;
    case ABE_TOP: area.top=bounds.top; break;
    case ABE_RIGHT: area.right=bounds.right; break;
    case ABE_BOTTOM: area.bottom=bounds.bottom; break;
    default: return area;
    }
    RECT taskbarBounds{},visible{};
    if (!IsWindowVisible(taskbar) || !GetWindowRect(taskbar,&taskbarBounds) ||
        !IntersectRect(&visible,&bounds,&taskbarBounds)) return area;
    const int revealStrip=std::max(2,static_cast<int>(std::lround(2*screen.dpi/96.0)));
    const auto thickness=(edge==ABE_LEFT || edge==ABE_RIGHT)?
        visible.right-visible.left:visible.bottom-visible.top;
    if (thickness<=revealStrip) return area;
    switch (edge) {
    case ABE_LEFT: area.left=std::max(area.left,static_cast<int>(visible.right)); break;
    case ABE_TOP: area.top=std::max(area.top,static_cast<int>(visible.bottom)); break;
    case ABE_RIGHT: area.right=std::min(area.right,static_cast<int>(visible.left)); break;
    case ABE_BOTTOM: area.bottom=std::min(area.bottom,static_cast<int>(visible.top)); break;
    }
    return area.width()>0 && area.height()>0?area:screen.pixels;
}
struct EditModeSurface {
    HDC dc{}; HBITMAP bitmap{}; HGDIOBJ previous{}; std::uint32_t* pixels{};
    SIZE raster{};
    ~EditModeSurface() {
        if (dc && previous) SelectObject(dc,previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
    bool create(int width,int height) {
        raster={width,height};
        dc=CreateCompatibleDC(nullptr); if (!dc) return false;
        BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=width; info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32; info.bmiHeader.biCompression=BI_RGB;
        bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,reinterpret_cast<void**>(&pixels),nullptr,0);
        if (!bitmap) return false;
        previous=SelectObject(dc,bitmap); std::fill_n(pixels,std::size_t(width)*height,0u); return true;
    }
};
static std::shared_ptr<const DecodedImage> overlayImage(const EditModeSurface& surface,
    int left,int top,int width,int height) {
    if (width<=0 || height<=0 || left<0 || top<0 || left+width>surface.raster.cx || top+height>surface.raster.cy)
        return {};
    auto image=std::make_shared<DecodedImage>();
    image->width=width; image->height=height; image->stride=width*4;
    AtlasPage page{static_cast<unsigned>(width),static_cast<unsigned>(height),static_cast<unsigned>(width*4),{}};
    page.pixels.resize(std::size_t(width)*height*4);
    for (int y=0;y<height;++y)
        std::memcpy(page.pixels.data()+std::size_t(y)*width*4,
            surface.pixels+std::size_t(top+y)*surface.raster.cx+left,std::size_t(width)*4);
    image->atlas.push_back(std::move(page));
    image->frames.push_back({0,0,0,0});
    return image;
}
namespace {
using Microsoft::WRL::ComPtr;

struct BannerTypography {
    ComPtr<IDWriteFactory> write;
    ComPtr<IDWriteTextLayout> title,exit;

    bool initialize() {
        if (!write && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,__uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(write.GetAddressOf())))) return false;
        if (!title && !makeLayout(L"Wallpaper HUD 편집 모드",16,DWRITE_FONT_WEIGHT_SEMI_BOLD,bannerHeaderHeight,title))
            return false;
        return exit || makeLayout(L"편집 모드 종료",14,DWRITE_FONT_WEIGHT_NORMAL,bannerButtonHeight,exit);
    }

    bool makeLayout(std::wstring_view text,float size,DWRITE_FONT_WEIGHT weight,float height,
        ComPtr<IDWriteTextLayout>& destination) {
        ComPtr<IDWriteTextFormat> format;
        // The WebView's Windows family is Segoe UI. Use the Korean locale
        // for the system's DirectWrite fallback on the same mixed-script labels.
        if (FAILED(write->CreateTextFormat(L"Segoe UI",nullptr,weight,DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,size,L"ko-KR",format.GetAddressOf()))) return false;
        if (FAILED(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP)) ||
            FAILED(format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER)) ||
            FAILED(format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER))) return false;
        return SUCCEEDED(write->CreateTextLayout(text.data(),static_cast<UINT32>(text.size()),format.Get(),
            bannerWidth-2.0f*bannerInset,height,destination.GetAddressOf()));
    }
};

bool paintBanner(const EditModeSurface& surface,bool dark,bool interactive,bool hovered,bool pressed) {
    thread_local BannerTypography type;
    thread_local ComPtr<ID2D1Factory> draw;
    if (!type.initialize() ||
        (!draw && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,draw.GetAddressOf())))) return false;
    const auto properties=D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1DCRenderTarget> target;
    if (FAILED(draw->CreateDCRenderTarget(&properties,target.GetAddressOf()))) return false;
    const RECT backing{0,0,surface.raster.cx,surface.raster.cy};
    if (FAILED(target->BindDC(surface.dc,&backing))) return false;
    target->SetDpi(96.0f*surface.raster.cx/bannerWidth,96.0f*surface.raster.cy/bannerHeight);
    target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    ComPtr<ID2D1SolidColorBrush> brush;
    using D2D1::ColorF;
    // Match the ObjectEditor toolbar, preference panel and history action roles
    // from preferences.css, config/theme.ts and ObjectEditorApp.vue.
    const ColorF panel(dark?0x202020u:0xf1f3f9u);
    const ColorF divider(dark?0x303030u:0xe5e6e9u);
    const ColorF label(dark?0xffffffu:0x000000u,dark?0.85f:1.0f);
    const auto muted=dark?ColorF(0xffffffu,0.45f):ColorF(0x575b64u);
    const ColorF border(dark?0x3b3b3bu:0xe5e6e9u);
    const ColorF fill=dark?ColorF(0xffffffu,hovered?0.18f:0.12f):
        ColorF(hovered?0xd0d2d7u:0xe5e6e9u);
    const ColorF actionBorder=pressed?(dark?ColorF(0xffffffu,0.65f):ColorF(0x3e3f3fu)):
        hovered?muted:(dark?ColorF(0xffffffu,0.25f):ColorF(0x757984u));
    if (FAILED(target->CreateSolidColorBrush(panel,brush.GetAddressOf()))) return false;

    target->BeginDraw();
    target->Clear(ColorF(0,0,0,0));
    const auto shape=D2D1::RoundedRect(D2D1::RectF(0.5f,0.5f,bannerWidth-0.5f,bannerHeight-0.5f),8,8);
    target->FillRoundedRectangle(shape,brush.Get());
    brush->SetColor(divider);
    target->DrawRoundedRectangle(shape,brush.Get());
    brush->SetColor(label);
    target->DrawTextLayout({bannerInset,0},type.title.Get(),brush.Get());

    const auto button=D2D1::RoundedRect(D2D1::RectF(bannerInset+0.5f,bannerButtonTop+0.5f,
        bannerWidth-bannerInset-0.5f,bannerButtonTop+bannerButtonHeight-0.5f),6,6);
    if (interactive) {
        brush->SetColor(fill);
        target->FillRoundedRectangle(button,brush.Get());
    }
    brush->SetColor(interactive?actionBorder:border);
    target->DrawRoundedRectangle(button,brush.Get());
    if (interactive && pressed) {
        brush->SetColor(dark?ColorF(0xffffffu,0.12f):ColorF(0x000000u,0.06f));
        target->DrawLine({bannerInset+6,bannerButtonTop+1.5f},
            {bannerWidth-bannerInset-6,bannerButtonTop+1.5f},brush.Get());
    }
    brush->SetColor(interactive?label:muted);
    target->DrawTextLayout({bannerInset,bannerButtonTop},type.exit.Get(),brush.Get());
    if (FAILED(target->EndDraw())) return false;
    GdiFlush();
    return true;
}
}
EditModeOverlay::EditModeOverlay(std::function<void(bool refreshAppbars)> refreshSelection)
    : refreshSelection_(std::move(refreshSelection)) {}
EditModeOverlay::~EditModeOverlay() { hide(); }
void EditModeOverlay::restoreEditBannerPosition(BannerPosition position) {
    editBannerPosition_=std::move(position);
    invalidateWorkArea();
}
bool EditModeOverlay::createWindows() {
    static const UINT taskbarCreatedMessage=RegisterWindowMessageW(L"TaskbarCreated");
    taskbarCreatedMessage_=taskbarCreatedMessage;
    const auto instance=GetModuleHandleW(nullptr);
    WNDCLASSEXW type{sizeof(type)}; type.hInstance=instance;
    type.lpfnWndProc=windowProc; type.lpszClassName=overlayClass; type.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    if (!RegisterClassExW(&type) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return false;
    constexpr DWORD style=WS_EX_LAYERED|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE;
    banner_=createDesktopChildWindow(style,overlayClass,L"Wallpaper HUD 편집 모드",
        WS_CHILD,desktopParent_.frontWindow,instance,this);
    if (banner_) {
        try {
            transitionClock_=std::make_unique<PlaybackDriver>();
            transitionClock_->bind(banner_,overlayAnimationMessage);
            return true;
        } catch (...) { return false; }
    }
    return false;
}
bool EditModeOverlay::raiseAboveDesktopSiblings() {
    if (!IsWindow(banner_) || GetParent(banner_)!=desktopParent_.frontWindow)
        return false;
    if (GetTopWindow(desktopParent_.frontWindow)==banner_)
        return true;
    // The layered child contains only nearly transparent hit-test pixels. The
    // skin compositor draws the banner; this proxy handles desktop-only input.
    return SetWindowPos(banner_,HWND_TOP,0,0,0,0,
        SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOCOPYBITS)!=FALSE;
}
void EditModeOverlay::update(HWND owner,UINT eventMessage,const Screen& screen,
    const DesktopSurfaceParent& desktopParent,bool visible,bool interactive,unsigned fps,bool dark) {
    owner_=owner; eventMessage_=eventMessage;
    if (!desktopSurfaceParentAlive(desktopParent)) { reportFailure("desktop_parent"); hide(); return; }
    if (banner_ && GetParent(banner_)!=desktopParent.frontWindow) hide();
    desktopParent_=desktopParent;
    if (!visible) {
        if (showing_) {
            for (auto& frame:frames_) frame.taskbarWatcher.reset();
            // Editing and input end immediately; only the decoration fades out.
            showing_=false; interactive_=false;
            cancelButtonInput();
            if (banner_) SetWindowLongPtrW(banner_,GWL_EXSTYLE,GetWindowLongPtrW(banner_,GWL_EXSTYLE)|WS_EX_TRANSPARENT);
            beginTransition(false,fps);
        } else if (transitioning_ && transitionClock_) transitionClock_->configure(fps,true);
        return;
    }
    const bool entering=!showing_; showing_=true;
    const bool interactionChanged=interactive_!=interactive;
    const bool themeChanged=dark_!=dark;
    dark_=dark;
    interactive_=interactive;
    if (interactionChanged && !interactive_) cancelButtonInput();
    const bool created=!banner_;
    if (created && !createWindows()) { reportFailure("create_windows",GetLastError()); hide(); return; }
    // The desktop parent and the appbar geometry are shared with the scene.
    // Only topology or work-area notifications regenerate the retained edges.
    const bool refreshWorkArea=created || entering || workAreaDirty_ || frameLayout_!=screen;
    if (refreshWorkArea && !refreshFrames(screen)) { reportFailure("draw_frame",GetLastError()); hide(); return; }
    if (!hologramImage_) hologramImage_=rectanglePixel(hologramColor);
    const auto preferred=std::find_if(frames_.begin(),frames_.end(),[&](const auto& frame) {
        return editBannerPosition_ && frame.monitor.id==editBannerPosition_->monitorId;
    });
    const auto primary=std::find_if(frames_.begin(),frames_.end(),[](const auto& frame) { return frame.monitor.primary; });
    const auto& fallback=primary!=frames_.end()?*primary:frames_.front();
    const bool changed=setBannerMonitor(preferred!=frames_.end()?*preferred:fallback);
    auto style=GetWindowLongPtrW(banner_,GWL_EXSTYLE);
    const auto inputStyle=interactive_?style&~LONG_PTR(WS_EX_TRANSPARENT):style|WS_EX_TRANSPARENT;
    if (style!=inputStyle) SetWindowLongPtrW(banner_,GWL_EXSTYLE,inputStyle);
    if ((created || changed || refreshWorkArea || interactionChanged || themeChanged) && !drawBanner()) { reportFailure("draw_banner",GetLastError()); hide(); return; }
    if (entering) beginTransition(true,fps);
    else {
        transitionClock_->configure(fps,transitioning_);
        if (((created || changed || refreshWorkArea) && !present()) ||
            !raiseAboveDesktopSiblings()) hide();
    }
}
void EditModeOverlay::reportFailure(const char* stage,DWORD error) {
    if (failureReported_) return;
    failureReported_=true;
    HUD_LOG_EVENT(LogLevel::Error,"edit_overlay","display_failed",{{"stage",stage},{"win32",error}});
}
void EditModeOverlay::restack() {
    if (!desktopSurfaceParentAlive(desktopParent_)) return;
    if (IsWindowVisible(banner_)) positionDesktopSurface(banner_,&desktopParent_);
    if (IsWindowVisible(banner_) && !raiseAboveDesktopSiblings()) hideAndRefresh();
}
void EditModeOverlay::hide() {
    const auto banner=std::exchange(banner_,nullptr);
    frames_.clear();
    transitionClock_.reset();
    transitioning_=showing_=moving_=false; visibility_=0;
    interactive_=false;
    exitButtonState_=ExitButtonState::Idle;
    bannerMoved_=false; dragAnchor_.reset();
    if (banner && GetCapture()==banner) ReleaseCapture();
    if (banner) DestroyWindow(banner);
    screen_={};
    inputSurface_.reset();
    hologramImage_.reset();
    bannerImage_.reset();
}
void EditModeOverlay::hideAndRefresh() {
    hide();
    // The scene's composition host and input exclusions outlive the banner HWND.
    if (owner_) refreshSelection_(false);
}
bool EditModeOverlay::refreshFrames(const Screen& layout) {
    std::vector<EditModeFrame> next;
    const auto add=[&](const MonitorViewport& monitor) {
        UINT edge{};
        const auto& bounds=monitor.pixels;
        const auto taskbar=autoHideDesktopAppbar({bounds.left,bounds.top,bounds.right,bounds.bottom},&edge);
        const auto area=visibleWorkArea(monitor,taskbar,edge);
        const auto found=std::find_if(frames_.begin(),frames_.end(),[&](const auto& frame) { return frame.monitor.id==monitor.id; });
        EditModeFrame frame;
        if (found!=frames_.end()) frame=std::move(*found);
        const bool redraw=!frame.images[0] || frame.workArea!=area || frame.monitor.dpi!=monitor.dpi;
        frame.monitor=monitor; frame.workArea=area;
        if (redraw && !drawFrame(frame)) return false;
        if (frame.taskbarWatcher && frame.taskbarWatcher->taskbar!=taskbar) frame.taskbarWatcher.reset();
        if (taskbar && !frame.taskbarWatcher)
            frame.taskbarWatcher=std::make_unique<EditModeTaskbarWatcher>(banner_,taskbar);
        next.push_back(std::move(frame));
        return true;
    };
    if (!layout.monitors.empty()) {
        next.reserve(layout.monitors.size());
        for (const auto& monitor:layout.monitors) if (!add(monitor)) return false;
    } else if (!add({{},layout.pixels,layout.pixels,layout.dpi,layout.layoutScale,true})) return false;
    frames_=std::move(next);
    frameLayout_=layout;
    workAreaDirty_=false;
    return true;
}
bool EditModeOverlay::setBannerMonitor(const EditModeFrame& frame) {
    const bool changed=bannerMonitorId_!=frame.monitor.id || screen_!=frame.workArea || dpi_!=frame.monitor.dpi;
    bannerMonitorId_=frame.monitor.id; monitorBounds_=frame.monitor.pixels;
    screen_=frame.workArea; dpi_=frame.monitor.dpi;
    return changed;
}
const EditModeFrame* EditModeOverlay::frameAt(POINT point) const {
    const auto frame=std::find_if(frames_.begin(),frames_.end(),[&](const auto& candidate) {
        const auto& bounds=candidate.monitor.pixels;
        return point.x>=bounds.left && point.x<bounds.right && point.y>=bounds.top && point.y<bounds.bottom;
    });
    return frame==frames_.end()?nullptr:&*frame;
}
bool EditModeOverlay::drawFrame(EditModeFrame& frame) {
    const auto& area=frame.workArea;
    const auto placement=desktopSurfacePlacement(banner_,area);
    if (!placement) return false;
    const int width=placement->size.cx,height=placement->size.cy;
    constexpr double edgeScale=1.5;
    const double scale=std::min(placement->scaleX,placement->scaleY);
    const auto framePx=[&](int dip) { return std::lround(dip*frame.monitor.dpi/96.0); };
    const int glow=std::max(4,static_cast<int>(std::lround(framePx(20)*edgeScale*scale)));
    const int edge=std::max(1,static_cast<int>(std::lround(framePx(2)*edgeScale*scale)));
    const auto colour=[&](int x,int y) -> std::uint32_t {
        const int distance=std::min({x,y,width-1-x,height-1-y});
        if (distance>=glow) return 0;
        const double strength=1.0-double(distance)/glow;
        const unsigned alpha=static_cast<unsigned>(std::min(255.0,
            (distance<edge?225.0:150.0)*edgeScale*strength*strength));
        const unsigned red=110+unsigned(35.0*x/std::max(1,width-1));
        const unsigned green=145+unsigned(65.0*y/std::max(1,height-1));
        return (alpha<<24)|((red*alpha/255)<<16)|((green*alpha/255)<<8)|alpha;
    };
    const int gx=std::min(glow,width/2),gy=std::min(glow,height/2);
    const int physicalX=std::min(area.width()/2,std::max(1,static_cast<int>(std::lround(gx/placement->scaleX))));
    const int physicalY=std::min(area.height()/2,std::max(1,static_cast<int>(std::lround(gy/placement->scaleY))));
    const auto l=area.left,t=area.top,r=area.right,b=area.bottom;
    frame.rectangles={PixelRect{l+physicalX,t,r-physicalX,t+physicalY},
        PixelRect{l+physicalX,b-physicalY,r-physicalX,b},
        PixelRect{l,t+physicalY,l+physicalX,b-physicalY},
        PixelRect{r-physicalX,t+physicalY,r,b-physicalY},
        PixelRect{l,t,l+physicalX,t+physicalY},
        PixelRect{r-physicalX,t,r,t+physicalY},
        PixelRect{l,b-physicalY,l+physicalX,b},
        PixelRect{r-physicalX,b-physicalY,r,b}};
    // Produce only the eight retained strips and corners, without a full-screen DIB.
    const auto slice=[&](int left,int top,int w,int h) -> std::shared_ptr<const DecodedImage> {
        if (w<=0 || h<=0) return {};
        auto image=std::make_shared<DecodedImage>();
        image->width=w; image->height=h; image->stride=w*4;
        AtlasPage page{static_cast<unsigned>(w),static_cast<unsigned>(h),static_cast<unsigned>(w*4),{}};
        page.pixels.resize(std::size_t(w)*h*4);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const auto pixel=colour(left+x,top+y);
            std::memcpy(page.pixels.data()+(std::size_t(y)*w+x)*4,&pixel,sizeof(pixel));
        }
        image->atlas.push_back(std::move(page));
        image->frames.push_back({0,0,0,0});
        return image;
    };
    frame.images={slice(width/2,0,1,gy),slice(width/2,height-gy,1,gy),
        slice(0,height/2,gx,1),slice(width-gx,height/2,gx,1),
        slice(0,0,gx,gy),slice(width-gx,0,gx,gy),slice(0,height-gy,gx,gy),slice(width-gx,height-gy,gx,gy)};
    // The edge is drawn in the same DirectComposition host as the scene.
    return true;
}
bool EditModeOverlay::drawBanner() {
    const auto origin=bannerOrigin();
    const auto placement=desktopSurfacePlacement(banner_,
        {origin.x,origin.y,origin.x+px(bannerWidth),origin.y+px(bannerHeight)});
    if (!placement) return false;
    const int width=placement->size.cx,height=placement->size.cy;
    auto prepared=std::make_unique<EditModeSurface>();
    auto& surface=*prepared;
    if (!surface.create(width,height)) return false;
    if (!paintBanner(surface,dark_,interactive_,exitButtonState_!=ExitButtonState::Idle,
        exitButtonState_==ExitButtonState::Pressed)) return false;
    const int inset=MulDiv(bannerInset,width,bannerWidth);
    button_={inset,MulDiv(bannerButtonTop,height,bannerHeight),width-inset,
        MulDiv(bannerButtonTop+bannerButtonHeight,height,bannerHeight)};
    bannerImage_=overlayImage(surface,0,0,width,height);
    // A fully transparent layered child passes every mouse event through.
    // Alpha 1 is visually negligible but gives User32 a hit-testable surface.
    std::fill_n(surface.pixels,std::size_t(width)*height,0x01000000u);
    inputSurface_=std::move(prepared);
    const bool displayed=present();
    if (displayed && owner_) refreshSelection_(false);
    return displayed;
}
EditModeOverlay::RenderItems EditModeOverlay::renderItems() const {
    RenderItems result;
    if (!showing_ && !transitioning_) return result;
    const auto opacity=static_cast<float>(std::clamp(visibility_,0.0,1.0));
    if (opacity<=0 || dpi_<=0) return result;
    result.background.reserve(frames_.size());
    result.decorations.reserve(frames_.size()*8+1);
    const auto factor=frameLayout_.renderFactor();
    const auto append=[&](std::uint64_t id,const std::shared_ptr<const DecodedImage>& image,PixelRect bounds,bool background=false) {
        if (!image || bounds.width()<=0 || bounds.height()<=0) return;
        RenderItem item{id,image,Geometry{bounds,0,0,bounds.width()/factor,bounds.height()/factor}};
        if (background) {
            item.part=hologramPart;
            item.loadOrder=std::numeric_limits<std::int64_t>::min();
            item.opacity=opacity*hologramOpacity;
            result.background.push_back(std::move(item));
        } else {
            item.loadOrder=std::numeric_limits<std::int64_t>::max();
            item.opacity=opacity;
            result.decorations.push_back(std::move(item));
        }
    };
    std::uint64_t frameId=UINT64_MAX-100000;
    for (const auto& frame:frames_) {
        append(frameId,hologramImage_,frame.workArea,true);
        for (std::size_t i=0;i<frame.images.size();++i)
            append(frameId--,frame.images[i],frame.rectangles[i]);
    }
    append(UINT64_MAX-99999,bannerImage_,bannerBounds());
    return result;
}
std::optional<PixelRect> EditModeOverlay::inputBounds() const {
    if (!acceptsInput() || !IsWindowVisible(banner_)) return std::nullopt;
    return bannerBounds();
}
POINT EditModeOverlay::bannerOrigin() const {
    const int width=px(bannerWidth),height=px(bannerHeight);
    double x=screen_.left+(screen_.width()-width)/2,y=screen_.top+px(18);
    if (editBannerPosition_ && editBannerPosition_->monitorId==bannerMonitorId_) {
        x=monitorBounds_.left+editBannerPosition_->offset.x*dpi_/96.0;
        y=monitorBounds_.top+editBannerPosition_->offset.y*dpi_/96.0;
    }
    // Keep the saved position in DIP; clamp only its displayed placement so a
    // temporary taskbar or resolution change does not overwrite the preference.
    return {static_cast<LONG>(std::lround(std::clamp(x,double(screen_.left),double(std::max(screen_.left,screen_.right-width))))),
        static_cast<LONG>(std::lround(std::clamp(y,double(screen_.top),double(std::max(screen_.top,screen_.bottom-height)))))};
}
PixelRect EditModeOverlay::bannerBounds() const {
    auto origin=bannerOrigin();
    origin.y=std::max<LONG>(screen_.top,origin.y-static_cast<int>(std::lround(px(14)*(1.0-visibility_))));
    return {origin.x,origin.y,origin.x+px(bannerWidth),origin.y+px(bannerHeight)};
}
void EditModeOverlay::rememberBannerPosition(POINT origin) {
    const Point offset{(origin.x-monitorBounds_.left)*96.0/dpi_,(origin.y-monitorBounds_.top)*96.0/dpi_};
    editBannerPosition_=BannerPosition{bannerMonitorId_,offset};
}
bool EditModeOverlay::present() {
    if (!inputSurface_) { reportFailure("banner_input_surface"); return false; }
    const auto placement=desktopSurfacePlacement(banner_,bannerBounds());
    if (!placement) { reportFailure("banner_placement"); return false; }
    ScopedDesktopDpiContext context(banner_);
    if (!context) { reportFailure("banner_dpi_context",GetLastError()); return false; }
    if (!SetWindowPos(banner_,nullptr,placement->origin.x,placement->origin.y,
        placement->size.cx,placement->size.cy,
        SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOCOPYBITS|SWP_SHOWWINDOW)) {
        reportFailure("banner_position",GetLastError()); return false;
    }
    POINT source{}; BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
    auto raster=inputSurface_->raster;
    if (!UpdateLayeredWindow(banner_,nullptr,nullptr,&raster,inputSurface_->dc,&source,0,&blend,ULW_ALPHA)) {
        reportFailure("banner_input_present",GetLastError()); return false;
    }
    if (!positionDesktopSurface(banner_,&desktopParent_)) {
        reportFailure("desktop_order",GetLastError()); return false;
    }
    if (!raiseAboveDesktopSiblings()) { reportFailure("desktop_overlay_order",GetLastError()); return false; }
    failureReported_=false;
    return true;
}
bool EditModeOverlay::sampleTransition(std::chrono::steady_clock::time_point now) {
    if (!transitioning_) return true;
    const auto elapsed=std::chrono::duration<double,std::milli>(now-transitionStart_).count();
    const auto progress=AnimationSystem::progress(elapsed,transitionDurationMs_);
    // Smoothstep has no abrupt start/stop; reversals retain the current value.
    visibility_=AnimationSystem::interpolate(transitionFrom_,transitionTo_,
        AnimationSystem::smoothstep(progress));
    return progress>=1.0;
}
void EditModeOverlay::beginTransition(bool visible,unsigned fps) {
    if (!banner_) { hide(); return; }
    const auto now=std::chrono::steady_clock::now();
    sampleTransition(now);
    transitionFrom_=visibility_; transitionTo_=visible?1.0:0.0;
    transitionDurationMs_=std::max(60.0,(visible?260.0:180.0)*std::abs(transitionTo_-transitionFrom_));
    transitionStart_=now; transitioning_=true;
    if (!transitionClock_) { hide(); return; }
    transitionClock_->configure(fps,true);
    if (!present()) hide();
}
void EditModeOverlay::animationTick(WPARAM generation) {
    if (!transitionClock_ || !transitionClock_->ready(generation)) return;
    transitionClock_->scheduleNext();
    const bool complete=sampleTransition(std::chrono::steady_clock::now());
    if (!present()) { hideAndRefresh(); return; }
    if (complete) {
        transitioning_=false; transitionClock_->configure(transitionClock_->fps(),false);
        if (showing_) {
            const auto rectangle=[](HWND window) {
                RECT r{};
                if (!GetWindowRect(window,&r)) return nlohmann::json::array();
                return nlohmann::json::array({r.left,r.top,r.right,r.bottom});
            };
            const auto items=renderItems();
            HUD_LOG_EVENT(LogLevel::Info,"edit_overlay","display_ready",
                {{"bannerVisible",IsWindowVisible(banner_)!=FALSE},
                 {"bannerTop",GetTopWindow(desktopParent_.frontWindow)==banner_},
                 {"compositedImages",items.background.size()+items.decorations.size()},
                 {"bannerRect",rectangle(banner_)},
                 {"parentRect",rectangle(desktopParent_.frontWindow)},
                 {"workArea",{screen_.left,screen_.top,screen_.right,screen_.bottom}}});
        }
        if (!showing_) hide();
    }
    if (owner_) refreshSelection_(false);
}
void EditModeOverlay::setExitButtonState(ExitButtonState state) {
    if (state==exitButtonState_) return;
    exitButtonState_=state;
    drawBanner();
}
void EditModeOverlay::cancelButtonInput() {
    exitButtonState_=ExitButtonState::Idle;
    if (banner_ && GetCapture()==banner_) ReleaseCapture();
}
void EditModeOverlay::postEvent(Event event) const {
    if (owner_) PostMessageW(owner_,eventMessage_,static_cast<WPARAM>(event),0);
}
void EditModeOverlay::requestExit() {
    if (acceptsInput()) postEvent(Event::ExitRequested);
}
void EditModeOverlay::taskbarChanged() {
    if (!showing_) return;
    for (auto& frame:frames_) if (frame.taskbarWatcher) frame.taskbarWatcher->pending=false;
    invalidateWorkArea();
    // Refresh every input surface as well as the decoration. Moving an
    // auto-hidden bar must not leave the old marquee/renderer region over it.
    refreshSelection_(true);
}
LRESULT CALLBACK EditModeOverlay::windowProc(HWND window,UINT message,WPARAM wp,LPARAM lp) {
    auto* self=reinterpret_cast<EditModeOverlay*>(GetWindowLongPtrW(window,GWLP_USERDATA));
    if (message==WM_NCCREATE) {
        self=static_cast<EditModeOverlay*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(window,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window,message,wp,lp);
    if (self->taskbarCreatedMessage_ && message==self->taskbarCreatedMessage_ && window==self->banner_ && self->showing_) {
        // Explorer restarted: attach to the new process without a retry timer.
        for (auto& frame:self->frames_) frame.taskbarWatcher.reset();
        self->taskbarChanged(); return 0;
    }
    const auto point=POINT{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    switch (message) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(window,GWLP_USERDATA,0);
        if (self->banner_==window) {
            self->banner_=nullptr;
            self->hideAndRefresh();
        }
        break;
    case overlayAnimationMessage: self->animationTick(wp); return 0;
    case taskbarChangedMessage: self->taskbarChanged(); return 0;
    case WM_NCHITTEST: {
        if (!self->acceptsInput()) return HTTRANSPARENT;
        auto clientPoint=point;
        if (!ScreenToClient(window,&clientPoint)) return HTTRANSPARENT;
        return self->hitsExitButton(clientPoint)?HTCLIENT:HTCAPTION;
    }
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR:
        if (self->acceptsInput() && (LOWORD(lp)==HTCLIENT || LOWORD(lp)==HTCAPTION)) {
            SetCursor(LoadCursorW(nullptr,LOWORD(lp)==HTCLIENT?IDC_HAND:IDC_SIZEALL)); return TRUE;
        }
        break;
    case WM_ENTERSIZEMOVE: {
        self->moving_=true;
        self->bannerMoved_=false;
        self->dragAnchor_.reset();
        POINT cursor{};
        if (GetPhysicalCursorPos(&cursor)) {
            const auto bounds=self->bannerBounds();
            self->dragAnchor_=Point{(cursor.x-bounds.left)*96.0/self->dpi_,(cursor.y-bounds.top)*96.0/self->dpi_};
        }
        self->transitioning_=false; self->visibility_=1;
        if (self->transitionClock_)
            self->transitionClock_->configure(self->transitionClock_->fps(),false);
        if (!self->present()) self->hideAndRefresh();
        return 0;
    }
    case WM_MOVING: {
        POINT cursor{};
        if (!self->dragAnchor_ || !GetPhysicalCursorPos(&cursor)) return FALSE;
        // Use the pointer instead of the system's proposed rectangle, which
        // can still be in the previous monitor's virtualized coordinates.
        const auto* frame=self->frameAt(cursor);
        const bool monitorChanged=frame && self->setBannerMonitor(*frame);
        const auto& anchor=*self->dragAnchor_;
        self->rememberBannerPosition({cursor.x-std::lround(anchor.x*self->dpi_/96.0),
            cursor.y-std::lround(anchor.y*self->dpi_/96.0)});
        const auto placement=desktopSurfacePlacement(window,self->bannerBounds());
        if (!placement) return FALSE;
        auto origin=placement->origin;
        ScopedDesktopDpiContext context(window);
        if (!context || !ClientToScreen(GetParent(window),&origin)) return FALSE;
        *reinterpret_cast<RECT*>(lp)={origin.x,origin.y,origin.x+placement->size.cx,origin.y+placement->size.cy};
        self->bannerMoved_=true;
        if (monitorChanged && !self->drawBanner()) { self->hideAndRefresh(); return TRUE; }
        if (self->owner_) self->refreshSelection_(false);
        return TRUE;
    }
    case WM_EXITSIZEMOVE: {
        self->moving_=false;
        self->dragAnchor_.reset();
        if (!std::exchange(self->bannerMoved_,false)) return 0;
        // Use the actual final HWND position so a cancelled system move does
        // not leave the panel at the last proposed position.
        RECT bounds{};
        if (GetWindowRect(window,&bounds)) if (const auto origin=desktopScreenToPhysical(window,{bounds.left,bounds.top})) {
            if (const auto* frame=self->frameAt(*origin)) {
                const bool changed=self->setBannerMonitor(*frame);
                self->rememberBannerPosition(*origin);
                if (changed && !self->drawBanner()) { self->hideAndRefresh(); return 0; }
            }
        }
        self->postEvent(Event::PositionChanged);
        if (self->owner_) self->refreshSelection_(false);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self->acceptsInput() || self->exitButtonState_==ExitButtonState::Pressed) return 0;
        if (self->hitsExitButton(point)) {
            if (self->exitButtonState_!=ExitButtonState::Hovered) {
                TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0}; TrackMouseEvent(&tracking);
                self->setExitButtonState(ExitButtonState::Hovered);
            }
        } else self->setExitButtonState(ExitButtonState::Idle);
        return 0;
    }
    case WM_NCMOUSEMOVE:
    case WM_MOUSELEAVE:
        if (self->exitButtonState_!=ExitButtonState::Pressed || GetCapture()!=window)
            self->setExitButtonState(ExitButtonState::Idle);
        break;
    case WM_LBUTTONDOWN:
        if (self->acceptsInput() && self->hitsExitButton(point)) {
            SetCapture(window);
            TRACKMOUSEEVENT tracking{sizeof(tracking),TME_LEAVE,window,0}; TrackMouseEvent(&tracking);
            self->setExitButtonState(ExitButtonState::Pressed);
        }
        return 0;
    case WM_LBUTTONUP: {
        if (self->exitButtonState_!=ExitButtonState::Pressed) return 0;
        const bool exit=self->acceptsInput() && self->hitsExitButton(point);
        self->exitButtonState_=exit?ExitButtonState::Hovered:ExitButtonState::Idle;
        if (GetCapture()==window) ReleaseCapture();
        if (exit) self->requestExit();
        self->drawBanner();
        return 0;
    }
    case WM_CANCELMODE:
        if (self->exitButtonState_==ExitButtonState::Pressed) {
            self->cancelButtonInput(); self->drawBanner();
        }
        break;
    case WM_CAPTURECHANGED:
        if (self->exitButtonState_==ExitButtonState::Pressed) self->setExitButtonState(ExitButtonState::Idle);
        return 0;
    case WM_CLOSE: self->requestExit(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT paint{}; BeginPaint(window,&paint); EndPaint(window,&paint); return 0; }
    }
    return DefWindowProcW(window,message,wp,lp);
}
}
