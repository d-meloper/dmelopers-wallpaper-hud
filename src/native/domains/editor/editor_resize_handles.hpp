#pragma once

#include "native/domains/rendering/renderer.hpp"
#include "resize_geometry.hpp"
#include "native/domains/rendering/text_system.hpp"
#include "core/bounds.hpp"
#include "core/scene.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace hud {

namespace editor_selection_style {
using Color=std::array<std::uint8_t,3>; // BGR
inline constexpr Color stroke{0xff,0xd8,0x50},shadow{0x2b,0x23,0x10};
inline constexpr int lineWidth=2,outlineWidth=4;
}

struct EditorResizeFrame {
    SceneResizeFrame geometry;
    unsigned surface{};
    double padding{};
    bool operator==(const EditorResizeFrame&) const=default;
};

enum class EditorSelectionAction { None, Rotate, ToggleDragLock };

struct EditorResizeHit {
    SceneResizeHandle handle;
    bool slotItem{};
    bool itemMoveToggle{};
    EditorSelectionAction action{};
    bool movesItem() const { return slotItem && !itemMoveToggle && handle==SceneResizeHandle{}; }
    bool togglesItemMove() const { return itemMoveToggle; }
    bool rotatesSelection() const { return action==EditorSelectionAction::Rotate; }
    bool togglesDragLock() const { return action==EditorSelectionAction::ToggleDragLock; }
    bool squareButton() const { return togglesItemMove() || togglesDragLock(); }
};

struct EditorResizeHandle {
    EditorResizeHit hit;
    Point center;
    double halfSize{};
    Geometry geometry;
    unsigned surface{};
    bool dragLocked{};
};

struct EditorResizeBadge {
    Point cursor;
    double width{},height{};
    unsigned surface{};
};

namespace editor_resize_detail {
inline constexpr double resizeRadiusFactor=0.8;
inline constexpr double itemResizeRadiusFactor=0.7;
inline constexpr double itemActionHalfSize=15.6;
inline constexpr double itemActionClearance=8;
inline constexpr double lockHalfSize=14,rotationHalfSize=13,selectionActionGap=8;
inline constexpr double lockFrameGap=16;
inline constexpr unsigned resizeCircleAtlasExtent=40,itemActionAtlasExtent=52;

#include "editor_slot_action_icons.inl"

inline const MonitorViewport* nearestMonitor(const Screen& screen,Point point) {
    if (const auto* monitor=screen.monitorAt(point)) return monitor;
    const MonitorViewport* nearest=nullptr;
    double distance=std::numeric_limits<double>::infinity();
    for (const auto& monitor:screen.monitors) {
        const auto& bounds=monitor.pixels;
        const auto dx=point.x-std::clamp(point.x,double(bounds.left),double(bounds.right));
        const auto dy=point.y-std::clamp(point.y,double(bounds.top),double(bounds.bottom));
        const auto next=std::hypot(dx,dy);
        if (next<distance) { nearest=&monitor;distance=next; }
    }
    return nearest;
}

inline PixelRect workArea(const Screen& screen,const MonitorViewport* monitor) {
    if (!monitor) return screen.pixels;
    const auto& work=monitor->workArea;
    return work.width()>0 && work.height()>0?work:monitor->pixels;
}

template<class Paint>
std::shared_ptr<const DecodedImage> atlas(unsigned width,unsigned height,Paint paint) {
    auto image=std::make_shared<DecodedImage>();
    image->width=width; image->height=height; image->stride=width*4;
    auto& page=image->atlas.emplace_back(AtlasPage{width,height,image->stride,{}});
    page.pixels.resize(std::size_t(image->stride)*height);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        const auto pixel=paint(x+0.5,y+0.5);
        std::copy(pixel.begin(),pixel.end(),page.pixels.data()+std::size_t(y)*image->stride+x*4);
    }
    image->frames.push_back({0,0,0,0});
    return image;
}

inline std::uint8_t channel(double value) {
    return static_cast<std::uint8_t>(std::lround(value));
}

