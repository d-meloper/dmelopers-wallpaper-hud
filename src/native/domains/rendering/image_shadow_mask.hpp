#pragma once
#include "image_resample.hpp"
#include <new>

namespace hud {
struct ImageShadowMask {
    std::vector<std::uint8_t> pixels;
    unsigned width{},height{};
    int left{},top{};
};
// Shared by the composition raster and Desktop alpha regions. The input has
// already been cropped/resampled, so transparent source padding is not a floor.
inline void retainImageFloorContour(std::vector<std::uint8_t>& pixels,unsigned width,unsigned height,double effectScale,
    const ImageFloorShadowOptions& options) {
    if (options.thicknessDip==0) {std::fill(pixels.begin(),pixels.end(),std::uint8_t{});return;}
    std::vector<unsigned> lowest(width,height);
    unsigned top=height,bottom{};
    const auto threshold=std::clamp(options.alphaThreshold,0.0,1.0)*255;
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
        if (const auto alpha=pixels[(std::size_t(y)*width+x)*4+3];alpha && alpha>=threshold) {
            top=std::min(top,y);bottom=std::max(bottom,y);lowest[x]=y;
        }
    if (top==height) {std::fill(pixels.begin(),pixels.end(),std::uint8_t{});return;}
    const auto contactRows=std::max(1u,static_cast<unsigned>(std::ceil((bottom-top+1)*std::clamp(options.contactFraction,0.0,1.0))));
    const auto contactTop=bottom+1-contactRows;
    const auto thickness=static_cast<unsigned>(std::clamp(std::ceil(options.thicknessDip*effectScale),1.0,double(height)));
    for (unsigned x=0;x<width;++x) {
        const auto end=lowest[x];
        const auto start=end==height?height:std::max(contactTop,end+1>thickness?end+1-thickness:0u);
        for (unsigned y=0;y<height;++y) {
            auto* pixel=pixels.data()+(std::size_t(y)*width+x)*4;
            pixel[0]=pixel[1]=pixel[2]=0;
            if (end==height || end<contactTop || y<start || y>end || pixel[3]<threshold) pixel[3]=0;
        }
    }
}

// A sliding maximum along parallel digital lines sweeps the contact alpha into
// a solid shadow. Every output pixel is visited a constant number of times;
// distance does not add repeated stamps, blur passes or darker overlaps.
inline HRESULT extendImageFloorShadow(ImageShadowMask& mask,double dx,double dy) {
    if (!std::isfinite(dx) || !std::isfinite(dy)) return E_INVALIDARG;
    if (dx==0 && dy==0) return S_OK;
    const auto left=std::floor(std::min(0.0,dx))-1,top=std::floor(std::min(0.0,dy))-1;
    const auto right=mask.width+std::ceil(std::max(0.0,dx))+1;
    const auto bottom=mask.height+std::ceil(std::max(0.0,dy))+1;
    if (right-left>2048 || bottom-top>2048) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    ImageShadowMask swept;
    swept.width=static_cast<unsigned>(right-left);swept.height=static_cast<unsigned>(bottom-top);
    swept.left=static_cast<int>(left);swept.top=static_cast<int>(top);
    swept.pixels.resize(std::size_t(swept.width)*swept.height*4);
    const bool xMajor=std::abs(dx)>=std::abs(dy);
    const auto majorCount=xMajor?swept.width:swept.height,minorCount=xMajor?swept.height:swept.width;
    const auto majorOrigin=xMajor?swept.left:swept.top,minorOrigin=xMajor?swept.top:swept.left;
    const auto majorOffset=xMajor?dx:dy;
    const auto slope=(xMajor?dy:dx)/majorOffset;
    const auto window=static_cast<unsigned>(std::ceil(std::abs(majorOffset)));
    std::vector<int> phase(majorCount);
    for (unsigned major=0;major<majorCount;++major)
        phase[major]=static_cast<int>(std::floor((majorOrigin+static_cast<int>(major))*slope));
    const auto [lowPhase,highPhase]=std::minmax_element(phase.begin(),phase.end());
    const auto firstLine=minorOrigin-*highPhase;
    const auto lineCount=minorCount+static_cast<unsigned>(*highPhase-*lowPhase);
    std::vector<unsigned> first(lineCount,majorCount),last(lineCount);
    // Find the occupied interval of each line without scanning empty corners.
    for (unsigned major=0;major<majorCount;++major) {
        const auto base=static_cast<unsigned>(minorOrigin-phase[major]-firstLine);
        for (unsigned minor=0;minor<minorCount;++minor) {
            const auto line=base+minor;
            if (first[line]==majorCount) first[line]=major;
            last[line]=major;
        }
    }
    std::vector<unsigned> queueIndex(majorCount);
    std::vector<std::uint8_t> queueAlpha(majorCount);
    for (unsigned line=0;line<lineCount;++line) {
        if (first[line]==majorCount) continue;
        unsigned head{},tail{};
        const auto count=last[line]-first[line]+1;
        for (unsigned step=0;step<count;++step) {
            const auto major=majorOffset>0?first[line]+step:last[line]-step;
            const auto globalMajor=majorOrigin+static_cast<int>(major);
            const auto globalMinor=firstLine+static_cast<int>(line)+phase[major];
            const auto x=xMajor?globalMajor:globalMinor,y=xMajor?globalMinor:globalMajor;
            const auto alpha=x>=0 && y>=0 && x<static_cast<int>(mask.width) && y<static_cast<int>(mask.height)?
                mask.pixels[(std::size_t(y)*mask.width+static_cast<unsigned>(x))*4+3]:std::uint8_t{};
            if (alpha) {
                while (head<tail && queueAlpha[tail-1]<=alpha) --tail;
                queueIndex[tail]=step;queueAlpha[tail++]=alpha;
            }
            while (head<tail && step-queueIndex[head]>window) ++head;
            const auto minor=static_cast<unsigned>(globalMinor-minorOrigin);
            const auto outputX=xMajor?major:minor,outputY=xMajor?minor:major;
            if (head<tail) swept.pixels[(std::size_t(outputY)*swept.width+outputX)*4+3]=queueAlpha[head];
        }
    }
    mask=std::move(swept);
    return S_OK;
}

inline HRESULT imageShadowMaskPixels(const RenderItem& item,const ImageShadowRaster& raster,
    ImageShadowMask& mask) try {
    if (!item.image || !item.shadow.valid() || !raster.width || !raster.height ||
        !std::isfinite(raster.effectScale) || raster.effectScale<=0) return E_INVALIDARG;
    const auto& image=*item.image;
    const auto rw=raster.width,rh=raster.height;
    mask.width=rw;mask.height=rh;mask.left=mask.top=0;
    auto& canonical=mask.pixels;
    const auto code=item.nineSlice.enabled?
        imageNineSliceRasterPixels(image,item.nineSlice,rw,rh,raster.effectScale,item.filterMode,canonical):
        imageRasterPixels(image,item.frame,rw,rh,raster.scaleX,raster.scaleY,item.filterMode,canonical,&item.image,
            item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,item.detailSceneOwned);
    if (FAILED(code)) return code;
    const auto cropLeft=item.nineSlice.enabled?imageRasterEdge(rw*item.cropLeft,1):imageRasterEdge(image.width*item.cropLeft,raster.scaleX);
    const auto cropRight=item.nineSlice.enabled?imageRasterEdge(rw*(1-item.cropRight),1):imageRasterEdge(image.width*(1-item.cropRight),raster.scaleX);
    const auto cropTop=item.nineSlice.enabled?imageRasterEdge(rh*item.cropTop,1):imageRasterEdge(image.height*item.cropTop,raster.scaleY);
    const auto cropBottom=item.nineSlice.enabled?imageRasterEdge(rh*(1-item.cropBottom),1):imageRasterEdge(image.height*(1-item.cropBottom),raster.scaleY);
    for (unsigned y=0;y<rh;++y) {
        auto* row=canonical.data()+std::size_t(y)*rw*4;
        if (y<cropTop || y>=cropBottom) std::fill_n(row,std::size_t(rw)*4,std::uint8_t{});
        else {
            std::fill_n(row,std::size_t(std::min(cropLeft,double(rw)))*4,std::uint8_t{});
            if (cropRight<rw) std::fill(row+std::size_t(cropRight)*4,row+std::size_t(rw)*4,std::uint8_t{});
        }
    }
    // Only effect preparation touches pixels. Primary image/GIF rasters remain
    // shared; reflect this temporary cropped alpha before lighting/floor detection.
    const auto stride=std::size_t(rw)*4;
    if (item.flipY) for (unsigned y=0;y<rh/2;++y)
        std::swap_ranges(canonical.data()+std::size_t(y)*stride,
            canonical.data()+std::size_t(y+1)*stride,canonical.data()+std::size_t(rh-1-y)*stride);
    if (item.flipX) for (unsigned y=0;y<rh;++y) for (unsigned x=0;x<rw/2;++x)
        for (unsigned channel=0;channel<4;++channel)
            std::swap(canonical[std::size_t(y)*stride+x*4+channel],
                canonical[std::size_t(y)*stride+(rw-1-x)*4+channel]);
    if (item.shadow.type==ImageShadowType::Floor) {
        retainImageFloorContour(canonical,rw,rh,raster.effectScale,item.shadow.floor);
        if (!item.shadow.floor.fill) return S_OK;
        const auto angle=item.shadow.angleRadians();
        return extendImageFloorShadow(mask,item.shadow.distance*std::cos(angle)*raster.effectScale,
            item.shadow.distance*std::sin(angle)*raster.effectScale);
    }
    return S_OK;
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
}
