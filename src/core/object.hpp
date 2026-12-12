#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include "easing.hpp"

namespace hud {

struct Point {
    double x{};
    double y{};
};

// Coordinates describe the object's centre in its parent's space (reference
// viewport DIP for roots). Resize pivots anchor size changes only; rendering,
// rotation and parent/child transforms still use the centre.
enum class ObjectPosition : std::uint32_t { Desktop, Normal, Topmost };
enum class ResizePivotX : std::uint32_t { Left, Center, Right };
enum class ResizePivotY : std::uint32_t { Top, Center, Bottom };
inline constexpr bool validResizePivot(ResizePivotX value) {
    return static_cast<std::uint32_t>(value)<=static_cast<std::uint32_t>(ResizePivotX::Right);
}
inline constexpr bool validResizePivot(ResizePivotY value) {
    return static_cast<std::uint32_t>(value)<=static_cast<std::uint32_t>(ResizePivotY::Bottom);
}
// Persisted values are identities, not display-order indices. Inventory stays 1.
enum class SortingLayer : std::uint32_t { Desktop=0, Inventory=1, DesktopHighlight=2, InventoryHighlight=3 };
inline constexpr std::array sortingLayers{SortingLayer::Desktop,SortingLayer::DesktopHighlight,
    SortingLayer::Inventory,SortingLayer::InventoryHighlight};
inline constexpr bool validSortingLayer(SortingLayer layer) {
    return static_cast<std::uint32_t>(layer)<=static_cast<std::uint32_t>(SortingLayer::InventoryHighlight);
}
inline constexpr unsigned sortingLayerPriority(SortingLayer layer) {
    switch (layer) {
    case SortingLayer::Desktop:return 0;
    case SortingLayer::DesktopHighlight:return 1;
    case SortingLayer::Inventory:return 2;
    case SortingLayer::InventoryHighlight:return 3;
    }
    return 4;
}
inline constexpr const wchar_t* sortingLayerName(SortingLayer layer) {
    switch (layer) {
    case SortingLayer::Desktop:return L"바탕화면";
    case SortingLayer::DesktopHighlight:return L"바탕화면 하이라이트";
    case SortingLayer::Inventory:return L"인벤토리";
    case SortingLayer::InventoryHighlight:return L"인벤토리 하이라이트";
    }
    return L"알 수 없는 레이어";
}
// Both objects and render items sort back to front by layer, then signed order.
template<class T> constexpr bool sortingLess(const T& a,const T& b) {
    if (a.sortingLayer!=b.sortingLayer) return sortingLayerPriority(a.sortingLayer)<sortingLayerPriority(b.sortingLayer);
    return a.loadOrder<b.loadOrder;
}
struct Object {
    double x{};
    double y{};
    double scale{1.0};
    bool leftClickAllowed{false};
    bool dragAllowed{false};
    bool rightClickAllowed{false};
    bool hoverEnabled{true};
    bool active{true};
    ObjectPosition position{ObjectPosition::Desktop};
    std::int64_t loadOrder{}; // Order In Layer; retain the legacy field name.
    bool dragEnabled{true};
    std::wstring monitorId;
    SortingLayer sortingLayer{SortingLayer::Desktop};
    bool dragSnapAlways{};
    bool behindDesktopIcons{};
    double width{64},height{64}; // One local-DIP input/layout box for this object.
    bool sizeExplicit{}; // Legacy component dimensions are adopted until a common size is edited.
    double rotation{}; // Degrees clockwise on screen around the object's centre.
    ResizePivotX resizePivotX{ResizePivotX::Center};
    ResizePivotY resizePivotY{ResizePivotY::Center};
    std::int32_t updateMs{-1}; // -1 stops periodic work; 0 follows GIF frames.
    bool transparentClickThrough{true};
    bool blockEditInput{};
    bool operator==(const Object&) const = default;
    static constexpr Point pivot{0.5, 0.5}; // Existing rendering/rotation centre.
};
inline constexpr std::int32_t maxObjectUpdateMs=86'400'000;
inline constexpr bool validObjectUpdateMs(std::int64_t value) {
    return value>=-1 && value<=maxObjectUpdateMs;
}

// Internal surface slots preserve Normal/Topmost indices; Desktop has two bands.
inline constexpr unsigned desktopFrontSurface=3,sceneSurfaceCount=4;
inline constexpr bool desktopSurface(unsigned surface) { return surface==0 || surface==desktopFrontSurface; }
inline constexpr unsigned sceneSurface(const Object& object) {
    return object.position==ObjectPosition::Desktop && !object.behindDesktopIcons?
        desktopFrontSurface:static_cast<unsigned>(object.position);
}
inline constexpr unsigned presentationPriority(const Object& object) {
    return object.position==ObjectPosition::Desktop?(object.behindDesktopIcons?0:1):
        static_cast<unsigned>(object.position)+1;
}

struct PixelRect {
    int left{}, top{}, right{}, bottom{};
    int width() const { return right - left; }
    int height() const { return bottom - top; }
    bool operator==(const PixelRect&) const = default;
};

struct MonitorViewport {
    std::wstring id;
    PixelRect pixels,workArea;
    double dpi{96.0},layoutScale{1.0};
    bool primary{};
    bool operator==(const MonitorViewport&) const = default;
};

struct Screen {
    PixelRect pixels;
    double dpi{96.0};
    double layoutScale{1.0};
    std::vector<MonitorViewport> monitors;
    // Geometry from all monitors uses one renderer DIP unit. A selected
    // viewport retains the primary render DPI and the global physical clip.
    double renderDpi{};
    PixelRect clipPixels{};
    // Keep OS/UI DIPs separate from the scene's responsive coordinate space.
    double factor() const { return dpi / 96.0; }
    double renderFactor() const { return (renderDpi>0?renderDpi:dpi)/96.0; }
    double layoutFactor() const { return factor()*layoutScale; }
    double width() const { return pixels.width() / layoutFactor(); }
    double height() const { return pixels.height() / layoutFactor(); }
    PixelRect desktopBounds() const {
        if (clipPixels.width()>0 && clipPixels.height()>0) return clipPixels;
        auto result=pixels;
        for (const auto& monitor:monitors) {
            result.left=std::min(result.left,monitor.pixels.left); result.top=std::min(result.top,monitor.pixels.top);
            result.right=std::max(result.right,monitor.pixels.right); result.bottom=std::max(result.bottom,monitor.pixels.bottom);
        }
        return result;
    }
    const MonitorViewport* monitorAt(Point point) const {
        for (const auto& monitor:monitors) if (point.x>=monitor.pixels.left && point.x<monitor.pixels.right &&
            point.y>=monitor.pixels.top && point.y<monitor.pixels.bottom) return &monitor;
        return nullptr;
    }
    const MonitorViewport* monitor(std::wstring_view id) const {
        const MonitorViewport* primary=nullptr;
        for (const auto& value:monitors) {
            if (!id.empty() && value.id==id) return &value;
            if (value.primary) primary=&value;
        }
        return primary?primary:monitors.empty()?nullptr:&monitors.front();
    }
    Screen forMonitor(std::wstring_view id) const {
        const auto* selected=monitor(id);
        Screen result{selected?selected->pixels:pixels,selected?selected->dpi:dpi,selected?selected->layoutScale:layoutScale};
        result.renderDpi=renderDpi>0?renderDpi:dpi; result.clipPixels=desktopBounds();
        return result;
    }
    PixelRect workArea(std::wstring_view id) const {
        if (const auto* selected=monitor(id)) return selected->workArea.width()>0 && selected->workArea.height()>0?
            selected->workArea:selected->pixels;
        return pixels;
    }
    Point toPixels(Point logical) const {
        return {pixels.left + logical.x * layoutFactor(),
                pixels.bottom - logical.y * layoutFactor()};
    }
    Point toLogical(Point native) const {
        return {(native.x - pixels.left) / layoutFactor(),
                (pixels.bottom - native.y) / layoutFactor()};
    }
    Point toPixels(Point logical,std::wstring_view id) const { return forMonitor(id).toPixels(logical); }
    Point toLogical(Point native,std::wstring_view id) const { return forMonitor(id).toLogical(native); }
    bool operator==(const Screen&) const = default;
};

struct Geometry {
    PixelRect window;
    // The whole bitmap's destination, in DIP relative to the clipped HWND.
    double left{}, top{}, right{}, bottom{};
    double rotation{};
    Point pivotPixels{};
};

inline Point rotateScenePoint(Point value,double degrees) {
    if (degrees==0) return value;
    const auto radians=std::remainder(degrees,360.0)*3.14159265358979323846/180.0;
    const auto cosine=std::cos(radians),sine=std::sin(radians);
    return {value.x*cosine+value.y*sine,value.y*cosine-value.x*sine};
}
inline Point unrotateScenePoint(Point value,double degrees) {
    return rotateScenePoint(value,-degrees);
}
// Adjust only the local centre. Call before or after assigning the new common
// size, but not while hydrating a saved object whose size is already settled.
inline bool adjustCentreForResize(Object& value,double oldWidth,double oldHeight,
                                  double newWidth,double newHeight) {
    if (!validResizePivot(value.resizePivotX) || !validResizePivot(value.resizePivotY) ||
        !std::isfinite(value.x) || !std::isfinite(value.y) ||
        !std::isfinite(value.scale) || value.scale<=0 || !std::isfinite(value.rotation) ||
        !std::isfinite(oldWidth) || !std::isfinite(oldHeight) || oldWidth<=0 || oldHeight<=0 ||
        !std::isfinite(newWidth) || !std::isfinite(newHeight) || newWidth<=0 || newHeight<=0) return false;
    if (oldWidth==newWidth && oldHeight==newHeight) return true;
    const double horizontal=value.resizePivotX==ResizePivotX::Left?0.0:
        value.resizePivotX==ResizePivotX::Right?1.0:0.5;
    const double vertical=value.resizePivotY==ResizePivotY::Bottom?0.0:
        value.resizePivotY==ResizePivotY::Top?1.0:0.5;
    const double dx=(0.5-horizontal)*(newWidth-oldWidth)*value.scale;
    const double dy=(0.5-vertical)*(newHeight-oldHeight)*value.scale;
    if (!std::isfinite(dx) || !std::isfinite(dy)) return false;
    const auto offset=rotateScenePoint({dx,dy},value.rotation);
    const auto x=value.x+offset.x,y=value.y+offset.y;
    if (!std::isfinite(x) || !std::isfinite(y)) return false;
    value.x=x;value.y=y;
    return true;
}

inline bool validTransform(const Object& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.scale) && value.scale>0 &&
        std::isfinite(value.rotation) && validResizePivot(value.resizePivotX) && validResizePivot(value.resizePivotY) &&
        static_cast<unsigned>(value.position)<=static_cast<unsigned>(ObjectPosition::Topmost) &&
        validSortingLayer(value.sortingLayer) && validObjectUpdateMs(value.updateMs) &&
        std::isfinite(value.width) && std::isfinite(value.height) && value.width>0 && value.height>0;
}