inline double distanceSquared(Point a,Point b) {
    const auto dx=a.x-b.x,dy=a.y-b.y;
    return dx*dx+dy*dy;
}

inline bool overlapsCircle(Point a,Point b,double combinedRadius) {
    return distanceSquared(a,b)<combinedRadius*combinedRadius;
}

inline bool insideSquare(Point center,double halfSize,Point point) {
    return std::abs(center.x-point.x)<=halfSize && std::abs(center.y-point.y)<=halfSize;
}

inline bool squareOverlapsCircle(Point square,double halfSize,Point circle,double radius) {
    const auto dx=std::max(0.0,std::abs(square.x-circle.x)-halfSize);
    const auto dy=std::max(0.0,std::abs(square.y-circle.y)-halfSize);
    return dx*dx+dy*dy<radius*radius;
}

inline bool overlapsResizeHandle(Point center,double radius,const EditorResizeHandle& other,double margin) {
    if (other.hit.squareButton()) return squareOverlapsCircle(other.center,other.halfSize,center,radius+margin);
    return overlapsCircle(center,other.center,radius+other.halfSize+margin);
}

inline Point itemMoveAnchor(SceneResizeFrame frame,double padding,double scale) {
    frame.height=std::max(frame.height+2*padding,8*scale);
    const auto top=sceneResizeHandlePoint(frame,{0,-1});
    const auto gap=(itemActionHalfSize+itemActionClearance)*scale;
    return {top.x-frame.yAxis.x*gap,top.y-frame.yAxis.y*gap};
}

inline BoundsRect actionFrameBounds(const EditorResizeFrame& frame) {
    const auto& shape=frame.geometry;
    const auto stroke=std::max(frame.padding,double(editor_selection_style::outlineWidth));
    const auto halfWidth=shape.width/2+stroke,halfHeight=shape.height/2+stroke;
    const auto x=std::abs(shape.xAxis.x)*halfWidth+std::abs(shape.yAxis.x)*halfHeight;
    const auto y=std::abs(shape.xAxis.y)*halfWidth+std::abs(shape.yAxis.y)*halfHeight;
    return {shape.center.x-x,shape.center.y-y,shape.center.x+x,shape.center.y+y};
}

struct SelectionActionArea {
    BoundsRect limits;
    double scale{},halfSize{};
};

inline std::optional<SelectionActionArea> selectionActionArea(const Screen& screen,Point anchor,double radius) {
    const auto* monitor=nearestMonitor(screen,anchor);
    const auto scale=monitor?monitor->dpi/96.0:screen.factor();
    if (!std::isfinite(scale) || scale<=0) return {};
    const auto area=workArea(screen,monitor);
    const auto halfSize=radius*scale;
    // Inset by the complete glyph footprint; leave the fractional hit size intact.
    const auto inset=std::ceil(halfSize);
    const BoundsRect limits{area.left+inset,area.top+inset,area.right-inset,area.bottom-inset};
    if (limits.left>limits.right || limits.top>limits.bottom) return {};
    return SelectionActionArea{limits,scale,halfSize};
}

struct SlotItemActionPlacement {
    Point center;
    double halfSize{},pairOffset{};
};

