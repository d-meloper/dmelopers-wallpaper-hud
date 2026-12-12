#pragma once

#include <windows.h>
#include "../../core/object.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace hud {

struct DesktopSurfaceParent;
struct DesktopSurfacePlacement;
namespace canvas_menu { struct Retarget; }

// The existing Explorer discovery and app-owned surface operations. The HUD
// controller retains its HWND lifecycle and calls these bounded operations.
class DesktopSurfaceSystem {
public:
    static constexpr unsigned hostCount=sceneSurfaceCount;
    class PaintExpansion {
    public:
        explicit PaintExpansion(DesktopSurfaceSystem& owner) noexcept : owner_(owner) {}
        ~PaintExpansion() { finish(true); }
        PaintExpansion(const PaintExpansion&)=delete;
        PaintExpansion& operator=(const PaintExpansion&)=delete;
        bool expand(unsigned surface,const DesktopSurfacePlacement& placement,PixelRect coverage);
        void commit() noexcept { finish(false); }
    private:
        struct Previous {
            HWND window{};
            HRGN region{};
            bool expanded{};
        };
        void finish(bool restore) noexcept;
        DesktopSurfaceSystem& owner_;
        std::array<Previous,hostCount> previous_{};
    };
    HWND hostWindow(unsigned surface) const { return hosts_.at(surface).window; }
    const std::optional<PixelRect>& hostBounds(unsigned surface) const { return hosts_.at(surface).bounds; }
    const std::vector<PixelRect>& hostRegions(unsigned surface) const { return hosts_.at(surface).regions; }
    const std::vector<PixelRect>& hostExclusions(unsigned surface) const { return hosts_.at(surface).exclusions; }
    void setHostWindow(unsigned surface,HWND window) {
        auto& host=hosts_.at(surface);
        if (host.window!=window) {
            host.cachedRegions.clear(); host.bounds.reset();
            host.regions.clear(); host.staticRegions.clear(); host.changingRegions.clear(); host.exclusions.clear();
            host.paintExpanded=false;
        }
        host.window=window;
    }
    HWND clearHost(unsigned surface) {
        const auto window=hosts_.at(surface).window; hosts_.at(surface)={}; return window;
    }
    void hideHost(unsigned surface);
    bool displayHost(unsigned surface,PixelRect bounds,const DesktopSurfacePlacement& placement,double dpi,
        std::vector<PixelRect> staticRegions,std::vector<PixelRect> changingRegions,
        const std::vector<PixelRect>& appbarExclusions,
        const DesktopSurfaceParent* frontParent);
    unsigned liveHostCount() const {
        return static_cast<unsigned>(std::count_if(hosts_.begin(),hosts_.end(),[](const auto& host) { return IsWindow(host.window); }));
    }
    bool ownsHost(HWND window) const {
        return window && std::any_of(hosts_.begin(),hosts_.end(),[=](const auto& host) { return host.window==window; });
    }
    void retireWindow(HWND window) { if (window) retired_.push_back(window); }
    std::vector<HWND> takeRetiredWindows() { return std::exchange(retired_,{}); }
    HWND selectionWindow() const { return selectionWindow_; }
    void setSelectionWindow(HWND window) { selectionWindow_=window; }
    HWND layerInputWindow(unsigned layer) const { return layerInputs_.at(layer); }
    void setLayerInputWindow(unsigned layer,HWND window) { layerInputs_.at(layer)=window; }
    bool ownsLayerInput(HWND window) const {
        return window && std::find(layerInputs_.begin(),layerInputs_.end(),window)!=layerInputs_.end();
    }
    void clearInputRegions() { for (auto& regions:inputRegions_) regions.clear(); }
    void clearInputRegions(unsigned surface) { inputRegions_.at(surface).clear(); }
    void addInputRegion(unsigned surface,PixelRect region) { inputRegions_.at(surface).push_back(region); }
    const std::vector<PixelRect>& inputRegions(unsigned surface) const { return inputRegions_.at(surface); }

    static DesktopSurfaceParent findParent(bool createWorker=true);
    static bool parentAlive(const DesktopSurfaceParent& parent);
    static bool iconExclusions(const DesktopSurfaceParent& parent,std::vector<RECT>& physicalRects);
    static bool position(HWND window,const DesktopSurfaceParent* frontParent=nullptr);
    static HWND autoHideAppbar(const RECT& monitor,UINT* edge=nullptr);
    static bool showContextMenu(HWND owner,POINT point,canvas_menu::Retarget* retarget);
private:
    struct Host {
        HWND window{};
        std::optional<PixelRect> bounds;
        std::vector<PixelRect> regions,staticRegions,changingRegions,exclusions;
        CachedImageRegions cachedRegions;
        POINT origin{}; SIZE raster{}; PixelRect placementScreen{};
        float scaleX{1},scaleY{1}; double dpi{};
        bool paintExpanded{};
    };
    std::array<Host,hostCount> hosts_{};
    std::vector<HWND> retired_;
    HWND selectionWindow_{};
    std::array<HWND,2> layerInputs_{};
    std::array<std::vector<PixelRect>,hostCount> inputRegions_{};
};

}