// These helpers are for an object's authoritative local pose. World, screen
// and animated poses use the full precision of Object.
enum class ObjectTransformPolicy { Whole, Preserve };

inline double wholeObjectUnit(double value) {
    const auto rounded=std::round(value);
    return rounded==0?0:rounded;
}
inline double wholeObjectSize(double value) {
    return std::isfinite(value) && value>0?std::max(1.0,wholeObjectUnit(value)):value;
}
inline double wholeAutomaticObjectSize(double value) {
    return std::isfinite(value) && value>0?std::ceil(value):value;
}
inline void normalizeObjectTransform(Object& value) {
    value.x=wholeObjectUnit(value.x);value.y=wholeObjectUnit(value.y);
    value.rotation=wholeObjectUnit(value.rotation);
    value.width=wholeObjectSize(value.width);value.height=wholeObjectSize(value.height);
}
inline bool wholeObjectTransform(const Object& value) {
    return value.x==wholeObjectUnit(value.x) && value.y==wholeObjectUnit(value.y) &&
        value.rotation==wholeObjectUnit(value.rotation) && value.width==wholeObjectSize(value.width) &&
        value.height==wholeObjectSize(value.height);
}

// Preserve the actual destination edges. Only the visible integer window is
// rounded outwards; using that window as the destination separates adjoining
// images and outlines at fractional scales.
inline std::optional<Geometry> pixelGeometry(double left,double top,double right,double bottom,const Screen& screen) {
    const double width=right-left,height=bottom-top;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom) ||
        !std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0 ||
        width>=std::numeric_limits<float>::max() || height>=std::numeric_limits<float>::max() ||
        screen.pixels.width()<=0 || screen.pixels.height()<=0 || !std::isfinite(screen.dpi) || screen.dpi<=0) return {};
    const auto monitor=screen.desktopBounds();
    if (left>=monitor.right || top>=monitor.bottom || right<=monitor.left || bottom<=monitor.top) return {};
    const PixelRect visible{
        static_cast<int>(std::floor(std::max(left,double(monitor.left)))),
        static_cast<int>(std::floor(std::max(top,double(monitor.top)))),
        static_cast<int>(std::ceil(std::min(right,double(monitor.right)))),
        static_cast<int>(std::ceil(std::min(bottom,double(monitor.bottom))))};
    if (visible.width()<=0 || visible.height()<=0) return {};
    const double unit=screen.renderFactor();
    return Geometry{visible,(left-visible.left)/unit,(top-visible.top)/unit,
        (right-visible.left)/unit,(bottom-visible.top)/unit};
}
inline std::optional<Geometry> rotatedPixelGeometry(double left,double top,double right,double bottom,
    const Screen& screen,double rotation,Point pivotPixels) {
    if (!std::isfinite(rotation) || !std::isfinite(pivotPixels.x) || !std::isfinite(pivotPixels.y)) return {};
    if (std::remainder(rotation,360.0)==0) return pixelGeometry(left,top,right,bottom,screen);
    const auto radians=std::remainder(rotation,360.0)*3.14159265358979323846/180.0;
    const auto cosine=std::cos(radians),sine=std::sin(radians);
    double minX=std::numeric_limits<double>::infinity(),minY=minX,maxX=-minX,maxY=-minX;
    for (const auto x:{left,right}) for (const auto y:{top,bottom}) {
        const auto dx=x-pivotPixels.x,dy=y-pivotPixels.y;
        const auto rotatedX=pivotPixels.x+cosine*dx-sine*dy;
        const auto rotatedY=pivotPixels.y+sine*dx+cosine*dy;
        minX=std::min(minX,rotatedX);minY=std::min(minY,rotatedY);
        maxX=std::max(maxX,rotatedX);maxY=std::max(maxY,rotatedY);
    }
    auto geometry=pixelGeometry(minX,minY,maxX,maxY,screen);
    if (!geometry) return {};
    const auto unit=screen.renderFactor();
    geometry->left=(left-geometry->window.left)/unit;geometry->top=(top-geometry->window.top)/unit;
    geometry->right=(right-geometry->window.left)/unit;geometry->bottom=(bottom-geometry->window.top)/unit;
    geometry->rotation=rotation;geometry->pivotPixels=pivotPixels;
    return geometry;
}
inline bool containsGeometry(const Geometry& geometry,Point pixel,const Screen& screen) {
    if (pixel.x<geometry.window.left || pixel.x>=geometry.window.right ||
        pixel.y<geometry.window.top || pixel.y>=geometry.window.bottom) return false;
    if (std::remainder(geometry.rotation,360.0)==0) return true;
    const auto radians=std::remainder(geometry.rotation,360.0)*3.14159265358979323846/180.0;
    const auto cosine=std::cos(radians),sine=std::sin(radians);
    const auto dx=pixel.x-geometry.pivotPixels.x,dy=pixel.y-geometry.pivotPixels.y;
    const auto x=geometry.pivotPixels.x+cosine*dx+sine*dy;
    const auto y=geometry.pivotPixels.y-sine*dx+cosine*dy;
    const auto factor=screen.renderFactor();
    const auto left=geometry.window.left+geometry.left*factor,top=geometry.window.top+geometry.top*factor;
    const auto right=geometry.window.left+geometry.right*factor,bottom=geometry.window.top+geometry.bottom*factor;
    return x>=left && x<right && y>=top && y<bottom;
}