inline std::optional<SlotItemActionPlacement> placeSlotItemAction(const EditorResizeFrame& frame,
    const EditorResizeFrame* slotFrame,const Screen& screen,std::span<const EditorResizeHandle> occupied,
    bool paired=false,std::optional<double> singleHalfSize={}) {
    if (paired && !slotFrame) return {};
    const auto& anchorFrame=paired?*slotFrame:frame;
    const auto* monitor=nearestMonitor(screen,anchorFrame.geometry.center);
    const auto scale=monitor?monitor->dpi/96.0:screen.factor();
    if (!std::isfinite(scale) || scale<=0) return {};
    const auto area=workArea(screen,monitor);
    const auto halfSize=paired?lockHalfSize*scale:singleHalfSize.value_or(itemActionHalfSize*scale);
    const auto pairOffset=paired?halfSize+selectionActionGap*scale/2:0;
    const auto halfWidth=halfSize+pairOffset;
    const auto insetX=paired?std::ceil(halfWidth):halfWidth;
    const auto insetY=paired?std::ceil(halfSize):halfSize;
    const BoundsRect limits{area.left+insetX,area.top+insetY,area.right-insetX,area.bottom-insetY};
    if (limits.left>limits.right || limits.top>limits.bottom) return {};

    // Each rectangle reserves the button center positions that would cross
    // the obstacle or its clearance.
    const auto toBlockedArea=[&](const BoundsRect& bounds,double clearance) {
        const auto xPadding=halfWidth+clearance,yPadding=halfSize+clearance;
        return BoundsRect{bounds.left-xPadding,bounds.top-yPadding,bounds.right+xPadding,bounds.bottom+yPadding};
    };
    const auto itemBounds=actionFrameBounds(frame);
    const auto slotBounds=slotFrame?std::optional(actionFrameBounds(*slotFrame)):std::nullopt;
    const auto itemBlocked=toBlockedArea(itemBounds,itemActionClearance*scale);
    const auto slotBlocked=slotBounds?std::optional(toBlockedArea(*slotBounds,itemActionClearance*scale)):std::nullopt;
    const auto handleBlocked=[&](Point center,double radius) {
        return toBlockedArea({center.x-radius,center.y-radius,center.x+radius,center.y+radius},2*scale);
    };

    const auto target=paired?Point{anchorFrame.geometry.center.x,
        std::min(itemBounds.top,slotBounds->top)-halfSize-lockFrameGap*scale}:
        itemMoveAnchor(frame.geometry,frame.padding,scale);
    const Point nearest{std::clamp(target.x,limits.left,limits.right),std::clamp(target.y,limits.top,limits.bottom)};
    const auto fits=[&](Point center) {
        const auto containsPoint=[&](const BoundsRect& bounds) {
            return center.x>bounds.left && center.x<bounds.right && center.y>bounds.top && center.y<bounds.bottom;
        };
        if (containsPoint(itemBlocked) || (slotBlocked && containsPoint(*slotBlocked))) return false;
        return std::ranges::none_of(occupied,[&](const auto& handle) {
            return containsPoint(handleBlocked(handle.center,handle.halfSize));
        });
    };
    if (fits(nearest)) return SlotItemActionPlacement{nearest,halfSize,pairOffset};

    // The nearest free point uses the preferred coordinate or a rectangle
    // edge on each axis. This finds narrow clear strips without step sizes.
    std::vector<double> xs{nearest.x,limits.left,limits.right},ys{nearest.y,limits.top,limits.bottom};
    const auto addEdges=[&](const BoundsRect& bounds) {
        for (const auto x:{bounds.left,bounds.right})
            if (x>limits.left && x<limits.right) xs.push_back(x);
        for (const auto y:{bounds.top,bounds.bottom})
            if (y>limits.top && y<limits.bottom) ys.push_back(y);
    };
    addEdges(itemBlocked);
    if (slotBlocked) addEdges(*slotBlocked);
    for (const auto& handle:occupied) addEdges(handleBlocked(handle.center,handle.halfSize));
    std::optional<SlotItemActionPlacement> result;
    double distance=std::numeric_limits<double>::infinity();
    for (const auto x:xs) for (const auto y:ys) {
        const Point candidate{x,y};
        const auto next=distanceSquared(candidate,target);
        if (next<distance && fits(candidate)) {
            result=SlotItemActionPlacement{candidate,halfSize,pairOffset};
            distance=next;
        }
    }
    return result;
}

inline std::optional<Geometry> slotActionGeometry(Point center,double halfSize,const Screen& screen) {
    return pixelGeometry(center.x-halfSize,center.y-halfSize,center.x+halfSize,center.y+halfSize,screen);
}

