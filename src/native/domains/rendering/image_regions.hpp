#pragma once
#include "renderer.hpp"
#include "image_pixel_placement.hpp"
#include "image_resample.hpp"
#include "image_shadow_mask.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <tuple>
#include <utility>

namespace hud {
// Native child-window clipping must exclude transparent pixels, otherwise the
// shell cannot paint its selection rectangle behind the image's empty margins.
// Bitmap masks are shared by asset/frame and hold only weak asset references.
// Text composition surfaces use the renderer's clipped paint bounds.
class ImageRegions {
public:
    template<class Contains> void discardInactive(Contains&& active) {
        std::erase_if(cache_,[&](const auto& entry) { return !active(entry.first); });
        imageMipCache.discardInactive(active);
    }
    void collect(std::uint64_t workspaceEpoch=0,std::uint64_t detailScene=0) {
        const auto scope=std::pair{workspaceEpoch,detailScene};
        if (detailScope_!=scope) {
            detailScope_=scope;
            imageMipCache.discardDetail();
            for (auto& [_,entry]:cache_) {
                const auto detailOnly=[](const auto& mask) {return mask.second.detailOnly;};
                std::erase_if(entry.frames,detailOnly);
                std::erase_if(entry.scaled,detailOnly);
            }
        }
        imageMipCache.collectExpired();
        std::erase_if(cache_,[](const auto& entry) {
            return entry.second.owner.expired() || (entry.second.frames.empty() && entry.second.scaled.empty());
        });
        scaledBytes_=0;
        scaledEntries_=0;
        for (const auto& [_,entry]:cache_)
            for (const auto& [__,mask]:entry.scaled) {
                scaledBytes_+=scaledCharge(mask);
                ++scaledEntries_;
            }
        trimScaled();
    }
    void append(const RenderItem& item,PixelRect bounds,double dpi,std::vector<PixelRect>& output,
        const RectOutlinePaint* rectPaint=nullptr) {
        const auto first=output.size();
        bool alreadyRotated=false;
        appendUnrotated(item,bounds,dpi,output,alreadyRotated,rectPaint);
        if (item.text || alreadyRotated || std::remainder(item.geometry.rotation,360.0)==0) return;
        const auto angle=std::remainder(item.geometry.rotation,360.0)*3.14159265358979323846/180;
        const auto cosine=std::cos(angle),sine=std::sin(angle);
        const auto pivotX=item.geometry.pivotPixels.x-bounds.left;
        const auto pivotY=item.geometry.pivotPixels.y-bounds.top;
        auto write=first;
        for (auto i=first;i<output.size();++i) {
            const auto rect=output[i];
            double left=std::numeric_limits<double>::infinity(),top=left,right=-left,bottom=-left;
            for (const auto x:{double(rect.left),double(rect.right)})
                for (const auto y:{double(rect.top),double(rect.bottom)}) {
                    const auto dx=x-pivotX,dy=y-pivotY;
                    const auto rx=pivotX+cosine*dx-sine*dy,ry=pivotY+sine*dx+cosine*dy;
                    left=std::min(left,rx);top=std::min(top,ry);
                    right=std::max(right,rx);bottom=std::max(bottom,ry);
                }
            const PixelRect rotatedRect{int(std::clamp(std::floor(left),0.0,double(bounds.width()))),
                int(std::clamp(std::floor(top),0.0,double(bounds.height()))),
                int(std::clamp(std::ceil(right),0.0,double(bounds.width()))),
                int(std::clamp(std::ceil(bottom),0.0,double(bounds.height())))};
            if (rotatedRect.width()>0 && rotatedRect.height()>0) output[write++]=rotatedRect;
        }
        output.resize(write);
    }
private:
    static double rectDestination(const RectOutlineAxis& axis,unsigned boundary) {
        for(unsigned i=0;i<axis.spanCount;++i){
            const auto& span=axis.spans[i];
            if(boundary>=span.sourceBegin && boundary<=span.sourceEnd)
                return double(span.destinationBegin)+double(span.destinationEnd-span.destinationBegin)*
                    (boundary-span.sourceBegin)/(span.sourceEnd-span.sourceBegin);
        }
        return 0;
    }
    static void appendRectOutline(const RenderItem& item,const RectOutlinePaint& paint,PixelRect bounds,
        double dpi,std::vector<PixelRect>& output) {
        if(!paint.raster||!paint.pixels)return;
        const auto& raster=*paint.raster;const auto& pixels=*paint.pixels;
        const auto placement=rectOutlinePlacement(item,raster,bounds,dpi);if(!placement.valid())return;
        const auto width=pixels.width,height=pixels.height;
        if(!width||!height||width>25||height>25)return;
        // Include the actual final alpha's linear-sampling footprint. A source
        // mask or a zero-valued core alone cannot describe BorderOnly ink.
        std::array<bool,25*25> support{};
        const int halo=item.filterMode==ImageFilterMode::Smooth?1:0;
        for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
            for(int dy=-halo;dy<=halo && !support[y*25+x];++dy)for(int dx=-halo;dx<=halo;++dx){
                const int px=int(x)+dx,py=int(y)+dy;
                if(px>=0&&py>=0&&px<int(width)&&py<int(height)&&pixels.bgra[(py*25+px)*4+3]){
                    support[y*25+x]=true;break;
                }
            }
        }
        std::vector<BoundsRect> runs;
        for(unsigned y=0;y<height;++y){
            for(unsigned x=0;x<width;){
                if(!support[y*25+x]){++x;continue;}
                const auto begin=x;while(x<width&&support[y*25+x])++x;
                BoundsRect run{rectDestination(raster.x,begin),rectDestination(raster.y,y),
                    rectDestination(raster.x,x),rectDestination(raster.y,y+1)};
                const auto previous=std::find_if(runs.rbegin(),runs.rend(),[&](const auto& value){
                    return value.left==run.left&&value.right==run.right&&value.bottom==run.top;
                });
                if(previous!=runs.rend())previous->bottom=run.bottom;else runs.push_back(run);
            }
        }
        const auto angle=std::remainder(item.geometry.rotation,360.0)*3.14159265358979323846/180;
        const auto cosine=std::cos(angle),sine=std::sin(angle);
        const Point pivot{item.geometry.pivotPixels.x-bounds.left,item.geometry.pivotPixels.y-bounds.top};
        for(const auto& run:runs){
            std::array<Point,4> polygon{{
                {placement.x+run.left*placement.scaleX,placement.y+run.top*placement.scaleY},
                {placement.x+run.right*placement.scaleX,placement.y+run.top*placement.scaleY},
                {placement.x+run.right*placement.scaleX,placement.y+run.bottom*placement.scaleY},
                {placement.x+run.left*placement.scaleX,placement.y+run.bottom*placement.scaleY}}};
            if(angle==0){
                const PixelRect rect{int(std::clamp(std::floor(polygon[0].x),0.0,double(bounds.width()))),
                    int(std::clamp(std::floor(polygon[0].y),0.0,double(bounds.height()))),
                    int(std::clamp(std::ceil(polygon[2].x),0.0,double(bounds.width()))),
                    int(std::clamp(std::ceil(polygon[2].y),0.0,double(bounds.height())))};
                if(rect.width()>0&&rect.height()>0)output.push_back(rect);
                continue;
            }
            double minY=std::numeric_limits<double>::infinity(),maxY=-minY;
            for(auto& point:polygon){
                const auto dx=point.x-pivot.x,dy=point.y-pivot.y;
                point={pivot.x+cosine*dx-sine*dy,pivot.y+sine*dx+cosine*dy};
                minY=std::min(minY,point.y);maxY=std::max(maxY,point.y);
            }
            // Scan only the host's visible rows. A rotated long strip's AABB
            // would incorrectly fill the transparent centre of a large ring.
            const auto first=int(std::clamp(std::floor(minY),0.0,double(bounds.height())));
            const auto last=int(std::clamp(std::ceil(maxY),0.0,double(bounds.height())));
            for(int row=first;row<last;++row){
                double lo=std::numeric_limits<double>::infinity(),hi=-lo;
                const auto add=[&](double x){lo=std::min(lo,x);hi=std::max(hi,x);};
                for(unsigned i=0;i<4;++i){
                    const auto a=polygon[i],b=polygon[(i+1)%4];
                    if(a.y>=row&&a.y<=row+1)add(a.x);
                    if(a.y!=b.y)for(const double y:{double(row),double(row+1)})
                        if(y>=std::min(a.y,b.y)&&y<=std::max(a.y,b.y))add(a.x+(b.x-a.x)*(y-a.y)/(b.y-a.y));
                }
                if(lo<hi){
                    const int left=int(std::clamp(std::floor(lo),0.0,double(bounds.width())));
                    const int right=int(std::clamp(std::ceil(hi),0.0,double(bounds.width())));
                    if(left<right)output.push_back({left,row,right,row+1});
                }
            }
        }
    }
    // The paint bounds of a rotated primary image are already in screen space.
    // Its geometry window omits the raster outline/filter padding, so expand
    // that bound in rotated display pixels before using it as a mask fallback.
    static std::optional<PixelRect> fallbackPaintBounds(const RenderItem& item,PixelRect bounds,double dpi) {
        if (shadowImagePart(item.part)) return imageShadowPaintBounds(item,bounds,dpi);
        const auto paint=imagePixelPaintBounds(item,bounds,dpi);
        if (!paint || imageCropActive(item) || std::remainder(item.geometry.rotation,360.0)==0) return paint;
        const auto p=imagePixelPlacement(item,dpi);
        const auto pad=double(p.radius)+(item.filterMode==ImageFilterMode::Smooth?2.0:0.0);
        if (pad<=0) return paint;
        const auto angle=std::remainder(item.geometry.rotation,360.0)*3.14159265358979323846/180;
        const auto cosine=std::abs(std::cos(angle)),sine=std::abs(std::sin(angle));
        const auto padX=pad*p.presentationX,padY=pad*p.presentationY;
        const auto extraX=cosine*padX+sine*padY,extraY=sine*padX+cosine*padY;
        if (!std::isfinite(extraX) || !std::isfinite(extraY)) return paint;
        const auto clipX=[&](double value) { return int(std::clamp(value,double(bounds.left),double(bounds.right))); };
        const auto clipY=[&](double value) { return int(std::clamp(value,double(bounds.top),double(bounds.bottom))); };
        const PixelRect expanded{clipX(std::floor(double(paint->left)-extraX)),
            clipY(std::floor(double(paint->top)-extraY)),
            clipX(std::ceil(double(paint->right)+extraX)),
            clipY(std::ceil(double(paint->bottom)+extraY))};
        return expanded.width()>0 && expanded.height()>0?std::optional(expanded):std::nullopt;
    }
    void appendNineSlice(const RenderItem& item,PixelRect bounds,double dpi,
        std::vector<PixelRect>& output,bool& alreadyRotated) {
        const auto& image=*item.image;
        if (!image.atlas.empty()) return;
        const auto p=imagePixelPlacement(item,dpi);
        const bool shadow=shadowImagePart(item.part);
        const auto raster=shadow?imageShadowRaster(item,p.rasterX,p.rasterY,2048):std::nullopt;
        if (shadow && !raster) return;
        const double outputWidth=shadow?raster->width:
            p.rasterized?std::ceil(double(image.width)*p.rasterX):double(image.width)*p.scaleX;
        const double outputHeight=shadow?raster->height:
            p.rasterized?std::ceil(double(image.height)*p.rasterY):double(image.height)*p.scaleY;
        const double borderScale=shadow?raster->effectScale:item.shadowRasterScale;
        const auto layout=imageNineSliceLayout(item.nineSlice,image.width,image.height,
            outputWidth,outputHeight,borderScale,borderScale);
        if (!layout) return;
        const auto first=output.size();
        const bool rotated=std::remainder(item.geometry.rotation,360.0)!=0;
        const auto fallback=[&] {
            output.resize(first);
            const auto paint=fallbackPaintBounds(item,bounds,dpi);
            if (paint) {
                output.push_back({paint->left-bounds.left,paint->top-bounds.top,
                    paint->right-bounds.left,paint->bottom-bounds.top});
                alreadyRotated=rotated;
            }
        };
        auto [entryAt,created]=cache_.try_emplace(&image);
        auto& entry=entryAt->second;
        if (!created && entry.owner.expired()) {
            for (const auto& [_,maskValue]:entry.scaled) {
                scaledBytes_-=scaledCharge(maskValue);--scaledEntries_;
            }
            entry=Entry{};
        }
        entry.owner=item.image;
        const auto& runs=frameMask(entry,item,0);
        const auto cropLeft=outputWidth*item.cropLeft;
        const auto cropRight=outputWidth*(1-item.cropRight);
        const auto cropTop=outputHeight*item.cropTop;
        const auto cropBottom=outputHeight*(1-item.cropBottom);
        if (cropLeft>=cropRight || cropTop>=cropBottom) return;
        const auto ratioX=shadow?p.scaleX/raster->scaleX:1.0;
        const auto ratioY=shadow?p.scaleY/raster->scaleY:1.0;
        const auto angle=item.shadow.angleRadians();
        const auto effectX=shadow?raster->effectScale*ratioX:0.0;
        const auto effectY=shadow?raster->effectScale*ratioY:0.0;
        const auto dx=shadow?item.shadow.distance*std::cos(angle)*effectX:0.0;
        const auto dy=shadow?item.shadow.distance*std::sin(angle)*effectY:0.0;
        const auto halo=shadow?item.shadow.spread+item.shadow.blur+2:0.0;
        const auto primaryPad=double(p.radius)+(item.filterMode==ImageFilterMode::Smooth?2.0:0.0);
        const auto clipX=[&](double v) {
            return int(std::clamp(v,rotated?double(std::numeric_limits<int>::min()/2):0.0,
                rotated?double(std::numeric_limits<int>::max()/2):double(bounds.width())));
        };
        const auto clipY=[&](double v) {
            return int(std::clamp(v,rotated?double(std::numeric_limits<int>::min()/2):0.0,
                rotated?double(std::numeric_limits<int>::max()/2):double(bounds.height())));
        };
        // A settled hover can draw the cached raster at a larger scale.
        // Snap and project the window region with the compositor's matrix.
        const auto matrix=imagePixelMatrix(item,p,bounds);
        const auto covered=[&](double left,double top,double right,double bottom) {
            const auto x0=float(left)*matrix._11+matrix._31,x1=float(right)*matrix._11+matrix._31;
            const auto y0=float(top)*matrix._22+matrix._32,y1=float(bottom)*matrix._22+matrix._32;
            return PixelRect{clipX(std::floor(std::min(x0,x1))),clipY(std::floor(std::min(y0,y1))),
                clipX(std::ceil(std::max(x0,x1))),clipY(std::ceil(std::max(y0,y1)))};
        };
        const auto primaryCrop=!shadow && imageCropActive(item)?
            std::optional{covered(p.padding+cropLeft,p.padding+cropTop,p.padding+cropRight,p.padding+cropBottom)}:
            std::nullopt;
        constexpr std::size_t maxRuns=8192;
        for (const auto& run:runs) for (unsigned row=0;row<3;++row)
            for (unsigned column=0;column<3;++column) {
                const auto left=std::max(double(run.left),layout->x.source[column]);
                const auto top=std::max(double(run.top),layout->y.source[row]);
                const auto right=std::min(double(run.right),layout->x.source[column+1]);
                const auto bottom=std::min(double(run.bottom),layout->y.source[row+1]);
                if (left>=right || top>=bottom) continue;
                const auto mappedLeft=std::max(layout->x.map(left),cropLeft);
                const auto mappedTop=std::max(layout->y.map(top),cropTop);
                const auto mappedRight=std::min(layout->x.map(right),cropRight);
                const auto mappedBottom=std::min(layout->y.map(bottom),cropBottom);
                if (mappedLeft>=mappedRight || mappedTop>=mappedBottom) continue;
                if (!shadow) {
                    auto rect=covered(p.padding+mappedLeft-primaryPad,p.padding+mappedTop-primaryPad,
                        p.padding+mappedRight+primaryPad,p.padding+mappedBottom+primaryPad);
                    if (primaryCrop) {
                        rect={std::max(rect.left,primaryCrop->left),std::max(rect.top,primaryCrop->top),
                            std::min(rect.right,primaryCrop->right),std::min(rect.bottom,primaryCrop->bottom)};
                    }
                    if (rect.width()>0 && rect.height()>0) output.push_back(rect);
                    if (output.size()-first>maxRuns) {fallback();return;}
                    continue;
                }
                auto x0=p.left-bounds.left+mappedLeft*ratioX+dx-halo*effectX;
                auto y0=p.top-bounds.top+mappedTop*ratioY+dy-halo*effectY;
                auto x1=p.left-bounds.left+mappedRight*ratioX+dx+halo*effectX;
                auto y1=p.top-bounds.top+mappedBottom*ratioY+dy+halo*effectY;
                x0-=dx;x1-=dx;y0-=dy;y1-=dy;
                reflectImageRect(item,p,x0,y0,x1,y1,bounds.left,bounds.top);
                x0+=dx;x1+=dx;y0+=dy;y1+=dy;
                const PixelRect rect{clipX(std::floor(x0)),clipY(std::floor(y0)),
                    clipX(std::ceil(x1)),clipY(std::ceil(y1))};
                if (rect.width()>0 && rect.height()>0) output.push_back(rect);
                if (output.size()-first>maxRuns) {fallback();return;}
            }
    }
    void appendFloorShadow(const RenderItem& item,PixelRect bounds,double dpi,
        std::vector<PixelRect>& output,bool& alreadyRotated) {
        const auto pixels=imagePixelPlacement(item,dpi);
        const auto raster=imageShadowRaster(item,pixels.rasterX,pixels.rasterY,2048);
        if (!raster) return;
        auto [entryAt,created]=cache_.try_emplace(item.image.get());
        auto& entry=entryAt->second;
        if (!created && entry.owner.expired()) {
            for (const auto& [_,mask]:entry.scaled) {scaledBytes_-=scaledCharge(mask);--scaledEntries_;}
            entry=Entry{};
        }
        entry.owner=item.image;
        const ScaledKey key{item.image->atlas.empty()?0:item.frame,raster->width,raster->height,item.filterMode,
            item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,ImageShadowType::Floor,raster->effectScale,item.nineSlice,
            item.shadow.angle,item.shadow.distance,item.shadow.floor,item.flipX,item.flipY};
        std::vector<PixelRect> temporary;
        const std::vector<PixelRect>* runs{};
        const auto found=entry.scaled.find(key);
        if (found!=entry.scaled.end()) runs=&reuseScaled(found->second,item);
        else {
            ImageShadowMask mask;
            if (FAILED(imageShadowMaskPixels(item,*raster,mask))) {
                if (const auto paint=fallbackPaintBounds(item,bounds,dpi)) {
                    output.push_back({paint->left-bounds.left,paint->top-bounds.top,paint->right-bounds.left,paint->bottom-bounds.top});
                    alreadyRotated=std::remainder(item.geometry.rotation,360.0)!=0;
                }
                return;
            }
            temporary=maskPixels(mask.pixels.data(),mask.width*4,mask.width,mask.height);
            for (auto& run:temporary) {
                run.left+=mask.left;run.right+=mask.left;run.top+=mask.top;run.bottom+=mask.top;
            }
            if (scaledNodeCharge_+temporary.capacity()*sizeof(PixelRect)<=scaledBudget_) {
                auto [inserted,_]=entry.scaled.emplace(key,ScaledMask{std::move(temporary),++tick_,item.detailSceneOwned});
                scaledBytes_+=scaledCharge(inserted->second);++scaledEntries_;trimScaled();runs=&inserted->second.runs;
            } else runs=&temporary;
        }
        const auto origin=imageShadowOrigin(item,pixels,raster->scaleX,raster->scaleY);
        const auto unitX=pixels.scaleX/raster->scaleX,unitY=pixels.scaleY/raster->scaleY;
        const auto dipX=raster->effectScale*unitX,dipY=raster->effectScale*unitY;
        const auto angle=item.shadow.angleRadians();
        const auto dx=item.shadow.floor.fill?0.0:item.shadow.distance*std::cos(angle)*dipX;
        const auto dy=item.shadow.floor.fill?0.0:item.shadow.distance*std::sin(angle)*dipY;
        const auto halo=item.shadow.spread+item.shadow.blur+2;
        const bool rotated=std::remainder(item.geometry.rotation,360.0)!=0;
        const auto edge=[rotated](double value,int low,int high) {
            return int(std::clamp(value,rotated?double(std::numeric_limits<int>::min()/2):double(low),
                rotated?double(std::numeric_limits<int>::max()/2):double(high)));
        };
        for (const auto& run:*runs) {
            const PixelRect rect{
                edge(std::floor(origin.x+run.left*unitX+dx-halo*dipX),bounds.left,bounds.right),
                edge(std::floor(origin.y+run.top*unitY+dy-halo*dipY),bounds.top,bounds.bottom),
                edge(std::ceil(origin.x+run.right*unitX+dx+halo*dipX),bounds.left,bounds.right),
                edge(std::ceil(origin.y+run.bottom*unitY+dy+halo*dipY),bounds.top,bounds.bottom)};
            if (rect.width()>0 && rect.height()>0)
                output.push_back({rect.left-bounds.left,rect.top-bounds.top,rect.right-bounds.left,rect.bottom-bounds.top});
        }
    }
    void appendUnrotated(const RenderItem& item,PixelRect bounds,double dpi,
        std::vector<PixelRect>& output,bool& alreadyRotated,const RectOutlinePaint* rectPaint) {
        if(item.rectMask){
            if(rectPaint)appendRectOutline(item,*rectPaint,bounds,dpi,output);
            alreadyRotated=true;return;
        }
        if (item.text) {
            // Prepared text is a composition surface, not a DecodedImage.
            // Its window already includes text effects and viewport clipping.
            const auto& r=item.geometry.window;
            if (r.width()>0 && r.height()>0)
                output.push_back({r.left-bounds.left,r.top-bounds.top,r.right-bounds.left,r.bottom-bounds.top});
            return;
        }
        if (!item.image) return;
        if (shadowImagePart(item.part) && item.shadow.type==ImageShadowType::Floor) {
            appendFloorShadow(item,bounds,dpi,output,alreadyRotated);
            return;
        }
        if (item.nineSlice.enabled && item.image->atlas.empty()) {
            appendNineSlice(item,bounds,dpi,output,alreadyRotated);
            return;
        }
        const auto& image=*item.image;
        const auto frame=image.atlas.empty()?0:item.frame;
        const auto& g=item.geometry; const auto factor=dpi/96.0;
        const bool rotated=std::remainder(g.rotation,360.0)!=0;
        const auto nativeEdge=[rotated](double value,double low,double high) {
            return int(std::clamp(value,rotated?double(std::numeric_limits<int>::min()/2):low,
                rotated?double(std::numeric_limits<int>::max()/2):high));
        };
        const auto pixels=imagePixelPlacement(item,dpi);
        const bool primary=primaryImagePart(item.part),shadow=shadowImagePart(item.part);
        const auto shadowRaster=shadow?imageShadowRaster(item,pixels.rasterX,pixels.rasterY,2048):std::nullopt;
        if (shadow && !shadowRaster) return;
        const auto sampleX=shadow?shadowRaster->scaleX:pixels.rasterX;
        const auto sampleY=shadow?shadowRaster->scaleY:pixels.rasterY;
        const auto rasterWidth=shadow?double(shadowRaster->width):std::ceil(double(image.width)*sampleX);
        const auto rasterHeight=shadow?double(shadowRaster->height):std::ceil(double(image.height)*sampleY);
        const bool validRaster=std::isfinite(rasterWidth) && std::isfinite(rasterHeight) &&
            rasterWidth>=1 && rasterHeight>=1 && rasterWidth<=std::numeric_limits<unsigned>::max() &&
            rasterHeight<=std::numeric_limits<unsigned>::max();
        const bool wantsFiltered=validRaster && ((primary && pixels.rasterized) || shadow) &&
            smoothImageReduction(item.filterMode,image,static_cast<unsigned>(rasterWidth),static_cast<unsigned>(rasterHeight));
        // Large filtered images use a bounded WIC row reader below rather than
        // allocating the complete BGRA output just to find its alpha.
        const bool overBudget=wantsFiltered && rasterWidth*rasterHeight>4*1024*1024;
        // Avoid crop masking or GIF frame copying in the WIC source setup when
        // the output cannot be scanned within the large-region bounds anyway.
        if (overBudget && largeRasterOverLimit(static_cast<unsigned>(rasterWidth),
            static_cast<unsigned>(rasterHeight))) {
            const auto paint=fallbackPaintBounds(item,bounds,dpi);
            if (paint) {
                output.push_back({paint->left-bounds.left,paint->top-bounds.top,
                    paint->right-bounds.left,paint->bottom-bounds.top});
                alreadyRotated=rotated;
            }
            return;
        }
        auto [entryAt,created]=cache_.try_emplace(&image);
        auto& entry=entryAt->second;
        if (!created && entry.owner.expired()) {
            // A decoded image may reuse the same raw address before the next
            // global collect. Its old frame and crop masks belong to the old
            // weak owner even when the pointer value happens to match.
            for (const auto& [_,mask]:entry.scaled) {
                scaledBytes_-=scaledCharge(mask);
                --scaledEntries_;
            }
            entry=Entry{};
        }
        entry.owner=item.image;
        const bool filtered=wantsFiltered;
        std::vector<PixelRect> temporary;
        const std::vector<PixelRect>* runs{};
        if (filtered) {
            const ScaledKey key{frame,static_cast<unsigned>(rasterWidth),static_cast<unsigned>(rasterHeight),
                item.filterMode,item.cropTop,item.cropBottom,item.cropLeft,item.cropRight};
            const auto found=entry.scaled.find(key);
            if (found!=entry.scaled.end()) runs=&reuseScaled(found->second,item);
            else {
                HRESULT result{};
                if (overBudget) {
                    ImageSmoothRasterReader reader;
                    result=reader.initialize(image,frame,key.width,key.height,&item.image,
                        {item.cropTop,item.cropBottom,item.cropLeft,item.cropRight},item.detailSceneOwned);
                    if (SUCCEEDED(result)) result=maskLargeFiltered(reader,key.width,key.height,temporary);
                } else {
                    std::vector<std::uint8_t> raster;
                    result=imageRasterPixels(image,frame,key.width,key.height,
                        sampleX,sampleY,item.filterMode,raster,&item.image,
                        item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,item.detailSceneOwned);
                    if (SUCCEEDED(result)) temporary=maskPixels(raster.data(),key.width*4,key.width,key.height);
                }
                if (FAILED(result)) {
                    const auto paint=fallbackPaintBounds(item,bounds,dpi);
                    if (paint) {
                        output.push_back({paint->left-bounds.left,paint->top-bounds.top,
                            paint->right-bounds.left,paint->bottom-bounds.top});
                        alreadyRotated=rotated;
                    }
                    return;
                }
                const auto bytes=scaledNodeCharge_+temporary.capacity()*sizeof(PixelRect);
                if (bytes<=scaledBudget_) {
                    auto [inserted,_]=entry.scaled.emplace(key,ScaledMask{std::move(temporary),++tick_,item.detailSceneOwned});
                    scaledBytes_+=scaledCharge(inserted->second);
                    ++scaledEntries_;
                    trimScaled();runs=&inserted->second.runs;
                } else runs=&temporary;
            }
        } else runs=&frameMask(entry,item,frame);
        if (shadow) {
            if (!imageShadowPaintBounds(item,bounds,dpi)) return;
            const auto rasterX=item.outlineRasterScale.x>0?item.outlineRasterScale.x:pixels.scaleX;
            const auto rasterY=item.outlineRasterScale.y>0?item.outlineRasterScale.y:pixels.scaleY;
            if (rasterX<=0 || rasterY<=0) return;
            const auto dipX=item.shadowRasterScale*pixels.scaleX/rasterX;
            const auto dipY=item.shadowRasterScale*pixels.scaleY/rasterY;
            const auto angle=item.shadow.angleRadians();
            const auto dx=item.shadow.distance*std::cos(angle)*dipX;
            const auto dy=item.shadow.distance*std::sin(angle)*dipY;
            const auto halo=item.shadow.spread+item.shadow.blur+2;
            const auto cropLeft=filtered?imageRasterEdge(image.width*item.cropLeft,sampleX):image.width*item.cropLeft;
            const auto cropRight=filtered?imageRasterEdge(image.width*(1-item.cropRight),sampleX):image.width*(1-item.cropRight);
            const auto cropTop=filtered?imageRasterEdge(image.height*item.cropTop,sampleY):image.height*item.cropTop;
            const auto cropBottom=filtered?imageRasterEdge(image.height*(1-item.cropBottom),sampleY):image.height*(1-item.cropBottom);
            const auto unitX=filtered?pixels.scaleX/sampleX:pixels.scaleX;
            const auto unitY=filtered?pixels.scaleY/sampleY:pixels.scaleY;
            const auto clipX=[&](double v) { return nativeEdge(v,bounds.left,bounds.right); };
            const auto clipY=[&](double v) { return nativeEdge(v,bounds.top,bounds.bottom); };
            for (const auto& run:*runs) {
                const auto left=std::max(double(run.left),cropLeft),right=std::min(double(run.right),cropRight);
                const auto top=std::max(double(run.top),cropTop),bottom=std::min(double(run.bottom),cropBottom);
                if (left>=right || top>=bottom) continue;
                auto x0=pixels.left+left*unitX,x1=pixels.left+right*unitX;
                auto y0=pixels.top+top*unitY,y1=pixels.top+bottom*unitY;
                reflectImageRect(item,pixels,x0,y0,x1,y1);
                const PixelRect r{
                    clipX(std::floor(x0+dx-halo*dipX)),clipY(std::floor(y0+dy-halo*dipY)),
                    clipX(std::ceil(x1+dx+halo*dipX)),clipY(std::ceil(y1+dy+halo*dipY))};
                if (r.width()>0 && r.height()>0)
                    output.push_back({r.left-bounds.left,r.top-bounds.top,r.right-bounds.left,r.bottom-bounds.top});
            }
            return;
        }
        if (primaryImagePart(item.part)) {
            const auto matrix=imagePixelMatrix(item,pixels,bounds);
            const PixelRect clip=rotated?PixelRect{std::numeric_limits<int>::min()/2,std::numeric_limits<int>::min()/2,
                std::numeric_limits<int>::max()/2,std::numeric_limits<int>::max()/2}:PixelRect{0,0,bounds.width(),bounds.height()};
            std::optional<PixelRect> cropBounds;
            if (imageCropActive(item)) {
                const auto crop=imageCropRect(item,pixels,0,0);
                cropBounds=imagePixelRect(matrix,crop.left,crop.top,crop.right,crop.bottom,clip);
                if (cropBounds->width()<=0 || cropBounds->height()<=0) return;
            }
            for (const auto& run:*runs) {
                double left=run.left,top=run.top,right=run.right,bottom=run.bottom;
                if (pixels.rasterized) {
                    if (!filtered) {
                        left=imageRasterEdge(left,pixels.rasterX);top=imageRasterEdge(top,pixels.rasterY);
                        right=imageRasterEdge(right,pixels.rasterX);bottom=imageRasterEdge(bottom,pixels.rasterY);
                    }
                    if (left>=right || top>=bottom) continue;
                    left+=pixels.padding-pixels.radius;top+=pixels.padding-pixels.radius;
                    right+=pixels.padding+pixels.radius;bottom+=pixels.padding+pixels.radius;
                }
                PixelRect r=imagePixelRect(matrix,left,top,right,bottom,clip);
                if (cropBounds) {
                    r.left=std::max(r.left,cropBounds->left);r.top=std::max(r.top,cropBounds->top);
                    r.right=std::min(r.right,cropBounds->right);r.bottom=std::min(r.bottom,cropBounds->bottom);
                }
                if (r.width()>0 && r.height()>0) output.push_back(r);
            }
            return;
        }
        const double left=pixels.left,top=pixels.top;
        const double scaleX=(g.right-g.left)*factor/image.width,scaleY=(g.bottom-g.top)*factor/image.height;
        const auto edge=[](double value) { return std::ceil(value-0.5); };
        for (const auto& run:*runs) {
            double runLeft=run.left*scaleX,runTop=run.top*scaleY,runRight=run.right*scaleX,runBottom=run.bottom*scaleY;
            const auto clip=g.window;
            // Clamp in floating point before converting to the native region.
            // An outline can extend beyond the image's clipped window.
            PixelRect r{
                nativeEdge(edge(left+runLeft),clip.left,clip.right),
                nativeEdge(edge(top+runTop),clip.top,clip.bottom),
                nativeEdge(edge(left+runRight),clip.left,clip.right),
                nativeEdge(edge(top+runBottom),clip.top,clip.bottom)};
            if (r.width()>0 && r.height()>0) {
                output.push_back({r.left-bounds.left,r.top-bounds.top,r.right-bounds.left,r.bottom-bounds.top});
            }
        }
    }
public:
    static HRGN create(std::span<const PixelRect> rectangles) {
        if (rectangles.empty()) return CreateRectRgn(0,0,0,0);
        std::vector<POINT> points; points.reserve(rectangles.size()*4);
        std::vector<int> sizes(rectangles.size(),4);
        for (const auto& r:rectangles) {
            points.push_back({r.left,r.top}); points.push_back({r.right,r.top});
            points.push_back({r.right,r.bottom}); points.push_back({r.left,r.bottom});
        }
        // Equal winding directions union overlapping objects in a single GDI
        // call, instead of creating/deleting a region for each individual run.
        return CreatePolyPolygonRgn(points.data(),sizes.data(),static_cast<int>(sizes.size()),WINDING);
    }
private:
    struct ScaledKey {
        std::size_t frame{};
        unsigned width{},height{};
        ImageFilterMode mode{ImageFilterMode::Smooth};
        double cropTop{},cropBottom{},cropLeft{},cropRight{};
        ImageShadowType shadowType{ImageShadowType::Original};
        double shadowEffectScale{};
        ImageNineSlice nineSlice;
        double floorAngle{},floorDistance{};
        ImageFloorShadowOptions floor;
        bool flipX{},flipY{};
        auto operator<=>(const ScaledKey&) const = default;
    };
    struct ScaledMask {
        std::vector<PixelRect> runs;
        std::uint64_t used{};
        bool detailOnly{};
    };
    struct FrameMask {
        std::vector<PixelRect> runs;
        bool detailOnly{};
    };
    struct Entry {
        std::weak_ptr<const DecodedImage> owner;
        std::map<std::size_t,FrameMask> frames;
        std::map<ScaledKey,ScaledMask> scaled;
    };
    std::map<const DecodedImage*,Entry> cache_;
    std::pair<std::uint64_t,std::uint64_t> detailScope_{};
    static constexpr std::size_t scaledBudget_=16*1024*1024;
    static constexpr std::size_t scaledEntryBudget_=512;
    // Charge each map value/key, tree node and allocator overhead, plus an
    // overestimate of the owning Entry/head allocation. Empty masks cost bytes.
    static constexpr std::size_t scaledNodeCharge_=
        sizeof(std::pair<const ScaledKey,ScaledMask>)+sizeof(Entry)+8*sizeof(void*);
    static constexpr std::uint64_t largeRasterMaxPixels_=64ull*1024*1024;
    static constexpr std::size_t largeRasterStripeBytes_=4*1024*1024;
    std::size_t scaledBytes_{};
    std::size_t scaledEntries_{};
    std::uint64_t tick_{};
    static const std::vector<PixelRect>& frameMask(Entry& entry,const RenderItem& item,std::size_t frame) {
        auto found=entry.frames.find(frame);
        if (found==entry.frames.end())
            found=entry.frames.emplace(frame,FrameMask{mask(*item.image,frame),item.detailSceneOwned}).first;
        else if (!item.detailSceneOwned) found->second.detailOnly=false;
        return found->second.runs;
    }
    const std::vector<PixelRect>& reuseScaled(ScaledMask& mask,const RenderItem& item) {
        mask.used=++tick_;
        if (!item.detailSceneOwned) mask.detailOnly=false;
        return mask.runs;
    }
    static std::size_t scaledCharge(const ScaledMask& mask) {
        return scaledNodeCharge_+mask.runs.capacity()*sizeof(PixelRect);
    }
    static bool largeRasterOverLimit(unsigned width,unsigned height) {
        return !width || !height || std::uint64_t(width)*height>largeRasterMaxPixels_ ||
            std::uint64_t(width)*4>largeRasterStripeBytes_;
    }
    void trimScaled() {
        while (scaledBytes_>scaledBudget_ || scaledEntries_>scaledEntryBudget_) {
            Entry* oldestEntry{};std::optional<ScaledKey> oldestKey;
            std::uint64_t oldest=std::numeric_limits<std::uint64_t>::max();
            for (auto& [_,entry]:cache_) for (const auto& [key,mask]:entry.scaled)
                if (mask.used<oldest) {oldest=mask.used;oldestEntry=&entry;oldestKey=key;}
            if (!oldestEntry || !oldestKey) break;
            auto found=oldestEntry->scaled.find(*oldestKey);
            scaledBytes_-=scaledCharge(found->second);
            --scaledEntries_;
            oldestEntry->scaled.erase(found);
        }
    }
    static std::vector<PixelRect> mask(const DecodedImage& image,std::size_t frame) {
        const std::uint8_t* pixels=image.pixels.data(); unsigned stride=image.stride;
        if (!image.atlas.empty()) {
            if (frame>=image.frames.size()) return {};
            const auto& cell=image.frames[frame]; if (cell.page>=image.atlas.size()) return {};
            const auto& page=image.atlas[cell.page]; stride=page.stride;
            pixels=page.pixels.data()+std::size_t(cell.y)*stride+cell.x*4;
        }
        return maskPixels(pixels,stride,image.width,image.height);
    }
    static std::vector<PixelRect> maskPixels(const std::uint8_t* pixels,unsigned stride,unsigned width,unsigned height) {
        if (!pixels || !stride || !width || !height) return {};
        std::vector<PixelRect> result;
        std::vector<std::pair<int,int>> previous;
        std::size_t first{};
        for (unsigned y=0;y<height;++y) {
            const auto row=pixels+std::size_t(y)*stride;
            std::vector<std::pair<int,int>> runs;
            for (unsigned x=0;x<width;) {
                while (x<width && !row[x*4+3]) ++x;
                const auto start=x;
                while (x<width && row[x*4+3]) ++x;
                if (start<x) runs.emplace_back(static_cast<int>(start),static_cast<int>(x));
            }
            if (runs==previous) {
                for (std::size_t index=0;index<runs.size();++index) result[first+index].bottom=static_cast<int>(y+1);
            } else {
                first=result.size();
                for (const auto& [left,right]:runs) result.push_back({left,static_cast<int>(y),right,static_cast<int>(y+1)});
                previous=std::move(runs);
            }
        }
        return result;
    }
    static HRESULT maskLargeFiltered(const ImageSmoothRasterReader& reader,unsigned width,unsigned height,
        std::vector<PixelRect>& result) try {
        // WIC work and transient storage are bounded independently of the
        // 16 MiB reusable run cache. Failure retains the caller's conservative
        // paint bound, so no displayed nonzero alpha is omitted.
        constexpr std::size_t maxExactRuns=8192;
        if (largeRasterOverLimit(width,height)) return E_INVALIDARG;
        const auto stride=std::size_t(width)*4;
        const auto stripeRows=std::max<std::size_t>(1,largeRasterStripeBytes_/stride);
        std::vector<std::uint8_t> stripe(stride*std::min<std::size_t>(height,stripeRows));
        // Keep the conservative output union bounded even at the largest
        // outline raster a high-end D2D device can accept.
        unsigned tileSize=32;
        while (((std::uint64_t(width)+tileSize-1)/tileSize)*
            ((std::uint64_t(height)+tileSize-1)/tileSize)>65536) tileSize*=2;
        const auto tileColumns=(std::size_t(width)+tileSize-1)/tileSize;
        const auto tileRows=(std::size_t(height)+tileSize-1)/tileSize;
        std::vector<std::uint8_t> tiles(tileColumns*tileRows,0);
        std::vector<std::pair<int,int>> previous;
        std::size_t first{};
        bool exact=true;
        for (unsigned row=0;row<height;) {
            const auto count=static_cast<unsigned>(std::min<std::size_t>(stripeRows,height-row));
            const auto hr=reader.copyRows(row,count,stripe.data(),stripe.size());
            if (FAILED(hr)) return hr;
            for (unsigned local=0;local<count;++local) {
                const auto y=row+local;
                const auto* pixels=stripe.data()+std::size_t(local)*stride;
                std::vector<std::pair<int,int>> current;
                for (unsigned x=0;x<width;) {
                    while (x<width && pixels[std::size_t(x)*4+3]==0) ++x;
                    const auto left=x;
                    while (x<width && pixels[std::size_t(x)*4+3]!=0) ++x;
                    if (left==x) continue;
                    std::fill_n(tiles.data()+std::size_t(y/tileSize)*tileColumns+left/tileSize,
                        (x-1)/tileSize-left/tileSize+1,std::uint8_t(1));
                    if (exact) {
                        current.emplace_back(static_cast<int>(left),static_cast<int>(x));
                        if (current.size()>maxExactRuns) {
                            exact=false;result.clear();previous.clear();
                        }
                    }
                }
                if (!exact) continue;
                if (current==previous) {
                    for (std::size_t index=0;index<current.size();++index)
                        result[first+index].bottom=static_cast<int>(y+1);
                } else {
                    if (result.size()+current.size()>maxExactRuns) {
                        exact=false;result.clear();previous.clear();continue;
                    }
                    first=result.size();
                    for (const auto& [left,right]:current)
                        result.push_back({left,static_cast<int>(y),right,static_cast<int>(y+1)});
                    previous=std::move(current);
                }
            }
            row+=count;
        }
        if (exact) return S_OK;
        // Dense/fragmented alpha can contain too many exact runs for the GDI
        // union. Every occupied output tile is a conservative alpha superset.
        previous.clear();first=0;
        for (std::size_t ty=0;ty<tileRows;++ty) {
            std::vector<std::pair<int,int>> current;
            const auto* row=tiles.data()+ty*tileColumns;
            for (std::size_t tx=0;tx<tileColumns;) {
                while (tx<tileColumns && !row[tx]) ++tx;
                const auto left=tx;
                while (tx<tileColumns && row[tx]) ++tx;
                if (left<tx) current.emplace_back(static_cast<int>(left),static_cast<int>(tx));
            }
            const auto bottom=static_cast<int>(std::min<std::size_t>(height,(ty+1)*tileSize));
            if (current==previous) {
                for (std::size_t index=0;index<current.size();++index) result[first+index].bottom=bottom;
            } else {
                first=result.size();
                for (const auto& [left,right]:current)
                    result.push_back({static_cast<int>(left*tileSize),static_cast<int>(ty*tileSize),
                        static_cast<int>(std::min<std::size_t>(width,std::size_t(right)*tileSize)),bottom});
                previous=std::move(current);
            }
        }
        return S_OK;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
};

// Keep the expensive native union of unchanged image alpha runs. The returned
// region belongs to the caller (and to the HWND after SetWindowRgn succeeds).
// The cached static region remains owned here and is never passed to the HWND.
class CachedImageRegions {
    struct Region {
        HRGN value{};
        Region()=default;
        explicit Region(HRGN region):value(region) {}
        ~Region() { reset(); }
        Region(const Region&)=delete;
        Region& operator=(const Region&)=delete;
        Region(Region&& other) noexcept:value(std::exchange(other.value,nullptr)) {}
        Region& operator=(Region&& other) noexcept {
            if (this!=&other) reset(std::exchange(other.value,nullptr));
            return *this;
        }
        explicit operator bool() const { return value!=nullptr; }
        HRGN get() const { return value; }
        HRGN release() { return std::exchange(value,nullptr); }
        void reset(HRGN next=nullptr) {
            if (value) DeleteObject(value);
            value=next;
        }
    };
public:
    CachedImageRegions()=default;
    CachedImageRegions(const CachedImageRegions&)=delete;
    CachedImageRegions& operator=(const CachedImageRegions&)=delete;
    CachedImageRegions(CachedImageRegions&&)=default;
    CachedImageRegions& operator=(CachedImageRegions&&)=default;
    void clear() { staticRegion_.reset(); staticRectangles_.clear(); }
    HRGN create(std::span<const PixelRect> staticRectangles,std::span<const PixelRect> changingRectangles) {
        const bool changed=!staticRegion_ || staticRectangles_.size()!=staticRectangles.size() ||
            !std::equal(staticRectangles_.begin(),staticRectangles_.end(),staticRectangles.begin());
        std::vector<PixelRect> nextRectangles;
        Region nextStatic;
        if (changed) {
            nextRectangles.assign(staticRectangles.begin(),staticRectangles.end());
            nextStatic=createRegion(staticRectangles,true);
            if (!nextStatic) return nullptr;
        }
        const auto source=changed?nextStatic.get():staticRegion_.get();
        Region changing;
        if (!changingRectangles.empty()) {
            changing=createRegion(changingRectangles);
            if (!changing) return nullptr;
        }
        Region combined(CreateRectRgn(0,0,0,0));
        if (!combined || CombineRgn(combined.get(),source,changing?changing.get():nullptr,
            changing?RGN_OR:RGN_COPY)==ERROR) return nullptr;
        if (changed) {
            staticRegion_=std::move(nextStatic);
            staticRectangles_=std::move(nextRectangles);
        }
        return combined.release();
    }
private:
    static bool unionRectangles(std::span<const PixelRect> rectangles,HRGN output,std::span<Region> siblings) {
        if (rectangles.size()==1) {
            const auto& rect=rectangles.front();
            return SetRectRgn(output,rect.left,rect.top,rect.right,rect.bottom)!=FALSE;
        }
        auto& sibling=siblings.front();
        if (!sibling) sibling.reset(CreateRectRgn(0,0,0,0));
        const auto middle=rectangles.size()/2;
        const auto deeper=siblings.subspan(1);
        return sibling && unionRectangles(rectangles.first(middle),output,deeper) &&
            unionRectangles(rectangles.subspan(middle),sibling.get(),deeper) &&
            CombineRgn(output,output,sibling.get(),RGN_OR)!=ERROR;
    }

