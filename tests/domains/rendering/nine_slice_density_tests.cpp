#include "native/domains/rendering/image_nine_slice_layout.hpp"
#include <d2d1_1helper.h>
#if defined(HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER)
#include HUD_IMAGE_PIXEL_PLACEMENT_BASELINE_HEADER
#else
#include "native/domains/rendering/image_pixel_placement.hpp"
#endif
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void requireCuts(const std::array<double,4>& actual,const std::array<double,4>& expected,
    const char* message) {
    require(actual==expected,message);
}

void checkUserPanel(double density,const std::array<double,4>& expectedX,
    const std::array<double,4>& expectedY) {
    const hud::ImageNineSlice slice{true,150,140,150,140,density};
    const auto layout=hud::imageNineSliceLayout(slice,314,314,400,90,1,1);
    require(layout.has_value(),"314x314 panel layout failed");
    requireCuts(layout->x.source,{0,150,164,314},"horizontal source cuts changed");
    requireCuts(layout->y.source,{0,140,174,314},"vertical source cuts changed");
    requireCuts(layout->x.destination,expectedX,"horizontal border density changed");
    requireCuts(layout->y.destination,expectedY,"vertical border density changed");
    for (const auto& axis:{layout->x,layout->y})
        for (unsigned cut=0;cut<4;++cut)
            require(axis.map(axis.source[cut])==axis.destination[cut],
                "source seam does not map to its shared output cut");
}

void checkFitShorterAxis() {
    using hud::ImageNineSliceBorderMode;
    const hud::ImageNineSlice bubble{true,120,119,120,119,1.0,ImageNineSliceBorderMode::FitShorterAxis};
    const auto check=[&](const hud::ImageNineSlice& slice,double width,double height,double borderScale,
        const std::array<double,4>& expectedX,const std::array<double,4>& expectedY) {
        const auto layout=hud::imageNineSliceLayout(slice,242,240,width,height,borderScale,borderScale);
        require(layout.has_value(),"fit-shorter-axis bubble layout failed");
        requireCuts(layout->x.source,{0,120,122,242},"bubble horizontal source cuts changed");
        requireCuts(layout->y.source,{0,119,121,240},"bubble vertical source cuts changed");
        requireCuts(layout->x.destination,expectedX,"bubble horizontal output cuts changed");
        requireCuts(layout->y.destination,expectedY,"bubble vertical output cuts changed");
    };
    check(bubble,242,240,1,{0,120,122,242},{0,119,121,240});
    check(bubble,484,480,1,{0,240,244,484},{0,238,242,480});
    check(bubble,720,480,1,{0,240,480,720},{0,238,242,480});
    check(bubble,484,630,1,{0,240,244,484},{0,238,392,630});
    check(bubble,968,960,2,{0,480,488,968},{0,476,484,960});
    auto density=bubble;
    density.borderDensity=2;
    check(density,484,480,1,{0,120,364,484},{0,119,361,480});
    density.borderDensity=0;
    check(density,484,480,1,{0,242,242,484},{0,240,240,480});
}

void checkAlignedSlotSkinGrid() {
    const hud::ImageNineSlice clear{true,120,119,120,119};
    const hud::ImageNineSlice rainbow{true,112,110,112,110};
    const auto layout=hud::matchImageNineSliceGrid(rainbow,226,222,clear,242,240);
    require(layout.has_value(),"align a rainbow skin to its differently sized clear skin");
    requireCuts(layout->x.source,{0,112,114,226},"rainbow source centre is two pixels wide");
    requireCuts(layout->y.source,{0,110,112,222},"rainbow source centre is two pixels tall");
    requireCuts(layout->x.destination,{0,120,122,242},"prepared skin follows the clear horizontal grid");
    requireCuts(layout->y.destination,{0,119,121,240},"prepared skin follows the clear vertical grid");
}

bool closeEnough(double a,double b,double tolerance=0.0002) { return std::abs(a-b)<=tolerance; }
constexpr double panelWidth=400.375,panelHeight=90.625;