inline constexpr editor_selection_style::Color itemStroke{64,191,255},actionFace{40,30,26},inactiveIcon{174,163,155};
inline std::shared_ptr<const DecodedImage> circleImage(bool slotItem) {
    return atlas(resizeCircleAtlasExtent,resizeCircleAtlasExtent,[slotItem](double x,double y) {
        constexpr double radius=resizeCircleAtlasExtent/2.0;
        const auto edge=radius+0.5-std::hypot(x-radius,y-radius);
        const auto alpha=std::clamp(edge,0.0,1.0);
        const auto white=std::clamp(edge-3.0,0.0,1.0);
        const auto& stroke=slotItem?itemStroke:editor_selection_style::stroke;
        const auto color=[&](std::size_t i) { return channel(stroke[i]*alpha+(255-stroke[i])*white); };
        return std::array{color(0),color(1),color(2),channel(255*alpha)};
    });
}

inline double actionGlyphCoverage(const SlotActionGlyph& glyph,double x,double y) {
    constexpr auto inset=(itemActionAtlasExtent-slotActionGlyphExtent)/2;
    if (x<inset || y<inset || x>=inset+slotActionGlyphExtent || y>=inset+slotActionGlyphExtent)
        return 0;
    const auto digit=glyph[static_cast<unsigned>(y)-inset][static_cast<unsigned>(x)-inset];
    return (digit<='9'?digit-'0':digit-'a'+10)/15.0;
}

inline std::shared_ptr<const DecodedImage> itemMoveButtonImage(bool active) {
    const auto& ink=active?itemStroke:inactiveIcon;
    // A 52-pixel atlas at 31.2 DIP keeps the glyph at 0.6 DIP per atlas pixel.
    return atlas(itemActionAtlasExtent,itemActionAtlasExtent,[&](double x,double y) {
        constexpr auto atlasPixelsPerDip=itemActionAtlasExtent/(2*itemActionHalfSize);
        constexpr auto shadowWidth=(editor_selection_style::outlineWidth-editor_selection_style::lineWidth)*atlasPixelsPerDip;
        const auto edge=std::min({x,y,itemActionAtlasExtent-x,itemActionAtlasExtent-y});
        const auto& color=edge<shadowWidth?editor_selection_style::shadow:actionFace;
        std::array<std::uint8_t,4> pixel{color[0],color[1],color[2],255};
        const auto coverage=actionGlyphCoverage(slotMoveGlyph,x,y);
        if (!coverage) return pixel;
        for (std::size_t i=0;i<ink.size();++i)
            pixel[i]=channel(std::lerp(double(pixel[i]),double(ink[i]),coverage));
        return pixel;
    });
}

inline double roundedBoxDistance(Point point,Point center,double halfWidth,double halfHeight,double radius) {
    const auto x=std::abs(point.x-center.x)-halfWidth+radius;
    const auto y=std::abs(point.y-center.y)-halfHeight+radius;
    return std::hypot(std::max(x,0.0),std::max(y,0.0))+std::min(std::max(x,y),0.0)-radius;
}

inline std::shared_ptr<const DecodedImage> selectionActionImage(EditorSelectionAction action,bool locked=false) {
    const bool rotate=action==EditorSelectionAction::Rotate;
    const auto& ink=rotate || locked?editor_selection_style::stroke:inactiveIcon;
    const auto& glyph=rotate?rotationGlyph:(locked?dragLockedGlyph:dragUnlockedGlyph);
    return atlas(itemActionAtlasExtent,itemActionAtlasExtent,[&](double x,double y) {
        constexpr double units=32.0/itemActionAtlasExtent;
        const Point point{x*units,y*units};
        const auto face=rotate?std::hypot(point.x-16,point.y-16)-15.5:
            roundedBoxDistance(point,{16,16},15.5,15.5,6);
        const auto alpha=std::clamp(0.5-face/units,0.0,1.0);
        const auto glyphAlpha=actionGlyphCoverage(glyph,x,y);
        const auto& base=face>-1.2?editor_selection_style::shadow:actionFace;
        const auto blend=[&](std::size_t i) { return channel(std::lerp(double(base[i]),double(ink[i]),glyphAlpha)*alpha); };
        return std::array{blend(0),blend(1),blend(2),channel(255*alpha)};
    });
}

