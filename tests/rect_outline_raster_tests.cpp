#include "native/domains/rendering/rect_outline_raster.hpp"
#include "rect_outline_rendering_harness/reference.hpp"
#include <iostream>
#include <string>
#include <vector>

namespace {
unsigned checks{},failures{};
void check(bool value,const std::string& label) {
    ++checks;
    if (!value) { ++failures; if (failures<=25) std::cerr<<"FAIL "<<label<<'\n'; }
}
struct Case { const char* name; hud::RectMaskDescriptor mask; double radius; };
const std::array<std::uint8_t,625>& plane(const hud::RectOutlineRecipe& p,unsigned which) {
    return which==0?p.source:which==1?p.lower:p.upper;
}
double map(const hud::RectOutlineAxis& axis,double value) {
    for (unsigned i=0;i<axis.spanCount;++i) {
        const auto& s=axis.spans[i];
        if (value>=double(s.destinationBegin) && value<double(s.destinationEnd))
            return s.sourceBegin+(value-double(s.destinationBegin))*
                (s.sourceEnd-s.sourceBegin)/double(s.destinationEnd-s.destinationBegin);
    }
    return -1000;
}
double compactLinear(const hud::RectOutlineRaster& raster,unsigned which,double x,double y) {
    const auto sx=map(raster.x,x),sy=map(raster.y,y);
    if (sx<0 || sy<0) return 0;
    const auto& values=plane(raster.recipe,which);
    return rect_reference::linear(sx,sy,[&](std::int64_t i,std::int64_t j) {
        return i>=0 && j>=0 && i<raster.recipe.width && j<raster.recipe.height?
            double(values[std::size_t(j)*25+std::size_t(i)]):0.0;
    });
}
void verify(const Case& test) {
    const auto dilation=hud::makeOutlineDilationPlan(test.radius);
    check(dilation.has_value(),std::string(test.name)+" plan"); if (!dilation) return;
    const auto prepared=hud::makeRectOutlineRasterForDilation(test.mask,*dilation);
    check(prepared.has_value(),std::string(test.name)+" preparation"); if (!prepared) return;
    const auto& r=*prepared; const auto& b=test.mask.unclippedLocalBounds;const auto scale=test.mask.stablePixelsPerLocalUnit;
    const rect_reference::Box box{b.left*scale-r.rasterOriginX,-b.bottom*scale-r.rasterOriginY,
        b.left*scale-r.rasterOriginX+(b.right-b.left)*scale,
        -b.bottom*scale-r.rasterOriginY+(b.bottom-b.top)*scale};
    check(r.recipe.width<=25 && r.recipe.height<=25 && r.x.spanCount<=17 && r.y.spanCount<=17,
        std::string(test.name)+" fixed source/layout bound");
    for (const auto* axis:{&r.x,&r.y}) {
        unsigned next{};
        for (unsigned i=0;i<axis->spanCount;++i) {
            const auto& s=axis->spans[i];
            check(s.sourceBegin==next && s.sourceEnd>s.sourceBegin && s.destinationEnd>s.destinationBegin,
                std::string(test.name)+" contiguous positive mapping");
            if (i) check(s.destinationBegin==axis->spans[i-1].destinationEnd,
                std::string(test.name)+" no layout gap/overlap");
            next=s.sourceEnd;
        }
        check(next==axis->compactSize,std::string(test.name)+" exact compact extent");
    }
    for (unsigned y=0;y<25;++y) for (unsigned x=0;x<25;++x) for (unsigned p=0;p<3;++p) {
        const auto index=y*25+x;
        std::uint8_t expected{};
        if (x<r.recipe.width && y<r.recipe.height && (p!=2 || dilation->fraction>0)) {
            const auto ix=r.x.sampleIndices[x],iy=r.y.sampleIndices[y];
            expected=p==0?rect_reference::pixel(box,ix,iy):rect_reference::dilated(box,ix,iy,
                unsigned(dilation->whole)+(p==2?1:0));
        }
        check(plane(r.recipe,p)[index]==expected,std::string(test.name)+" independent 2D max plane "+
            std::to_string(p)+" sample "+std::to_string(x)+","+std::to_string(y));
    }
    // Reconstruct the ideal LINEAR signal around every actual change of scale.
    // Expected values query the original grid, not the helper's chosen samples.
    if (test.radius<=4) for (unsigned p=0;p<3;++p) {
        if (p==2 && !dilation->fraction) continue;
        for (unsigned yi=0;yi<r.y.spanCount;++yi) for (unsigned xi=0;xi<r.x.spanCount;++xi)
            for (const auto delta:{-0.49,0.0,0.01,0.49,0.5,0.99}) {
                const auto x=double(r.x.spans[xi].destinationBegin)+delta;
                const auto y=double(r.y.spans[yi].destinationBegin)+0.37;
                if (map(r.x,x)<0 || map(r.y,y)<0) continue;
                const auto expected=rect_reference::linear(x,y,[&](std::int64_t i,std::int64_t j) {
                    return double(p==0?rect_reference::pixel(box,i,j):rect_reference::dilated(box,i,j,
                        unsigned(dilation->whole)+(p==2?1:0)));
                });
                check(std::abs(compactLinear(r,p,x,y)-expected)<1e-8,
                    std::string(test.name)+" ideal LINEAR mapping plane "+std::to_string(p));
            }
        // Independently query several positions deep inside every stretched
        // interval, not just the implementation's representative sample.
        for (unsigned yi=0;yi<r.y.spanCount;++yi) for (unsigned xi=0;xi<r.x.spanCount;++xi) {
            const auto& xs=r.x.spans[xi];const auto& ys=r.y.spans[yi];
            for (const auto t:{0.11,0.37,0.73,0.91}) {
                const auto x=double(xs.destinationBegin)+double(xs.destinationEnd-xs.destinationBegin)*t;
                const auto y=double(ys.destinationBegin)+double(ys.destinationEnd-ys.destinationBegin)*(1-t);
                const auto expected=rect_reference::linear(x,y,[&](std::int64_t i,std::int64_t j) {
                    return double(p==0?rect_reference::pixel(box,i,j):rect_reference::dilated(box,i,j,
                        unsigned(dilation->whole)+(p==2?1:0)));
                });
                check(std::abs(compactLinear(r,p,x,y)-expected)<1e-8,
                    std::string(test.name)+" original-grid interior reconstruction "+std::to_string(p));
            }
        }
    }
    std::array<std::uint8_t,2500> bgra;bgra.fill(0xcd);
    check(hud::rectOutlineBgraPlane(r.recipe,hud::RectOutlinePlane::Source,bgra),
        std::string(test.name)+" BGRA expansion accepted");
    for (unsigned i=0;i<625;++i) for (unsigned c=0;c<4;++c)
        check(bgra[i*4+c]==r.recipe.source[i],std::string(test.name)+" premultiplied white/unused zero");
}
}
int main() {
    using namespace hud;
    const std::vector<Case> cases{
        {"Q-product-once",{{0,-0.097,0.1,0},1},0.25},
        {"single tiny cell",{{0.2,-0.3,0.3,-0.1},1},0.125},
        {"opposite partial edges",{{0.9,-0.5,1.5,0},1},0.7},
        {"negative phase",{{-3.37,-2.81,4.21,1.19},1},2.25},
        {"zero radius",{{-0.5,-3,4,2},1},0},
        {"integer radius",{{0,-4,5,0},1},2},
        {"float fraction becomes one",{{0.17,-3.4,4.63,0.2},1},std::nextafter(1.0,0.0)},
        {"DPI 144 resolved once",{{-1.13,-2.11,3.25,2.6},1.5},1.17},
        {"long constant interiors",{{0.19,-500.63,1000.27,0.11},1},3.5},
        {"tiny size at large local offset",{{1.0e12+0.25,-1.0e12-0.75,1.0e12+0.5,-1.0e12-0.5},1},0.37},
        {"large radius past 49",{{0.1,-3.9,4.7,0.2},1},51.75},
        {"r49 boundary",{{-0.31,-2.3,2.29,1.8},1},49.0}
    };
    for (const auto& test:cases) verify(test);
    check(rect_reference::pixel({0,0,0.1,0.097},0,0)==2,"independent Q product-order control");
    const auto a=makeRectOutlineRaster({{0,-50,100,0},1},2);
    const auto b=makeRectOutlineRaster({{0,-50,200,0},1},2);
    check(a && b && a->spec.dilation.radiusExact==1 && b->spec.dilation.radiusExact==1,
        "100x50 to 200x50 keeps short-axis 2 percent radius 1");
    check(a && b && a->recipe==b->recipe && a->x!=b->x,"same bake recipe but changed destination layout");
    for (const auto width:{1.0e5,1.0e9,1.0e14}) {
        const auto value=makeRectOutlineRaster({{0,-width,width,0},1},32);
        check(value && value->recipe.width<=25 && value->recipe.height<=25 &&
            value->x.spanCount*value->y.spanCount<=289,"normal large extent/radius keeps finite compact backing");
    }
    check(!makeOutlineDilationPlan(-1) && !makeOutlineDilationPlan(std::numeric_limits<double>::infinity()) &&
        !makeOutlineDilationPlan(std::numeric_limits<double>::quiet_NaN()),"invalid radius rejected");
    check(!makeRectOutlineRaster({{0,-1,1,0},0},2) && !makeRectOutlineRaster({{1,-1,0,0},1},2),
        "invalid dimensions/scale rejected");
    auto broken=*makeOutlineDilationPlan(1.5);broken.whole=3;
    check(!makeRectOutlineRasterForDilation({{0,-1,1,0},1},broken),"inconsistent dilation identity rejected");
    check(!makeRectOutlineRaster({{0,-1.0e30,1.0e30,0},1},2),"unrepresentable integer extent rejected without allocation");
    constexpr std::int64_t hugeIndex=std::int64_t(1)<<54;
    check(rectOutlineCoverage1D(double(hugeIndex),double(hugeIndex+4),hugeIndex+1)==1 &&
        rectOutlineCoverage1D(double(hugeIndex),double(hugeIndex+4),hugeIndex+3)==1,
        "integer source cells above double unit precision retain full coverage");
    std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';
    return failures?1:0;
}
