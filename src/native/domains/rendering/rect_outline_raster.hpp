#pragma once
#include "core/bounds.hpp"
#include "outline_dilation_plan.hpp"
#include <array>
#include <cstddef>
#include <span>

namespace hud {
// Renderer-only input. It is neither an image asset nor a scene component.
// Bounds use scene-local +Y up; the stable scale is raster pixels per local
// unit, unlike an image's decoded-source-pixel raster scale.
struct RectMaskDescriptor {
    BoundsRect unclippedLocalBounds;
    double stablePixelsPerLocalUnit{1};
    bool operator==(const RectMaskDescriptor&) const = default;
};

inline constexpr unsigned rectOutlineGuard=2;
inline constexpr unsigned rectOutlineMaximumSide=25;
inline constexpr unsigned rectOutlineMaximumAxisSpans=17;
inline constexpr unsigned rectOutlineMaximumPieces=
    rectOutlineMaximumAxisSpans*rectOutlineMaximumAxisSpans;
inline constexpr std::size_t rectOutlinePlaneCapacity=
    rectOutlineMaximumSide*rectOutlineMaximumSide;
using RectOutlineIndex=std::int64_t;

struct RectOutlineSpan {
    unsigned sourceBegin{},sourceEnd{}; // Compact pixel boundaries.
    RectOutlineIndex destinationBegin{},destinationEnd{}; // Original grid.
    bool operator==(const RectOutlineSpan&) const = default;
};

struct RectOutlineAxis {
    double maskBegin{},maskEnd{}; // Rebased continuous source rectangle.
    std::array<RectOutlineSpan,rectOutlineMaximumAxisSpans> spans{};
    std::array<RectOutlineIndex,rectOutlineMaximumSide> sampleIndices{};
    unsigned spanCount{},compactSize{};
    bool operator==(const RectOutlineAxis&) const = default;
};

struct RectOutlineFullSpec {
    RectMaskDescriptor mask;
    OutlineDilationPlan dilation;
    double width{},height{};
    bool operator==(const RectOutlineFullSpec&) const = default;
};

// Only these bounded alpha fields and f affect the common ring compositor.
// RGB/output format belong to its owner. No uncompressed dimensions or pose
// enter recipe identity. Alpha rows always have stride 25; unused cells are 0.
struct RectOutlineRecipe {
    unsigned width{},height{};
    float fraction{};
    std::array<std::uint8_t,rectOutlinePlaneCapacity> source{},lower{},upper{};
    bool operator==(const RectOutlineRecipe&) const = default;
};

struct RectOutlineRaster {
    RectOutlineFullSpec spec;
    RectOutlineRecipe recipe;
    RectOutlineAxis x,y;
    // Pivot-relative original raster origins, not screen/world translation.
    // Each axis's integer destination/sample indices are relative to these.
    double rasterOriginX{},rasterOriginY{};
    // Exact logical output canvas. Output pixel (0,0) is this original-grid
    // index; native content must retain that static offset under its parent.
    // These are not rounded allocation-capacity buckets or world coordinates.
    RectOutlineIndex domainFirstX{},domainFirstY{};
    std::uint64_t fullWidth{},fullHeight{};
    RectOutlineIndex domainLastX() const { return domainFirstX+static_cast<RectOutlineIndex>(fullWidth); }
    RectOutlineIndex domainLastY() const { return domainFirstY+static_cast<RectOutlineIndex>(fullHeight); }
};

namespace rect_outline_detail {
struct Coverage {
    RectOutlineIndex begin{},end{};
    double first{},last{},single{};
    double at(RectOutlineIndex index) const {
        if (index<begin || index>=end) return 0;
        if (end-begin==1) return single;
        if (index==begin) return first;
        if (index==end-1) return last;
        return 1;
    }
    double dilated(RectOutlineIndex index,std::uint64_t radius) const {
        const auto n=static_cast<RectOutlineIndex>(radius);
        const auto lo=index<(std::numeric_limits<RectOutlineIndex>::min)()+n?
            (std::numeric_limits<RectOutlineIndex>::min)():index-n;
        const auto hi=index>(std::numeric_limits<RectOutlineIndex>::max)()-n?
            (std::numeric_limits<RectOutlineIndex>::max)():index+n;
        // Unit-cell rectangle coverage is unimodal. Its peak is at floor(left)
        // or ceil(left), including a subpixel rectangle without an opaque cell.
        const auto a=std::clamp(begin,lo,hi);
        const auto b=std::clamp(begin+(first<1?1:0),lo,hi);
        return std::max(at(a),at(b));
    }
};

inline std::optional<Coverage> coverage(double left,double right) {
    constexpr auto limit=RectOutlineIndex(maximumOutlineDilationWhole);
    if (!std::isfinite(left) || !std::isfinite(right) || right<=left ||
        left<=-double(limit) || right>=double(limit)) return {};
    const auto floorLeft=std::floor(left),ceilRight=std::ceil(right);
    const auto first=static_cast<RectOutlineIndex>(floorLeft);
    const auto end=static_cast<RectOutlineIndex>(ceilRight);
    if (end<=first) return {};
    const auto rightFraction=right-std::floor(right);
    return Coverage{first,end,1-(left-floorLeft),rightFraction>0?rightFraction:1,
        std::clamp(right-left,0.0,1.0)};
}

inline std::optional<RectOutlineAxis> axis(double left,double right,
    std::uint64_t whole,bool upper) {
    const auto source=coverage(left,right);
    if (!source || whole>=maximumOutlineDilationWhole) return {};
    std::array<RectOutlineIndex,12> cuts{};
    unsigned count{};
    const auto addShape=[&](std::uint64_t radius) {
        const auto n=static_cast<RectOutlineIndex>(radius);
        const auto begin=source->begin-n,end=source->end+n;
        cuts[count++]=begin; cuts[count++]=begin+1;
        cuts[count++]=end-1; cuts[count++]=end;
    };
    addShape(0);
    if (whole) addShape(whole);
    if (upper) {
        // Dn and Dn+1 share two endpoints. Deduplicate before adding guards.
        std::array<RectOutlineIndex,4> extra{};
        const auto n=static_cast<RectOutlineIndex>(whole+1);
        extra={source->begin-n,source->begin-n+1,source->end+n-1,source->end+n};
        for (const auto value:extra) {
            if (std::find(cuts.begin(),cuts.begin()+count,value)==cuts.begin()+count)
                cuts[count++]=value;
        }
    }
    std::sort(cuts.begin(),cuts.begin()+count);
    count=unsigned(std::unique(cuts.begin(),cuts.begin()+count)-cuts.begin());
    if (count>10) return {};
    const auto first=cuts[0]-rectOutlineGuard,last=cuts[count-1]+rectOutlineGuard;
    cuts[count++]=first;cuts[count++]=last;
    std::sort(cuts.begin(),cuts.begin()+count);

    RectOutlineAxis result; result.maskBegin=left;result.maskEnd=right;
    const auto append=[&](RectOutlineIndex begin,RectOutlineIndex end,
        bool stretch) -> bool {
        const auto length=stretch?RectOutlineIndex(1):end-begin;
        if (length<=0 || length>rectOutlineMaximumSide ||
            result.compactSize+unsigned(length)>rectOutlineMaximumSide) return false;
        const auto start=result.compactSize;
        const auto previous=result.spanCount?&result.spans[result.spanCount-1]:nullptr;
        const bool merge=previous && end-begin==length &&
            previous->destinationEnd-previous->destinationBegin==
                RectOutlineIndex(previous->sourceEnd-previous->sourceBegin) &&
            previous->sourceEnd==start && previous->destinationEnd==begin;
        if (!merge && result.spanCount>=rectOutlineMaximumAxisSpans) return false;
        for (RectOutlineIndex i=0;i<length;++i)
            result.sampleIndices[result.compactSize++]=begin+i;
        // Adjacent unit-affine ranges have exactly the same mapping. Merge
        // their visual cores without changing any compact sample or recipe.
        if (merge) {
            previous->sourceEnd=result.compactSize;previous->destinationEnd=end;
        } else result.spans[result.spanCount++]={start,result.compactSize,begin,end};
        return true;
    };
    for (unsigned i=1;i<count;++i) {
        const auto begin=cuts[i-1],end=cuts[i];
        const auto length=end-begin;
        if (length<=2*rectOutlineGuard+1) {
            if (!append(begin,end,false)) return {};
        } else {
            if (!append(begin,begin+rectOutlineGuard,false) ||
                !append(begin+rectOutlineGuard,end-rectOutlineGuard,true) ||
                !append(end-rectOutlineGuard,end,false)) return {};
        }
    }
    return result;
}
}

inline std::uint8_t rectOutlineAlphaByte(double alpha) {
    if (!(alpha>0)) return 0;
    if (alpha>=1) return 255;
    // Quantize only the final product, nearest with half ties up.
    return static_cast<std::uint8_t>(std::floor(alpha*255.0+0.5));
}

inline double rectOutlineCoverage1D(double left,double right,RectOutlineIndex index) {
    const auto value=rect_outline_detail::coverage(left,right);
    return value?value->at(index):0;
}

inline std::optional<RectOutlineRaster> makeRectOutlineRasterForDilation(
    const RectMaskDescriptor& descriptor,const OutlineDilationPlan& dilation) {
    const auto checked=makeOutlineDilationPlan(dilation.radiusExact);
    if (!checked || *checked!=dilation) return {};
    const auto& b=descriptor.unclippedLocalBounds;
    const auto scale=descriptor.stablePixelsPerLocalUnit;
    if (!std::isfinite(b.left) || !std::isfinite(b.top) || !std::isfinite(b.right) ||
        !std::isfinite(b.bottom) || b.right<=b.left || b.bottom<=b.top ||
        !std::isfinite(scale) || scale<=0) return {};
    const auto width=(b.right-b.left)*scale,height=(b.bottom-b.top)*scale;
    const auto left=b.left*scale,top=-b.bottom*scale;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(width) ||
        !std::isfinite(height) || width<=0 || height<=0) return {};
    const auto originX=std::floor(left),originY=std::floor(top);
    const auto xBegin=left-originX,yBegin=top-originY;
    // Rebase before adding W/H. A large pivot offset cannot erase a tiny box.
    const auto x=rect_outline_detail::axis(xBegin,xBegin+width,dilation.whole,dilation.fraction>0);
    const auto y=rect_outline_detail::axis(yBegin,yBegin+height,dilation.whole,dilation.fraction>0);
    if (!x || !y) return {};
    const auto cx=rect_outline_detail::coverage(x->maskBegin,x->maskEnd);
    const auto cy=rect_outline_detail::coverage(y->maskBegin,y->maskEnd);
    if (!cx || !cy) return {};
    RectOutlineRaster result;
    result.spec={descriptor,dilation,width,height};result.x=*x;result.y=*y;
    result.rasterOriginX=originX;result.rasterOriginY=originY;
    const auto padding=static_cast<RectOutlineIndex>(dilation.ceiling()+rectOutlineGuard);
    result.domainFirstX=cx->begin-padding;result.domainFirstY=cy->begin-padding;
    result.fullWidth=static_cast<std::uint64_t>(cx->end-cx->begin)+2*std::uint64_t(padding);
    result.fullHeight=static_cast<std::uint64_t>(cy->end-cy->begin)+2*std::uint64_t(padding);
    auto& recipe=result.recipe;recipe.width=x->compactSize;recipe.height=y->compactSize;
    recipe.fraction=dilation.fraction;
    for (unsigned iy=0;iy<recipe.height;++iy) for (unsigned ix=0;ix<recipe.width;++ix) {
        const auto i=x->sampleIndices[ix],j=y->sampleIndices[iy];
        const auto index=iy*rectOutlineMaximumSide+ix;
        recipe.source[index]=rectOutlineAlphaByte(cx->at(i)*cy->at(j));
        recipe.lower[index]=rectOutlineAlphaByte(cx->dilated(i,dilation.whole)*cy->dilated(j,dilation.whole));
        if (dilation.fraction>0)
            recipe.upper[index]=rectOutlineAlphaByte(cx->dilated(i,dilation.whole+1)*cy->dilated(j,dilation.whole+1));
    }
    return result;
}