inline std::shared_ptr<const DecodedImage> chipImage(unsigned width,unsigned height,int radius) {
    return atlas(width,height,[=](double x,double y) {
        const auto dx=std::max(0.0,radius-std::min(x,width-x));
        const auto dy=std::max(0.0,radius-std::min(y,height-y));
        const auto alpha=std::clamp(radius+0.5-std::hypot(dx,dy),0.0,1.0);
        return std::array{channel(45*alpha),channel(35*alpha),channel(32*alpha),channel(246*alpha)};
    });
}

} // namespace editor_resize_detail

inline std::optional<EditorResizeHandle> editorSlotItemMoveToggle(const EditorResizeFrame& frame,const Screen& screen,
    std::span<const EditorResizeHandle> occupied={},const EditorResizeFrame* slotFrame=nullptr,
    std::optional<double> halfSizeOverride={}) {
    using namespace editor_resize_detail;
    const auto placement=placeSlotItemAction(frame,slotFrame,screen,occupied,false,halfSizeOverride);
    if (!placement) return {};
    const auto& center=placement->center;
    const auto halfSize=placement->halfSize;
    if (const auto geometry=slotActionGeometry(center,halfSize,screen))
        return EditorResizeHandle{{{},true,true},center,halfSize,*geometry,frame.surface};
    return {};
}

inline std::optional<EditorResizeHandle> editorDragLockToggle(const EditorResizeFrame& frame,const Screen& screen,
    bool locked,std::optional<Point> fixedCenter={}) {
    using namespace editor_resize_detail;
    const auto area=selectionActionArea(screen,fixedCenter.value_or(frame.geometry.center),lockHalfSize);
    if (!area) return {};
    const auto halfSize=area->halfSize;
    const auto& limits=area->limits;
    const auto preferred=fixedCenter?*fixedCenter:Point{frame.geometry.center.x,
        actionFrameBounds(frame).top-halfSize-lockFrameGap*area->scale};
    const Point center{std::clamp(preferred.x,limits.left,limits.right),
        std::clamp(preferred.y,limits.top,limits.bottom)};
    if (const auto geometry=slotActionGeometry(center,halfSize,screen))
        return EditorResizeHandle{{{},false,false,EditorSelectionAction::ToggleDragLock},
            center,halfSize,*geometry,frame.surface,locked};
    return {};
}

inline std::optional<std::array<EditorResizeHandle,2>> editorSlotSelectionActions(const EditorResizeFrame& slot,
    const EditorResizeFrame& item,const Screen& screen,bool locked,std::span<const EditorResizeHandle> occupied={}) {
    using namespace editor_resize_detail;
    const auto placement=placeSlotItemAction(item,&slot,screen,occupied,true);
    if (!placement) return {};
    const auto [center,halfSize,offset]=*placement;
    const Point lockCenter{center.x-offset,center.y},itemCenter{center.x+offset,center.y};
    const auto lockGeometry=slotActionGeometry(lockCenter,halfSize,screen);
    const auto itemGeometry=slotActionGeometry(itemCenter,halfSize,screen);
    if (!lockGeometry || !itemGeometry) return {};
    return std::array{
        EditorResizeHandle{{{},false,false,EditorSelectionAction::ToggleDragLock},
            lockCenter,halfSize,*lockGeometry,slot.surface,locked},
        EditorResizeHandle{{{},true,true},itemCenter,halfSize,*itemGeometry,slot.surface}};
}