    static void mergeRegionRows(std::vector<PixelRect>& rows) {
        std::sort(rows.begin(),rows.end(),[](const PixelRect& a,const PixelRect& b) {
            return std::tie(a.top,a.bottom,a.left,a.right)<std::tie(b.top,b.bottom,b.left,b.right);
        });
        std::size_t count{};
        for (const auto row:rows) {
            if (row.left==row.right || row.top==row.bottom) continue;
            if (count && rows[count-1].top==row.top && rows[count-1].bottom==row.bottom && row.left<=rows[count-1].right) {
                rows[count-1].right=std::max(rows[count-1].right,row.right);
            } else {
                rows[count++]=row;
            }
        }
        rows.resize(count);
    }

    static Region createRegion(std::span<const PixelRect> rectangles,bool mergeRows=false) {
        constexpr std::size_t directPolygonLimit=32;
        constexpr int minRegionCoordinate=-(1<<26),maxRegionCoordinate=(1<<26)-1;
        // A large WINDING call scan-converts all the overlapping runs together.
        // Non-inverted rectangles have one winding direction, so a balanced OR
        // preserves their exact coverage. Reuse one temporary region per depth.
        if (rectangles.size()>directPolygonLimit && std::ranges::none_of(rectangles,[](const auto& rect) {
            return rect.left>rect.right || rect.top>rect.bottom ||
                rect.left<minRegionCoordinate || rect.top<minRegionCoordinate ||
                rect.right>maxRegionCoordinate || rect.bottom>maxRegionCoordinate;
        })) {
            auto input=rectangles;
            std::vector<PixelRect> merged;
            if (mergeRows) {
                // Compact only the region input. Keep the original order as the cache key.
                try {
                    merged.assign(rectangles.begin(),rectangles.end());
                    mergeRegionRows(merged);
                    input=merged;
                } catch (const std::bad_alloc&) {
                    // The unmerged union is still available if the scratch copy fails.
                }
            }
            if (input.empty()) return Region(CreateRectRgn(0,0,0,0));
            Region result(CreateRectRgn(0,0,0,0));
            std::array<Region,std::numeric_limits<std::size_t>::digits> siblings;
            if (result && unionRectangles(input,result.get(),siblings)) return result;
        }
        return Region(ImageRegions::create(rectangles));
    }

    std::vector<PixelRect> staticRectangles_;
    Region staticRegion_;
};
}
