#pragma once
#include "core/object.hpp"

#include <array>

namespace hud {

// Geometry stores unrotated edges. Polygon clipping uses physical pixels.
struct PixelPolygon {
    std::array<Point,12> vertices{};
    std::size_t count{};

    void clip(bool xAxis,double boundary,bool keepHigher) {
        if (!count) return;
        const auto axis=[xAxis](Point point) {return xAxis?point.x:point.y;};
        const auto inside=[&](double value) {return keepHigher?value>=boundary:value<=boundary;};
        PixelPolygon result;
        auto previous=vertices[count-1];
        for (std::size_t i=0;i<count;++i) {
            const auto next=vertices[i];
            const auto before=axis(previous),after=axis(next);
            if (inside(before)!=inside(after) && before!=boundary && after!=boundary) {
                const auto t=(boundary-before)/(after-before);
                result.vertices[result.count++]=xAxis?Point{boundary,std::lerp(previous.y,next.y,t)}:
                    Point{std::lerp(previous.x,next.x,t),boundary};
            }
            if (inside(after)) result.vertices[result.count++]=next;
            previous=next;
        }
        *this=result;
    }

    void clip(double left,double top,double right,double bottom) {
        clip(true,left,true);
        clip(true,right,false);
        clip(false,top,true);
        clip(false,bottom,false);
    }
};

inline PixelPolygon geometryPolygon(const Geometry& geometry,double factor) {
    const auto left=geometry.window.left+geometry.left*factor,top=geometry.window.top+geometry.top*factor;
    const auto right=geometry.window.left+geometry.right*factor,bottom=geometry.window.top+geometry.bottom*factor;
    PixelPolygon result{{Point{left,top},Point{right,top},Point{right,bottom},Point{left,bottom}},4};
    const auto pivot=geometry.pivotPixels;
    for (std::size_t i=0;i<result.count;++i) {
        auto& point=result.vertices[i];
        const auto delta=unrotateScenePoint({point.x-pivot.x,point.y-pivot.y},geometry.rotation);
        point={pivot.x+delta.x,pivot.y+delta.y};
    }
    return result;
}

struct PixelGeometryOverlap {
    double area{};
    Point sample{};
};

inline std::optional<PixelGeometryOverlap> overlapGeometry(const Geometry& first,const Geometry& second,
    double factor) {
    const PixelRect bounds{std::max(first.window.left,second.window.left),std::max(first.window.top,second.window.top),
        std::min(first.window.right,second.window.right),std::min(first.window.bottom,second.window.bottom)};
    if (bounds.width()<=0 || bounds.height()<=0) return {};
    auto polygon=geometryPolygon(first,factor);
    polygon.clip(bounds.left,bounds.top,bounds.right,bounds.bottom);

    // Clip the first body in the second body's frame so the result respects
    // rotation and excludes edge-only contact.
    const auto pivot=second.pivotPixels;
    for (std::size_t i=0;i<polygon.count;++i) {
        auto& point=polygon.vertices[i];
        point=rotateScenePoint({point.x-pivot.x,point.y-pivot.y},second.rotation);
    }
    const auto left=second.window.left+second.left*factor-pivot.x;
    const auto top=second.window.top+second.top*factor-pivot.y;
    const auto right=second.window.left+second.right*factor-pivot.x;
    const auto bottom=second.window.top+second.bottom*factor-pivot.y;
    polygon.clip(left,top,right,bottom);
    if (polygon.count<3) return {};

    const auto origin=polygon.vertices[0];
    double twiceArea=0;
    Point mean=origin;
    for (std::size_t i=1;i<polygon.count;++i) {
        const auto a=polygon.vertices[i];
        const auto b=polygon.vertices[(i+1)%polygon.count];
        twiceArea+=(a.x-origin.x)*(b.y-origin.y)-(a.y-origin.y)*(b.x-origin.x);
        mean.x+=a.x; mean.y+=a.y;
    }
    const auto area=std::abs(twiceArea)*.5;
    if (area<=1e-8) return {};
    const auto offset=unrotateScenePoint({mean.x/polygon.count,mean.y/polygon.count},second.rotation);
    return PixelGeometryOverlap{area,{pivot.x+offset.x,pivot.y+offset.y}};
}

} // namespace hud
