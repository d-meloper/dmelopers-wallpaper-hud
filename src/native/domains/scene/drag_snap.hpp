#pragma once
#include "core/bounds.hpp"
#include "native/domains/rendering/rectangle.hpp"
#include <algorithm>
#include <numeric>
#include <span>
#include <tuple>
#include <vector>

namespace hud {
struct DragSnapGuideLine {
    double coordinate{},first{},last{}; // Physical pixels. Ends follow the tangent axis.
    bool spansMovingBounds{};
    bool operator==(const DragSnapGuideLine&) const = default;
};

struct DragSnapResult {
    Point offset{}; // Physical pixels, X-right and Y-down.
    std::optional<DragSnapGuideLine> x,y;
    std::optional<BoundsRect> movingBounds;
};

enum class DragSnapMode { None, Grid, Align };
inline DragSnapMode dragSnapMode(bool shiftDown,bool alwaysSnap) {
    return shiftDown?DragSnapMode::Align:alwaysSnap?DragSnapMode::Grid:DragSnapMode::None;
}

inline Point dragSnapCentre(BoundsRect bounds) {
    return {std::midpoint(bounds.left,bounds.right),std::midpoint(bounds.top,bounds.bottom)};
}
inline bool validDragSnapBounds(BoundsRect bounds) {
    return std::isfinite(bounds.left) && std::isfinite(bounds.top) && std::isfinite(bounds.right) &&
        std::isfinite(bounds.bottom) && bounds.left<=bounds.right && bounds.top<=bounds.bottom;
}
inline bool dragSnapVisibleOn(BoundsRect bounds,PixelRect viewport) {
    return validDragSnapBounds(bounds) && bounds.width()>0 && bounds.height()>0 &&
        bounds.left<viewport.right && viewport.left<bounds.right &&
        bounds.top<viewport.bottom && viewport.top<bounds.bottom;
}

struct DragSnapCandidate {
    ObjectId id{};
    BoundsRect bounds;
    ObjectId logicalId{};
};

namespace drag_snap_detail {
struct AcceptAllCandidates {
    bool operator()(ObjectId,ObjectId) const noexcept { return true; }
};
}

class DragSnapCandidates {
public:
    void replace(std::span<const DragSnapCandidate> candidates) {
        x_.clear();y_.clear();
        x_.reserve(candidates.size());y_.reserve(candidates.size());
        for (const auto& candidate:candidates) {
            const auto bounds=candidate.bounds;
            if (!validDragSnapBounds(bounds) || bounds.width()<=0 || bounds.height()<=0) continue;
            const auto centre=dragSnapCentre(bounds);
            x_.push_back({centre.x,bounds.top,bounds.bottom,candidate.id,candidate.logicalId});
            y_.push_back({centre.y,bounds.left,bounds.right,candidate.id,candidate.logicalId});
        }
        const auto less=[](const Line& left,const Line& right) {
            return std::tie(left.coordinate,left.id,left.logicalId,left.first,left.last)<
                std::tie(right.coordinate,right.id,right.logicalId,right.first,right.last);
        };
        std::ranges::sort(x_,less);
        std::ranges::sort(y_,less);
    }

