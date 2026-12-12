#pragma once
#include "core/object.hpp"
#include "native/desktop_surface.hpp"
#include "native/playback_driver.hpp"
#include "native/domains/rendering/rendering_system.hpp"
#include <windows.h>
#include <functional>
#include <memory>
#include <vector>

namespace hud {
struct EditModeSurface;
struct EditModeFrame;
class EditModeOverlay {
public:
    struct BannerPosition { std::wstring monitorId; Point offset; };
    struct RenderItems { std::vector<RenderItem> background,decorations; };
    enum class Event : WPARAM { ExitRequested=1, PositionChanged };
    explicit EditModeOverlay(std::function<void(bool refreshAppbars)> refreshSelection);
    ~EditModeOverlay();
    void update(HWND owner,UINT eventMessage,const Screen& screen,
        const DesktopSurfaceParent& desktopParent,bool visible,bool interactive,unsigned fps,bool dark);
    const std::optional<BannerPosition>& editBannerPosition() const { return editBannerPosition_; }
    void restoreEditBannerPosition(BannerPosition position);
    bool active() const { return showing_ || transitioning_; }
    bool moving() const { return moving_; }
    RenderItems renderItems() const;
    std::optional<PixelRect> inputBounds() const;
    void invalidateWorkArea() { workAreaDirty_=true; }
    void restack();
    void hide();
    bool owns(HWND window) const { return window && window==banner_; }
private:
    enum class ExitButtonState { Idle, Hovered, Pressed };
    static LRESULT CALLBACK windowProc(HWND window,UINT message,WPARAM wp,LPARAM lp);
    bool createWindows();
    bool raiseAboveDesktopSiblings();
    bool refreshFrames(const Screen& screen);
    bool drawFrame(EditModeFrame& frame);
    const EditModeFrame* frameAt(POINT point) const;
    bool setBannerMonitor(const EditModeFrame& frame);
    bool drawBanner();
    bool present();
    void beginTransition(bool visible,unsigned fps);
    bool sampleTransition(std::chrono::steady_clock::time_point now);
    void animationTick(WPARAM generation);
    void hideAndRefresh();
    void taskbarChanged();
    bool acceptsInput() const { return showing_ && interactive_; }
    bool hitsExitButton(POINT clientPoint) const { return PtInRect(&button_,clientPoint)!=FALSE; }
    void setExitButtonState(ExitButtonState state);
    void cancelButtonInput();
    void requestExit();
    void postEvent(Event event) const;
    void reportFailure(const char* stage,DWORD error=0);
    POINT bannerOrigin() const;
    PixelRect bannerBounds() const;
    void rememberBannerPosition(POINT origin);
    int px(int dip) const { return static_cast<int>(std::lround(dip*dpi_/96.0)); }
    HWND owner_{},banner_{};
    DesktopSurfaceParent desktopParent_{};
    UINT eventMessage_{};
    std::function<void(bool refreshAppbars)> refreshSelection_;
    UINT taskbarCreatedMessage_{};
    Screen frameLayout_{};
    PixelRect screen_{},monitorBounds_{};
    RECT button_{};
    std::wstring bannerMonitorId_;
    std::optional<BannerPosition> editBannerPosition_;
    std::optional<Point> dragAnchor_;
    double dpi_{96};
    std::unique_ptr<PlaybackDriver> transitionClock_;
    std::unique_ptr<EditModeSurface> inputSurface_;
    std::vector<EditModeFrame> frames_;
    std::shared_ptr<const DecodedImage> hologramImage_;
    std::shared_ptr<const DecodedImage> bannerImage_;
    std::chrono::steady_clock::time_point transitionStart_{};
    double visibility_{},transitionFrom_{},transitionTo_{},transitionDurationMs_{};
    bool showing_{},transitioning_{},moving_{},bannerMoved_{};
    bool workAreaDirty_{true};
    bool failureReported_{};
    bool interactive_{};
    bool dark_{};
    ExitButtonState exitButtonState_{ExitButtonState::Idle};
};
}