inline std::optional<EditorResizeHandle> editorRotationHandle(const EditorResizeFrame& frame,const Screen& screen,
    std::span<const EditorResizeHandle> occupied,std::optional<SceneResizeHandle> draggedEdge={}) {
    using namespace editor_resize_detail;
    const auto& shape=frame.geometry;
    const auto candidate=[&](SceneResizeHandle edge) -> std::optional<EditorResizeHandle> {
        const auto anchor=sceneResizeHandlePoint(shape,edge);
        const auto area=selectionActionArea(screen,anchor,rotationHalfSize);
        if (!area) return {};
        const auto clearance=selectionActionGap*area->scale;
        const auto offset=std::max(frame.padding,double(editor_selection_style::outlineWidth))+area->halfSize+clearance;
        const Point out{edge.x*shape.xAxis.x+edge.y*shape.yAxis.x,edge.x*shape.xAxis.y+edge.y*shape.yAxis.y};
        const Point center{anchor.x+out.x*offset,anchor.y+out.y*offset};
        const auto& limits=area->limits;
        if (!draggedEdge && (center.x<limits.left || center.x>limits.right || center.y<limits.top || center.y>limits.bottom ||
            std::ranges::any_of(occupied,[&](const auto& handle) {
                return overlapsResizeHandle(center,area->halfSize,handle,clearance/2);
            }))) return {};
        if (const auto geometry=slotActionGeometry(center,area->halfSize,screen))
            return EditorResizeHandle{{edge,false,false,EditorSelectionAction::Rotate},
                center,area->halfSize,*geometry,frame.surface};
        return {};
    };
    if (draggedEdge) return candidate(*draggedEdge);
    if (const auto bottom=candidate({0,1})) return bottom;
    const auto right=candidate({1,0});
    const auto left=candidate({-1,0});
    if (!right || !left) return right?right:left;
    const auto lock=std::ranges::find_if(occupied,[](const auto& handle) { return handle.hit.togglesDragLock(); });
    if (lock!=occupied.end()) {
        const auto rightDistance=distanceSquared(right->center,lock->center);
        const auto leftDistance=distanceSquared(left->center,lock->center);
        if (std::abs(rightDistance-leftDistance)>1e-8) return rightDistance>leftDistance?right:left;
    }
    return right->center.x>=left->center.x?right:left;
}

inline std::vector<EditorResizeHandle> editorResizeHandles(const EditorResizeFrame& frame,
    const Screen& screen,SceneResizeAvailability available,bool slotItem=false,
    std::span<const EditorResizeHandle> occupied={}) {
    using namespace editor_resize_detail;
    const auto& shape=frame.geometry;
    const auto* monitor=nearestMonitor(screen,shape.center);
    const auto baseScale=monitor?monitor->dpi/96.0:screen.factor();
    if (!std::isfinite(baseScale) || baseScale<=0) return {};
    // Item handles follow its own outline. Keep the expanded grip area for
    // ordinary frames, including small Slots.
    auto display=shape;
    if (!slotItem) {
        display.width=std::max(display.width+2*frame.padding,8*baseScale);
        display.height=std::max(display.height+2*frame.padding,8*baseScale);
    }
    const auto spacing=std::min(display.width,display.height)/2;
    std::vector<EditorResizeHandle> result;
    result.reserve(slotItem?4:8);
    for (int y=-1;y<=1;++y) for (int x=-1;x<=1;++x) {
        const SceneResizeHandle handle{x,y};
        if ((slotItem && !handle.corner()) || !available.allows(handle)) continue;
        const auto point=sceneResizeHandlePoint(display,handle);
        const auto* at=nearestMonitor(screen,point);
        const auto scale=at?at->dpi/96.0:screen.factor();
        if (!std::isfinite(scale) || scale<=0) continue;
        const auto resizeRadius=handle.corner()?std::min(7*scale,spacing*0.6):std::min(4*scale,spacing*0.4);
        const auto halfSize=resizeRadius*resizeRadiusFactor*(slotItem?itemResizeRadiusFactor:1.0);
        const auto area=workArea(screen,at);
        constexpr double inset=0.5;
        if (area.width()<=2*inset || area.height()<=2*inset) continue;
        const BoundsRect limits{area.left+inset,area.top+inset,area.right-inset,area.bottom-inset};
        const Point visible{std::clamp(point.x,limits.left,limits.right),std::clamp(point.y,limits.top,limits.bottom)};
        if (slotItem && (point.x!=visible.x || point.y!=visible.y)) continue;
        if (std::hypot(point.x-visible.x,point.y-visible.y)>halfSize+frame.padding) continue;
        if (slotItem || !occupied.empty()) {
            const auto margin=2*scale;
            const auto overlaps=[&](const EditorResizeHandle& other) {
                return overlapsResizeHandle(visible,halfSize,other,margin);
            };
            if (std::ranges::any_of(occupied,overlaps) || (slotItem && std::ranges::any_of(result,overlaps))) continue;
        }
        if (const auto geometry=pixelGeometry(visible.x-halfSize,visible.y-halfSize,visible.x+halfSize,visible.y+halfSize,screen))
            result.push_back({{handle,slotItem},visible,halfSize,*geometry,frame.surface});
    }
    return result;
}

