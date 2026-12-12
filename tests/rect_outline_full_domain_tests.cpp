#include "native/domains/rendering/rect_outline_raster.hpp"
#include "rect_outline_rendering_harness/reference.hpp"
#include <array>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace {
unsigned checks{}, failures{};
void check(bool condition,const std::string& label) {
    ++checks;if(!condition){++failures;std::cerr<<"FAIL "<<label<<'\n';}
}
std::uint8_t mapped(const hud::RectOutlineRaster& raster,unsigned plane,
    std::int64_t originalX,std::int64_t originalY) {
    const auto index=[](const hud::RectOutlineAxis& axis,std::int64_t original) -> int {
        for(unsigned i=0;i<axis.spanCount;++i) {
            const auto& span=axis.spans[i];
            if(original<span.destinationBegin || original>=span.destinationEnd)continue;
            const auto destinationLength=span.destinationEnd-span.destinationBegin;
            const auto sourceLength=span.sourceEnd-span.sourceBegin;
            // Integer pixel-center sampling of the proposed unrotated NN bake.
            // This does not call the product's peak/coverage or cut builder.
            const auto twiceCenter=2*(original-span.destinationBegin)+1;
            return int(span.sourceBegin+(twiceCenter*sourceLength)/(2*destinationLength));
        }
        return -1;
    };
    const auto x=index(raster.x,originalX),y=index(raster.y,originalY);
    if(x<0 || y<0)return 0;
    const auto& values=plane==0?raster.recipe.source:plane==1?raster.recipe.lower:raster.recipe.upper;
    return values[unsigned(y)*25+unsigned(x)];
}
struct Case {const char* name;hud::RectMaskDescriptor descriptor;double radius;};
void verify(const Case& test) {
    const auto dilation=hud::makeOutlineDilationPlan(test.radius);
    const auto raster=dilation?hud::makeRectOutlineRasterForDilation(test.descriptor,*dilation):std::nullopt;
    check(bool(raster),std::string(test.name)+" admitted");if(!raster)return;
    const auto& b=test.descriptor.unclippedLocalBounds;const auto scale=test.descriptor.stablePixelsPerLocalUnit;
    const auto rawLeft=b.left*scale,rawTop=-b.bottom*scale;
    const auto originX=std::floor(rawLeft),originY=std::floor(rawTop);
    const rect_reference::Box box{rawLeft-originX,rawTop-originY,
        rawLeft-originX+(b.right-b.left)*scale,rawTop-originY+(b.bottom-b.top)*scale};
    const auto padding=std::int64_t(std::ceil(test.radius))+2;
    const auto firstX=std::int64_t(std::floor(box.left))-padding;
    const auto firstY=std::int64_t(std::floor(box.top))-padding;
    const auto endX=std::int64_t(std::ceil(box.right))+padding;
    const auto endY=std::int64_t(std::ceil(box.bottom))+padding;
    check(raster->domainFirstX==firstX && raster->domainFirstY==firstY,
        std::string(test.name)+" source zero maps to independent full-domain first pixel");
    check(raster->domainLastX()==endX && raster->domainLastY()==endY &&
        raster->fullWidth==std::uint64_t(endX-firstX) && raster->fullHeight==std::uint64_t(endY-firstY),
        std::string(test.name)+" exact finite full extent includes double-radius ceiling and g2");
    check(raster->rasterOriginX==originX && raster->rasterOriginY==originY,
        std::string(test.name)+" original integer placement origin is separate");
    check(dilation->ceiling()==std::uint64_t(std::ceil(test.radius)),
        std::string(test.name)+" ceiling uses original double rather than rounded float fraction");
    for(auto y=firstY;y<endY;++y)for(auto x=firstX;x<endX;++x) {
        check(mapped(*raster,0,x,y)==rect_reference::pixel(box,x,y),
            std::string(test.name)+" full-domain source field");
        check(mapped(*raster,1,x,y)==rect_reference::dilated(box,x,y,unsigned(dilation->whole)),
            std::string(test.name)+" full-domain lower field");
        if(dilation->fraction>0)
            check(mapped(*raster,2,x,y)==rect_reference::dilated(box,x,y,unsigned(dilation->whole)+1),
                std::string(test.name)+" full-domain upper field");
    }
    // The new final-domain padding may be larger than the aux domain when a
    // positive double fraction underflows to float zero; these cells are zero.
    check(mapped(*raster,0,firstX,firstY)==0 && mapped(*raster,1,endX-1,endY-1)==0,
        std::string(test.name)+" guarded outer corners remain transparent");
}
}
int main() {
    const std::array cases{
        Case{"tiny overlap",{{.9,-.5,1.5,0},1},.7},
        Case{"negative original phase",{{-3.37,-2.81,4.21,1.19},1},2.25},
        Case{"fraction rounds to one",{{.17,-3.4,4.63,.2},1},std::nextafter(1.0,0.0)},
        Case{"positive radius fraction underflows",{{.1,-1.3,2.2,.2},1},std::numeric_limits<double>::denorm_min()},
        Case{"integer radius",{{0,-4,5,0},1},2},
        Case{"zero radius",{{-.5,-3,4,2},1},0},
        Case{"DPI resolved once",{{-1.13,-2.11,3.25,2.6},1.5},1.17},
        Case{"integer-translated local bounds",{{100.17,96.6,104.63,100.2},1},2.25}
    };
    for(const auto& test:cases)verify(test);
    const auto a=hud::makeRectOutlineRaster({{0,-50,100,0},1},2);
    const auto b=hud::makeRectOutlineRaster({{0,-50,200,0},1},2);
    check(a && b && a->recipe==b->recipe && a->fullWidth!=b->fullWidth && a->fullHeight==b->fullHeight,
        "same aux recipe does not imply same final raster extent");
    std::cout<<"FULL_DOMAIN_CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