hud::RenderItem presentationPanel(double dpi,double progress,bool outline=false,
    hud::ImageFilterMode filter=hud::ImageFilterMode::Smooth) {
    auto image=std::make_shared<hud::DecodedImage>();image->width=image->height=314;
    hud::RenderItem item{};item.id=1;item.image=std::move(image);
    item.geometry.window={-1600,-900,1600,900};
    item.geometry.left=110.25;item.geometry.top=80.25;
    item.geometry.right=item.geometry.left+panelWidth*progress;
    item.geometry.bottom=item.geometry.top+panelHeight*progress;
    item.outlineRasterScale={panelWidth*(dpi/96)/314,panelHeight*(dpi/96)/314};
    item.shadowRasterScale=dpi/96;
    item.nineSlice={true,150,140,150,140,0.8};item.filterMode=filter;
    if (outline) item.outline=hud::OutlineStyle{};
    return item;
}

void checkPresentationRaster(double dpi,bool outline) {
    constexpr std::array<double,3> progress{0.2,0.5,1};
    std::array<hud::ImagePixelPlacement,3> placements;
    std::array<hud::RenderItem,3> items;
    for (unsigned i=0;i<progress.size();++i) {
        items[i]=presentationPanel(dpi,progress[i],outline);
        placements[i]=hud::imagePixelPlacement(items[i],dpi);
        const auto& p=placements[i];
        std::cout<<std::setprecision(9)<<"nine-raster dpi="<<dpi<<" outline="<<outline
            <<" presentation="<<progress[i]<<" raster="<<std::ceil(314*double(p.rasterX))
            <<'x'<<std::ceil(314*double(p.rasterY))<<" ratio="<<p.presentationX<<','<<p.presentationY<<'\n';
    }
    const auto& stable=placements.back();
    for (unsigned i=0;i<progress.size();++i) {
        const auto& p=placements[i];const auto& item=items[i];
        require(p.rasterized,"smooth nine-slice lost its raster path");
        require(p.rasterX==stable.rasterX && p.rasterY==stable.rasterY,
            "transient nine-slice baked a reduced-resolution raster instead of the stable logical raster");
        require(closeEnough(p.presentationX,progress[i]) && closeEnough(p.presentationY,progress[i]),
            "nine-slice display-to-raster ratio did not retain the presentation scale");
        const auto matrix=hud::imagePixelMatrix(item,p,item.geometry.window);
        require(closeEnough(matrix._11,progress[i]) && closeEnough(matrix._22,progress[i]),
            "nine-slice visual matrix does not apply presentation scale once");
        require(closeEnough(matrix._31+item.geometry.window.left+p.padding*matrix._11,p.left) &&
            closeEnough(matrix._32+item.geometry.window.top+p.padding*matrix._22,p.top),
            "stable-raster padding moved the visible image origin");
        const auto paint=hud::imagePixelPaintBounds(item,item.geometry.window,dpi);
        const auto width=panelWidth*(dpi/96)*progress[i],height=panelHeight*(dpi/96)*progress[i];
        const auto pad=p.radius*progress[i];
        require(paint && closeEnough(paint->left,std::floor(p.left-pad)) &&
            closeEnough(paint->top,std::floor(p.top-pad)) && closeEnough(paint->right,std::ceil(p.left+width+pad)) &&
            closeEnough(paint->bottom,std::ceil(p.top+height+pad)),
            "nine-slice paint bounds no longer match displayed size and outline padding");
        const auto layout=hud::imageNineSliceLayout(item.nineSlice,314,314,
            314*double(p.rasterX),314*double(p.rasterY),item.shadowRasterScale,item.shadowRasterScale);
        const auto finalLayout=hud::imageNineSliceLayout(item.nineSlice,314,314,
            314*double(stable.rasterX),314*double(stable.rasterY),item.shadowRasterScale,item.shadowRasterScale);
        require(layout && finalLayout && layout->x.destination==finalLayout->x.destination &&
            layout->y.destination==finalLayout->y.destination,"nine-slice border layout changes during presentation");
        auto cropped=item;cropped.cropLeft=0.25;cropped.cropTop=0.2;cropped.cropRight=0.1;
        const auto cropPaint=hud::imagePixelPaintBounds(cropped,item.geometry.window,dpi);
        require(cropPaint && cropPaint->left==std::floor(p.left+width*cropped.cropLeft) &&
            cropPaint->top==std::floor(p.top+height*cropped.cropTop) &&
            cropPaint->right==std::ceil(p.left+width*(1-cropped.cropRight)),
            "nine-slice cropped paint bounds changed with stable raster resolution");
    }
}

