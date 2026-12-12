#pragma once
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include "systems/desktop_surface_system.hpp"

namespace hud {
// The Explorer WorkerW exception is limited to hosting our own child windows.
// Never inject into or subclass Explorer, or use the desktop icon list as a parent.
struct DesktopSurfaceParent {
    HWND window{};
    HWND iconView{};
    DWORD explorerProcess{};
    HWND frontWindow{}; // DefView's Progman/WorkerW parent; never the icon view/list.
    explicit operator bool() const { return window!=nullptr; }
};
DesktopSurfaceParent findDesktopSurfaceParent(bool createWorker=true);
bool desktopSurfaceParentAlive(const DesktopSurfaceParent& parent);
// Shell COM item cells in physical screen pixels. A failed snapshot must not
// leave a normal-mode input proxy covering Explorer's icons.
bool desktopIconExclusions(const DesktopSurfaceParent& parent,std::vector<RECT>& physicalRects);

// Explorer's COM apartment can stop replying. The UI consumes an icon
// snapshot only after it has arrived, and never waits for it during shutdown.
class DesktopIconLookup {
public:
    struct Result {
        std::uint64_t revision{};
        bool readable{};
        std::vector<PixelRect> rectangles;
    };

    DesktopIconLookup(HWND owner,UINT ready);
    ~DesktopIconLookup();
    DesktopIconLookup(const DesktopIconLookup&)=delete;
    DesktopIconLookup& operator=(const DesktopIconLookup&)=delete;
    bool submit(DesktopSurfaceParent parent,std::uint64_t revision);
    std::optional<Result> take();
private:
    struct State;
    static void run(std::shared_ptr<State> state);
    std::shared_ptr<State> state_;
};

// Pass the discovered snapshot only for a front Desktop child. It needs to be
// above DefView, not above unrelated siblings. Null retains wallpaper/proxy policy.
bool positionDesktopSurface(HWND window,const DesktopSurfaceParent* frontParent=nullptr);
HWND autoHideDesktopAppbar(const RECT& monitor,UINT* edge=nullptr);
std::vector<PixelRect> visibleDesktopTaskbars(const Screen& screen);
bool showDesktopContextMenu(HWND owner,POINT point,canvas_menu::Retarget* retarget);
}