inline std::optional<EditorResizeHit> hitEditorResizeHandle(std::span<const EditorResizeHandle> handles,Point point) {
    std::optional<EditorResizeHit> hit;
    double distance=std::numeric_limits<double>::infinity();
    for (const auto& handle:handles) {
        if (!contains(handle.geometry.window,point)) continue;
        const auto next=editor_resize_detail::distanceSquared(handle.center,point);
        const bool inside=handle.hit.squareButton()?editor_resize_detail::insideSquare(handle.center,handle.halfSize,point):
            next<=handle.halfSize*handle.halfSize;
        if (inside && handle.hit.togglesDragLock()) return handle.hit;
        if (inside && next<distance) { hit=handle.hit;distance=next; }
    }
    return hit;
}

class EditorResizeDecorations {
public:
    void append(std::array<std::vector<RenderItem>,sceneSurfaceCount>& items,
        std::array<std::vector<Geometry>,sceneSurfaceCount>& placements,const Screen& screen,
        std::span<const EditorResizeHandle> handles,const std::optional<EditorResizeBadge>& badge,
        const std::optional<EditorResizeFrame>& itemFrame={},bool itemMoveActive=false) {
        const auto appendItem=[&](unsigned surface,RenderItem&& item) {
            item.loadOrder=std::numeric_limits<std::int64_t>::max();
            item.sortingLayer=SortingLayer::InventoryHighlight;
            item.slotDepth=std::numeric_limits<unsigned>::max();
            item.detailTier=DetailPaintTier::Overlay;
            placements.at(surface).push_back(item.geometry);
            items.at(surface).push_back(std::move(item));
        };
        std::uint64_t id=UINT64_MAX;
        if (itemFrame) appendItemFrame(screen,*itemFrame,id,appendItem);
        for (const auto& handle:handles) {
            RenderItem item{id--,handleImage(handle,itemMoveActive),handle.geometry};
            item.part=handlePart;
            appendItem(handle.surface,std::move(item));
        }
        if (badge) appendBadge(screen,*badge,appendItem);
        else clearBadge();
    }

    void clearBadge() noexcept { badgeText_.reset();chip_.reset(); }

private:
    static constexpr unsigned handlePart=67,badgeBackgroundPart=68,badgeTextPart=69;
    static constexpr unsigned itemFramePart=74;

    std::shared_ptr<const DecodedImage> handleImage(const EditorResizeHandle& handle,bool itemMoveActive) {
        using namespace editor_resize_detail;
        if (handle.hit.togglesDragLock()) {
            auto& image=lockImages_[handle.dragLocked];
            if (!image) image=selectionActionImage(EditorSelectionAction::ToggleDragLock,handle.dragLocked);
            return image;
        }
        if (handle.hit.rotatesSelection()) {
            if (!rotationImage_) rotationImage_=selectionActionImage(EditorSelectionAction::Rotate);
            return rotationImage_;
        }
        if (handle.hit.togglesItemMove()) {
            auto& image=moveImages_[itemMoveActive];
            if (!image) image=itemMoveButtonImage(itemMoveActive);
            return image;
        }
        auto& image=handle.hit.slotItem?itemCircle_:circle_;
        if (!image) image=circleImage(handle.hit.slotItem);
        return image;
    }