inline std::optional<Geometry> geometry(const Object& value,
                                      double imageWidth, double imageHeight,
                                      const Screen& screen) {
    if (!screen.monitors.empty()) return geometry(value,imageWidth,imageHeight,screen.forMonitor(value.monitorId));
    if (!validTransform(value) || !std::isfinite(imageWidth) || !std::isfinite(imageHeight) || imageWidth<=0 || imageHeight<=0 ||
        screen.pixels.width() <= 0 || screen.pixels.height() <= 0 ||
        !std::isfinite(screen.dpi) || screen.dpi <= 0.0 ||
        !std::isfinite(screen.layoutFactor()) || screen.layoutFactor()<=0) return std::nullopt;
    const double width = imageWidth * value.scale * screen.layoutFactor();
    const double height = imageHeight * value.scale * screen.layoutFactor();
    // Direct2D consumes floats. Reject unrepresentable geometry before a cast.
    if (!std::isfinite(width) || !std::isfinite(height) || width <= 0 || height <= 0 ||
        width >= std::numeric_limits<float>::max() ||
        height >= std::numeric_limits<float>::max()) return std::nullopt;
    const auto centre = screen.toPixels({value.x, value.y});
    const double left = centre.x - width / 2.0;
    const double top = centre.y - height / 2.0;
    const double right = centre.x + width / 2.0;
    const double bottom = centre.y + height / 2.0;
    return rotatedPixelGeometry(left,top,right,bottom,screen,value.rotation,centre);
}

