#pragma once
#include <windows.h>
#include "core/object.hpp"
#include <span>
#include <vector>
namespace hud {
// An almost transparent input proxy below application windows. Edit mode accepts
// marquee gestures; normal mode keeps only interactive Wallpaper HUD pixels.
class SelectionOverlay {
public:
    ~SelectionOverlay() { reset(); }
    bool update(HWND window,PixelRect screen,std::span<const PixelRect> exclusions,
        std::span<const PixelRect> positive={},bool fullScreen=true,std::span<const PixelRect> disabled={},
        std::span<const PixelRect> frontPositive={},std::span<const PixelRect> backExclusions={});
    void hide(HWND window);
    void invalidate() { reset(); }
private:
    void reset();
    HDC dc_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
    std::uint32_t* pixels_{};
    HWND window_{},parent_{};
    POINT origin_{};
    SIZE size_{};
    PixelRect screen_{};
    std::vector<PixelRect> exclusions_;
    std::vector<PixelRect> positive_;
    std::vector<PixelRect> disabled_;
    std::vector<PixelRect> frontPositive_,backExclusions_;
    bool fullScreen_{true};
    bool published_{};
};
}