void checkNearestAndBudget() {
    auto nearest=presentationPanel(144,0.2,false,hud::ImageFilterMode::Nearest);
    const auto p=hud::imagePixelPlacement(nearest,144);
    require(!p.rasterized && p.padding==0,"nearest bare nine-slice no longer uses its direct source path");
    const auto matrix=hud::imagePixelMatrix(nearest,p,nearest.geometry.window);
    require(matrix._11==1 && matrix._22==1,"nearest direct nine-slice matrix policy changed");
    auto large=presentationPanel(96,0.2);large.outlineRasterScale={3000.0/314,100.0/314};
    large.geometry.right=large.geometry.left+600;large.geometry.bottom=large.geometry.top+20;
    const auto bounded=hud::imagePixelPlacement(large,96);
    require(!bounded.rasterized && bounded.padding==0 && bounded.presentationX==1 && bounded.presentationY==1,
        "oversized bare nine-slice raster bypassed the existing 2048 texture budget");
}

void checkSettledEndpoint(double dpi,double targetLeft,double targetTop,bool nineSlice) {
    const auto factor=dpi/96;
    const auto fullWidth=panelWidth*factor,fullHeight=panelHeight*factor;
    const hud::Point pivot{targetLeft+fullWidth/2,targetTop+fullHeight/2};
    auto initial=presentationPanel(dpi,0.2),final=presentationPanel(dpi,1);
    initial.nineSlice.enabled=final.nineSlice.enabled=nineSlice;
    const auto setPose=[&](hud::RenderItem& item,double scale) {
        item.geometry.left=(pivot.x-fullWidth*scale/2-item.geometry.window.left)/factor;
        item.geometry.top=(pivot.y-fullHeight*scale/2-item.geometry.window.top)/factor;
        item.geometry.right=item.geometry.left+panelWidth*scale;
        item.geometry.bottom=item.geometry.top+panelHeight*scale;
    };
    setPose(initial,0.2);setPose(final,1);
    const hud::ImagePixelSnapTarget goal{final.geometry.window.left+final.geometry.left*factor,
        final.geometry.window.top+final.geometry.top*factor,
        float((final.geometry.right-final.geometry.left)*factor/314),
        float((final.geometry.bottom-final.geometry.top)*factor/314)};
    initial.pixelSnapTarget=goal;
    const auto before=hud::imagePixelPlacement(initial,dpi),settled=hud::imagePixelPlacement(final,dpi);
    const auto first=hud::imagePixelMatrix(initial,before,initial.geometry.window);
    const auto fresh=hud::imagePixelMatrix(final,settled,final.geometry.window);
    const auto grow=D2D1::Matrix3x2F::Scale(5,5,D2D1::Point2F(
        float(pivot.x-initial.geometry.window.left),float(pivot.y-initial.geometry.window.top)));
    const auto cached=D2D1::Matrix3x2F(first._11,first._12,first._21,first._22,first._31,first._32)*grow;
    std::cout<<"settle dpi="<<dpi<<" nineSlice="<<nineSlice<<" origin="<<targetLeft<<','<<targetTop
        <<" cachedMinusFresh="<<cached._31-fresh._31<<','<<cached._32-fresh._32<<'\n';
    require(closeEnough(cached._11,fresh._11) && closeEnough(cached._22,fresh._22) &&
        closeEnough(cached._31,fresh._31,0.002) && closeEnough(cached._32,fresh._32,0.002),
        "retained 20-to-100 percent scale endpoint jumps when fresh static pixel placement resumes");
    auto hintedFinal=final;hintedFinal.pixelSnapTarget=goal;
    const auto staticHint=hud::imagePixelPlacement(hintedFinal,dpi);
    require(staticHint.left==settled.left && staticHint.top==settled.top,
        "target-based snapping changed static smooth pixel placement");
    initial.filterMode=hud::ImageFilterMode::Nearest;
    const auto nearest=hud::imagePixelPlacement(initial,dpi);
    const auto rawLeft=initial.geometry.window.left+initial.geometry.left*factor;
    const auto rawTop=initial.geometry.window.top+initial.geometry.top*factor;
    require(nearest.left==std::floor(rawLeft+0.5) && nearest.top==std::floor(rawTop+0.5),
        "target hint changed explicit Nearest/pixel-grid tie policy");
}
}

