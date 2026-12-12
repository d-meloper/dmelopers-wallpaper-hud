#pragma once
#include "object.hpp"
#include <span>

namespace hud {
// Numeric min/max coordinates. Local rectangles use Y-up scene coordinates;
// physical rectangles use the ordinary Y-down screen coordinate system.
struct BoundsRect {
    double left{},top{},right{},bottom{};
    double width() const { return right-left; }
    double height() const { return bottom-top; }
    bool operator==(const BoundsRect&) const = default;
};
inline std::optional<BoundsRect> unionBounds(std::optional<BoundsRect> a,std::optional<BoundsRect> b) {
    if (!a) return b;
    if (!b) return a;
    return BoundsRect{std::min(a->left,b->left),std::min(a->top,b->top),
        std::max(a->right,b->right),std::max(a->bottom,b->bottom)};
}
inline BoundsRect transformBounds(BoundsRect bounds,const Object& transform) {
    if (std::remainder(transform.rotation,360.0)==0)
        return {transform.x+bounds.left*transform.scale,transform.y+bounds.top*transform.scale,
            transform.x+bounds.right*transform.scale,transform.y+bounds.bottom*transform.scale};
    BoundsRect result{std::numeric_limits<double>::infinity(),std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()};
    for (const auto x:{bounds.left,bounds.right}) for (const auto y:{bounds.top,bounds.bottom}) {
        const auto rotated=rotateScenePoint({x*transform.scale,y*transform.scale},transform.rotation);
        result.left=std::min(result.left,transform.x+rotated.x);
        result.right=std::max(result.right,transform.x+rotated.x);
        result.top=std::min(result.top,transform.y+rotated.y);
        result.bottom=std::max(result.bottom,transform.y+rotated.y);
    }
    return result;
}
struct SubtreeBounds {
    std::optional<BoundsRect> plain,outlined;
    double outlineWidth{};
    bool operator==(const SubtreeBounds&) const = default;
};
inline SubtreeBounds unionBounds(const SubtreeBounds& a,const SubtreeBounds& b) {
    return {unionBounds(a.plain,b.plain),unionBounds(a.outlined,b.outlined),std::max(a.outlineWidth,b.outlineWidth)};
}
inline SubtreeBounds transformBounds(const SubtreeBounds& bounds,const Object& transform) {
    if (!transform.active) return {};
    return {bounds.plain?std::optional(transformBounds(*bounds.plain,transform)):std::nullopt,
        bounds.outlined?std::optional(transformBounds(*bounds.outlined,transform)):std::nullopt,bounds.outlineWidth};
}

// A parent's own contribution and each direct child occupy one stable leaf.
// Updating one child changes only a logarithmic path; unchanged parent extrema
// stop propagation before unrelated siblings or descendants are visited.
class BoundsIndex {
public:
    void reset(std::size_t count) {
        base_=1; while (base_<count) base_*=2;
        tree_.assign(base_*2,{});
    }
    bool set(std::size_t slot,const SubtreeBounds& value) {
        auto index=base_+slot;
        if (tree_[index]==value) return false;
        const auto previous=tree_[1]; tree_[index]=value;
        while ((index/=2)!=0) tree_[index]=unionBounds(tree_[index*2],tree_[index*2+1]);
        return tree_[1]!=previous;
    }
    const SubtreeBounds& bounds() const { return tree_[1]; }
private:
    std::size_t base_{1};
    std::vector<SubtreeBounds> tree_{2};
};

inline std::optional<BoundsRect> boundsInPixels(const SubtreeBounds& bounds,const Object& pose,
    const Screen& screen,double outlineWidth=2) {
    const auto viewport=screen.forMonitor(pose.monitorId);
    const auto center=viewport.toPixels({pose.x,pose.y});
    const auto factor=pose.scale*viewport.layoutFactor();
    if (!std::isfinite(factor) || factor<=0 || !std::isfinite(center.x) || !std::isfinite(center.y)) return {};
    const auto physical=[&](BoundsRect local,double padding) {
        const auto rotated=transformBounds(local,Object{.scale=1.0,.rotation=pose.rotation});
        return BoundsRect{center.x+rotated.left*factor-padding,center.y-rotated.bottom*factor-padding,
            center.x+rotated.right*factor+padding,center.y-rotated.top*factor+padding};
    };
    const auto padding=std::ceil((bounds.outlineWidth>0?bounds.outlineWidth:outlineWidth)*viewport.factor());
    const auto result=unionBounds(bounds.plain?std::optional(physical(*bounds.plain,0)):std::nullopt,
        bounds.outlined?std::optional(physical(*bounds.outlined,padding)):std::nullopt);
    if (result && (!std::isfinite(result->left) || !std::isfinite(result->top) ||
        !std::isfinite(result->right) || !std::isfinite(result->bottom))) return {};
    return result;
}
inline Point clampBoundsOffset(BoundsRect bounds,PixelRect workArea) {
    const auto axis=[](double begin,double end,double allowedBegin,double allowedEnd) {
        if (end-begin>allowedEnd-allowedBegin) return (allowedBegin+allowedEnd-begin-end)/2;
        return std::clamp(0.0,allowedBegin-begin,allowedEnd-end);
    };
    return {axis(bounds.left,bounds.right,workArea.left,workArea.right),
        axis(bounds.top,bounds.bottom,workArea.top,workArea.bottom)};
}
inline Point clampBoundsOffset(BoundsRect bounds,BoundsRect allowed) {
    const auto axis=[](double begin,double end,double allowedBegin,double allowedEnd) {
        if (end-begin>allowedEnd-allowedBegin) return (allowedBegin+allowedEnd-begin-end)/2;
        return std::clamp(0.0,allowedBegin-begin,allowedEnd-end);
    };
    return {axis(bounds.left,bounds.right,allowed.left,allowed.right),
        axis(bounds.top,bounds.bottom,allowed.top,allowed.bottom)};
}
// Fit one transient surface within its viewport without changing scene placement.
inline Point fitDisplayBounds(Point origin,BoundsRect local,BoundsRect viewport,double margin) {
    const BoundsRect allowed{viewport.left+margin,viewport.top+margin,viewport.right-margin,viewport.bottom-margin};
    const auto adjustment=clampBoundsOffset({origin.x+local.left,origin.y+local.top,
        origin.x+local.right,origin.y+local.bottom},allowed);
    return {origin.x+adjustment.x,origin.y+adjustment.y};
}

}