inline std::optional<RectOutlineRaster> makeRectOutlineRaster(
    const RectMaskDescriptor& descriptor,double percent) {
    const auto& b=descriptor.unclippedLocalBounds;
    const auto scale=descriptor.stablePixelsPerLocalUnit;
    const auto dilation=relativeOutlineDilation(percent,(b.right-b.left)*scale,(b.bottom-b.top)*scale);
    return dilation?makeRectOutlineRasterForDilation(descriptor,*dilation):std::nullopt;
}

enum class RectOutlinePlane { Source,Lower,Upper };

inline bool rectOutlineBgraPlane(const RectOutlineRecipe& recipe,
    RectOutlinePlane plane,std::span<std::uint8_t> target) {
    if (target.size()<rectOutlinePlaneCapacity*4 || !recipe.width || !recipe.height ||
        recipe.width>rectOutlineMaximumSide || recipe.height>rectOutlineMaximumSide) return false;
    const auto& alpha=plane==RectOutlinePlane::Source?recipe.source:
        plane==RectOutlinePlane::Lower?recipe.lower:recipe.upper;
    // Upload the whole fixed-capacity bitmap, including cleared unused cells.
    // A shrunk valid rectangle can never expose pixels from an older recipe.
    for (std::size_t i=0;i<rectOutlinePlaneCapacity;++i)
        for (unsigned channel=0;channel<4;++channel) target[i*4+channel]=alpha[i];
    return true;
}
}