int main() {
    try {
        // Source 314x314, margins 150/140/150/140, object 400x90.
        // The short height first gives a common 9/28 fit. Density 0.5 must
        // then widen the horizontal corners even though height is still full.
        checkUserPanel(0.5,{0,96,304,400},{0,45,45,90});
        checkUserPanel(1.0,{0,48,352,400},{0,45,45,90});
        checkUserPanel(2.0,{0,24,376,400},{0,23,68,90});
        checkFitShorterAxis();
        checkAlignedSlotSkinGrid();

        const hud::ImageNineSlice normal{true,150,140,150,140,1.0};
        const auto large=hud::imageNineSliceLayout(normal,314,314,800,600,1,1);
        require(large.has_value(),"unconstrained panel layout failed");
        requireCuts(large->x.destination,{0,150,650,800},"large panel horizontal corners changed");
        requireCuts(large->y.destination,{0,140,460,600},"large panel vertical corners changed");

        const auto smallPanel=hud::imageNineSliceLayout(normal,314,314,90,90,1,1);
        require(smallPanel.has_value(),"small panel layout failed");
        requireCuts(smallPanel->x.destination,{0,45,45,90},"small panel horizontal fit changed");
        requireCuts(smallPanel->y.destination,{0,42,48,90},"small panel common corner fit changed");

        const auto twiceDpi=hud::imageNineSliceLayout(normal,314,314,800,180,2,2);
        require(twiceDpi.has_value(),"uniform world/DPI scale layout failed");
        requireCuts(twiceDpi->x.destination,{0,96,704,800},"world/DPI horizontal corner scale changed");
        requireCuts(twiceDpi->y.destination,{0,90,90,180},"world/DPI vertical corner scale changed");

        const hud::ImageNineSlice noMargins{true,0,0,0,0,0.5};
        const auto center=hud::imageNineSliceLayout(noMargins,314,314,400,90,1,1);
        require(center.has_value(),"zero-margin panel layout failed");
        requireCuts(center->x.destination,{0,0,400,400},"zero horizontal margins added a border");
        requireCuts(center->y.destination,{0,0,90,90},"zero vertical margins added a border");

        for (const auto dpi:{96.0,144.0,192.0}) {
            checkPresentationRaster(dpi,false);checkPresentationRaster(dpi,true);
        }
        checkNearestAndBudget();
        for (const auto dpi:{96.0,144.0,192.0})for(const bool slice:{false,true}) {
            checkSettledEndpoint(dpi,160.0625,235.0375,slice);
            checkSettledEndpoint(dpi,-320.5,-100.5,slice);
            checkSettledEndpoint(dpi,100.5,125.5,slice);
        }

        std::cout<<"nine-slice density regression passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr<<"FAIL: "<<error.what()<<'\n';
        return 1;
    }
}