    template<class Accept=drag_snap_detail::AcceptAllCandidates>
    std::optional<DragSnapGuideLine> nearest(bool x,double centre,double first,double last,
        double captureDistance,double tangentDistance,const Accept& accept={}) const {
        const auto& lines=x?x_:y_;
        auto candidate=std::ranges::lower_bound(lines,centre-captureDistance,{},&Line::coordinate);
        std::optional<std::tuple<double,double,ObjectId,ObjectId>> best;
        std::optional<DragSnapGuideLine> result;
        for (;candidate!=lines.end() && candidate->coordinate<=centre+captureDistance;++candidate) {
            const auto gap=std::max({0.0,candidate->first-last,first-candidate->last});
            if (gap>tangentDistance) continue;
            const auto score=std::tuple{std::abs(candidate->coordinate-centre),gap,candidate->id,candidate->logicalId};
            if ((best && *best<=score) || !accept(candidate->id,candidate->logicalId)) continue;
            best=score;
            result=DragSnapGuideLine{candidate->coordinate,candidate->first,candidate->last,true};
        }
        return result;
    }

private:
    struct Line {
        double coordinate,first,last;
        ObjectId id,logicalId;
    };
    std::vector<Line> x_,y_;
};

namespace drag_snap_detail {
inline bool validViewport(const Screen& viewport) {
    return viewport.pixels.width()>0 && viewport.pixels.height()>0 &&
        std::isfinite(viewport.factor()) && viewport.factor()>0;
}
}

// Both axes use the raw proposal. OS DIPs deliberately exclude the
// responsive layout scale. Grid quantization has no guide.
template<class Accept=drag_snap_detail::AcceptAllCandidates>
inline DragSnapResult evaluateDragSnap(BoundsRect moving,const Screen& viewport,DragSnapMode mode,
    const DragSnapCandidates* candidates=nullptr,const Accept& accept={}) {
    if (mode==DragSnapMode::None || !drag_snap_detail::validViewport(viewport) || !validDragSnapBounds(moving)) return {};
    const auto centre=dragSnapCentre(moving);
    const auto factor=viewport.factor();
    const auto& pixels=viewport.pixels;
    const Point origin{std::midpoint(double(pixels.left),double(pixels.right)),
        std::midpoint(double(pixels.top),double(pixels.bottom))};
    DragSnapResult result;
    const auto axis=[&](bool x,double raw,double first,double last,double screenCentre,
        double screenFirst,double screenLast,std::optional<DragSnapGuideLine>& guide) {
        if (mode==DragSnapMode::Align) {
            if (candidates) guide=candidates->nearest(x,raw,first,last,12*factor,160*factor,accept);
            if (!guide && std::abs(screenCentre-raw)<=32*factor)
                guide=DragSnapGuideLine{screenCentre,screenFirst,screenLast};
            if (guide) return guide->coordinate-raw;
        }
        const auto step=4*factor;
        const auto snapped=screenCentre+std::round((raw-screenCentre)/step)*step;
        return std::isfinite(snapped)?snapped-raw:0.0;
    };
    result.offset.x=axis(true,centre.x,moving.top,moving.bottom,origin.x,pixels.top,pixels.bottom,result.x);
    result.offset.y=axis(false,centre.y,moving.left,moving.right,origin.y,pixels.left,pixels.right,result.y);
    if (result.x || result.y) result.movingBounds=moving;
    return result;
}

inline DragSnapResult slotCentreDragSnap(Point raw,Point target,BoundsRect displayedSlot,const Screen& viewport) {
    DragSnapResult result;
    if (!drag_snap_detail::validViewport(viewport) || !validDragSnapBounds(displayedSlot) ||
        !std::isfinite(raw.x) || !std::isfinite(raw.y)) return result;
    const auto capture=12*viewport.factor();
    if (std::abs(target.x-raw.x)<=capture) {
        result.x=DragSnapGuideLine{target.x,displayedSlot.top,displayedSlot.bottom};
        result.offset.x=target.x-raw.x;
    }
    if (std::abs(target.y-raw.y)<=capture) {
        result.y=DragSnapGuideLine{target.y,displayedSlot.left,displayedSlot.right};
        result.offset.y=target.y-raw.y;
    }
    return result;
}

inline void retainDragSnapGuides(DragSnapResult& snap,Point centre,double tolerance=0.00001) {
    const auto check=[tolerance](auto& guide,double actual) {
        if (guide && (!std::isfinite(actual) || std::abs(actual-guide->coordinate)>tolerance)) guide.reset();
    };
    check(snap.x,centre.x);
    check(snap.y,centre.y);
}

inline DragSnapResult constrainDragSnap(DragSnapResult snap,Point constrainedCentre,double tolerance=0.00001,
    std::optional<BoundsRect> actualMoving={}) {
    retainDragSnapGuides(snap,constrainedCentre,tolerance);
    if (!actualMoving && snap.movingBounds) {
        const auto bounds=*snap.movingBounds;
        const auto raw=dragSnapCentre(bounds);
        const Point delta{constrainedCentre.x-raw.x,constrainedCentre.y-raw.y};
        actualMoving=BoundsRect{bounds.left+delta.x,bounds.top+delta.y,bounds.right+delta.x,bounds.bottom+delta.y};
    }
    if (actualMoving && validDragSnapBounds(*actualMoving)) {
        const auto extend=[](auto& guide,double first,double last) {
            if (!guide || !guide->spansMovingBounds) return;
            guide->first=std::min(guide->first,first);
            guide->last=std::max(guide->last,last);
        };
        extend(snap.x,actualMoving->top,actualMoving->bottom);
        extend(snap.y,actualMoving->left,actualMoving->right);
    }
    return snap;
}

struct DragSnapGuides {
    ObjectId owner{};
    ObjectPosition position{ObjectPosition::Desktop};
    std::wstring monitorId;
    std::optional<DragSnapGuideLine> x,y;
    bool behindDesktopIcons{};
};

inline constexpr unsigned verticalDragSnapGuidePart=78,horizontalDragSnapGuidePart=79;

inline std::optional<bool> dragSnapShiftEdge(bool dragging,bool previous,bool down,bool repeat) noexcept {
    if (!dragging || repeat || previous==down) return {};
    return down;
}

// Render-only decorations. The caller appends them to the gesture's Position
// layer and never includes these strips in scene input or selection regions.
inline std::vector<RenderItem> dragSnapGuideItems(const DragSnapGuides& guides,const Screen& screen) {
    if (!guides.x && !guides.y) return {};
    const auto viewport=screen.forMonitor(guides.monitorId);
    const auto thickness=viewport.factor(); // One OS DIP on this monitor.
    const auto renderFactor=viewport.renderFactor();
    if (viewport.pixels.width()<=0 || viewport.pixels.height()<=0 ||
        !std::isfinite(thickness) || thickness<=0 || !std::isfinite(renderFactor) || renderFactor<=0) return {};
    const auto& pixels=viewport.pixels;
    std::vector<RenderItem> result;
    result.reserve(2);
    std::shared_ptr<const DecodedImage> pixel;
    const auto append=[&](double left,double top,double right,double bottom,unsigned part) {
        const auto placement=pixelGeometry(std::max(left,double(pixels.left)),std::max(top,double(pixels.top)),
            std::min(right,double(pixels.right)),std::min(bottom,double(pixels.bottom)),viewport);
        if (!placement) return;
        if (!pixel) pixel=rectanglePixel(0x50d8ff);
        RenderItem item{guides.owner,pixel,*placement,0,std::numeric_limits<std::int64_t>::max(),std::nullopt,part};
        item.sortingLayer=SortingLayer::InventoryHighlight;
        item.detailTier=DetailPaintTier::Overlay;
        result.push_back(std::move(item));
    };
    if (const auto& line=guides.x)
        append(line->coordinate-thickness/2,line->first,line->coordinate+thickness/2,line->last,verticalDragSnapGuidePart);
    if (const auto& line=guides.y)
        append(line->first,line->coordinate-thickness/2,line->last,line->coordinate+thickness/2,horizontalDragSnapGuidePart);
    return result;
}
}