inline bool exceedsPointerDragThreshold(Point origin, Point pointer, Point threshold) {
    return std::abs(pointer.x - origin.x) > threshold.x || std::abs(pointer.y - origin.y) > threshold.y;
}

// Input converts pointer coordinates to screen pixels before moving objects.
// Rendering cadence does not collect input.
class DragGesture {
public:
    // The caller admits the gesture. The Object provides its starting pose.
    void begin(Object value, Point pointerPixels, Screen screen,
               double thresholdWidthPixels, double thresholdHeightPixels,bool allowMonitorTransfer=true) {
        start_ = current_ = value;
        pointer_ = pointerPixels;
        screen_ = screen;
        threshold_ = {thresholdWidthPixels / 2.0, thresholdHeightPixels / 2.0};
        active_ = true;
        moved_ = false;
        allowMonitorTransfer_=allowMonitorTransfer;
    }
    Object move(Point pointerPixels) {
        if (!active_) return current_;
        const double dx = pointerPixels.x - pointer_.x;
        const double dy = pointerPixels.y - pointer_.y;
        if (!moved_ && exceedsPointerDragThreshold(pointer_,pointerPixels,threshold_))
            moved_ = true;
        if (moved_) {
            const auto previousMonitor=current_.monitorId;
            current_ = start_;
            if (!screen_.monitors.empty()) {
                current_.monitorId=previousMonitor;
                if (allowMonitorTransfer_) if (const auto* monitor=screen_.monitorAt(pointerPixels)) current_.monitorId=monitor->id;
                const auto source=screen_.forMonitor(start_.monitorId),destination=screen_.forMonitor(current_.monitorId);
                // Preserve the grabbed local point across different responsive
                // scales, rather than carrying an old physical grab offset.
                const auto grabbed=source.toLogical(pointer_);
                const auto cursor=destination.toLogical(pointerPixels);
                current_.x=cursor.x-(grabbed.x-start_.x);
                current_.y=cursor.y-(grabbed.y-start_.y);
            } else {
                current_.x += dx / screen_.layoutFactor();
                current_.y -= dy / screen_.layoutFactor();
            }
        }
        return current_;
    }
    Object commit() { active_ = false; return current_; }
    Object cancel() { active_ = false; moved_ = false; return current_ = start_; }
    bool active() const { return active_; }
    bool moved() const { return moved_; }
private:
    Object start_{}, current_{};
    Point pointer_{}, threshold_{};
    Screen screen_{};
    bool active_{}, moved_{},allowMonitorTransfer_{true};
};

} // namespace hud