    template<class Append>
    void appendItemFrame(const Screen& screen,const EditorResizeFrame& value,std::uint64_t& id,Append append) {
        const auto& frame=value.geometry;
        const auto angle=std::atan2(frame.xAxis.y,frame.xAxis.x)*180/std::numbers::pi;
        const auto left=frame.center.x-frame.width/2,top=frame.center.y-frame.height/2;
        const auto right=left+frame.width,bottom=top+frame.height;
        const auto* monitor=editor_resize_detail::nearestMonitor(screen,frame.center);
        const auto half=0.5*(monitor?monitor->dpi/96.0:screen.factor());
        const BoundsRect edges[]{{left,top-half,right,top+half},{left,bottom-half,right,bottom+half},
            {left-half,top,left+half,bottom},{right-half,top,right+half,bottom}};
        if (!itemStroke_) itemStroke_=editor_resize_detail::atlas(1,1,[](double,double) {
            const auto& stroke=editor_resize_detail::itemStroke;
            return std::array<std::uint8_t,4>{stroke[0],stroke[1],stroke[2],255};
        });
        for (const auto& edge:edges)
            if (const auto geometry=rotatedPixelGeometry(edge.left,edge.top,edge.right,edge.bottom,screen,angle,frame.center)) {
                RenderItem item{id--,itemStroke_,*geometry};
                item.part=itemFramePart;
                append(value.surface,std::move(item));
            }
    }

    template<class Append>
    void appendBadge(const Screen& screen,const EditorResizeBadge& value,Append append) {
        if (!std::isfinite(value.width) || !std::isfinite(value.height) || value.width<=0 || value.height<=0) return;
        const auto* monitor=editor_resize_detail::nearestMonitor(screen,value.cursor);
        const auto scale=monitor?monitor->dpi/96.0:screen.factor();
        if (!std::isfinite(scale) || scale<=0) return;
        const auto area=editor_resize_detail::workArea(screen,monitor);
        wchar_t label[128];
        const int length=std::swprintf(label,std::size(label),L"%.0f \u00d7 %.0f px",
            std::max(1.0,value.width),std::max(1.0,value.height));
        if (length<=0) return;
        if (!badgeText_ || badgeText_->value.content!=label) {
            TextComponent text;
            text.content.assign(label,length);
            text.fontSize=13; text.weight=500; text.wrap=false;
            std::wstring error;
            if (FAILED(TextSystem::prepareText(text,badgeText_,error))) return;
        }
        const auto textWidth=badgeText_->width*scale,textHeight=badgeText_->height*scale;
        const auto width=std::ceil(textWidth+20*scale),height=std::ceil(textHeight+10*scale);
        if (width>area.width() || height>area.height()) return;
        const auto place=[](double cursor,double gap,double extent,int start,int end) {
            const auto next=cursor+gap+extent<=end?cursor+gap:cursor-gap-extent;
            return std::clamp(std::round(next),double(start),end-extent);
        };
        const auto left=place(value.cursor.x,14*scale,width,area.left,area.right);
        const auto top=place(value.cursor.y,16*scale,height,area.top,area.bottom);
        const auto background=pixelGeometry(left,top,left+width,top+height,screen);
        const auto textLeft=left+(width-textWidth)/2,textTop=top+(height-textHeight)/2;
        const auto geometry=pixelGeometry(textLeft,textTop,textLeft+textWidth,textTop+textHeight,screen);
        if (!background || !geometry) return;
        const auto radius=static_cast<int>(std::lround(7*scale));
        if (!chip_ || chip_->width!=width || chip_->height!=height || radius!=chipRadius_) {
            chip_=editor_resize_detail::chipImage(static_cast<unsigned>(width),static_cast<unsigned>(height),radius);
            chipRadius_=radius;
        }
        RenderItem chip{UINT64_MAX,chip_,*background};
        chip.part=badgeBackgroundPart;
        append(value.surface,std::move(chip));
        RenderItem text{UINT64_MAX,{},*geometry};
        text.part=badgeTextPart; text.text=badgeText_; text.textRasterScale=scale;
        append(value.surface,std::move(text));
    }

    std::shared_ptr<const DecodedImage> circle_,itemCircle_,itemStroke_,chip_,rotationImage_;
    std::array<std::shared_ptr<const DecodedImage>,2> moveImages_,lockImages_;
    std::shared_ptr<const PreparedText> badgeText_;
    int chipRadius_{};
};
} // namespace hud
