#pragma once
#include "renderer.hpp"
#include "image_nine_slice_layout.hpp"

namespace hud {
struct RectOutlinePlacement {
    double x{},y{},scaleX{},scaleY{}; // Layer-local pixels per original raster pixel.
    bool valid() const {
        return std::isfinite(x)&&std::isfinite(y)&&std::isfinite(scaleX)&&std::isfinite(scaleY)&&scaleX>0&&scaleY>0;
    }
};
inline RectOutlinePlacement rectOutlinePlacement(const RenderItem& item,const RectOutlineRaster& raster,
    PixelRect bounds,double dpi) {
    const auto& g=item.geometry;const auto factor=dpi/96;
    const auto sx=(g.right-g.left)*factor/raster.spec.width;
    const auto sy=(g.bottom-g.top)*factor/raster.spec.height;
    // Rebased phase avoids subtracting two giant pivot-relative coordinates.
    return {g.window.left+g.left*factor-bounds.left-raster.x.maskBegin*sx,
        g.window.top+g.top*factor-bounds.top-raster.y.maskBegin*sy,sx,sy};
}
// Only the final image pixels are aligned. Scene coordinates, geometry and
// synthetic rectangle/group-outline parts retain their existing meaning.
struct ImagePixelPlacement {
    double left{},top{};
    float scaleX{},scaleY{},rasterX{},rasterY{},presentationX{1},presentationY{1};
    unsigned radius{},padding{};
    bool rasterized{};
};
inline double imageOutlineRadius(const RenderItem& item,float rasterX,float rasterY) {
    return item.outline && item.image?relativeOutlineWidth(item.outline->width,
        item.image->width*double(rasterX),item.image->height*double(rasterY)):0;
}
inline ImagePixelPlacement imagePixelPlacement(const RenderItem& item,double dpi) {
    const auto& g=item.geometry; const auto factor=dpi/96;
    ImagePixelPlacement value;
    value.left=g.window.left+g.left*factor; value.top=g.window.top+g.top*factor;
    value.scaleX=float((g.right-g.left)*factor/item.image->width);
    value.scaleY=float((g.bottom-g.top)*factor/item.image->height);
    value.rasterX=item.outlineRasterScale.x>0?float(item.outlineRasterScale.x):value.scaleX;
    value.rasterY=item.outlineRasterScale.y>0?float(item.outlineRasterScale.y):value.scaleY;
    // Nine-slice output uses the same stable logical raster as ordinary
    // images. Baking the transient presentation size here would preserve a
    // tiny surface and enlarge its pixels throughout the retained animation.
    if (primaryImagePart(item.part) || shadowImagePart(item.part)) {
        // Unlike round(), this tie rule also commutes with integer translations
        // across zero and negative monitor origins.
        if (item.filterMode==ImageFilterMode::Smooth && item.pixelSnapTarget && item.pixelSnapTarget->valid()) {
            // Snap once in the target pose, then carry its subpixel bias through
            // the same presentation scale. Snapping a 20% origin instead would
            // magnify that rounding error fivefold before the final full draw.
            const auto& target=*item.pixelSnapTarget;
            value.left+=(std::floor(target.left+0.5)-target.left)*double(value.scaleX)/target.scaleX;
            value.top+=(std::floor(target.top+0.5)-target.top)*double(value.scaleY)/target.scaleY;
        } else {
            value.left=std::floor(value.left+0.5); value.top=std::floor(value.top+0.5);
        }
        value.rasterized=item.nineSlice.enabled?
            (item.outline.has_value() || (item.filterMode==ImageFilterMode::Smooth &&
                (value.scaleX!=1 || value.scaleY!=1))):
            (item.outline.has_value() || value.rasterX!=1 || value.rasterY!=1);
    }
    const bool colorFill=primaryImagePart(item.part) && item.colorFill.active();
    constexpr auto maximumSide=D3D_FL9_1_REQ_TEXTURE2D_U_OR_V_DIMENSION;
    if (colorFill && !item.outline) {
        // Use the same destination and offscreen compositing path for large
        // direct images, with a bounded color-fill raster as the backing.
        const auto density=std::min({1.0,(maximumSide-8.0)/(item.image->width*double(value.rasterX)),
            (maximumSide-8.0)/(item.image->height*double(value.rasterY))});
        value.rasterX*=float(density);value.rasterY*=float(density);
    }
    value.rasterized|=colorFill;
    if (value.rasterized) {
        const auto radius=imageOutlineRadius(item,value.rasterX,value.rasterY);
        value.radius=static_cast<unsigned>(std::min(std::ceil(radius),
            double((std::numeric_limits<unsigned>::max)()-2)));
        value.padding=value.radius+2;
        value.presentationX=value.scaleX/value.rasterX;
        value.presentationY=value.scaleY/value.rasterY;
        // Preserve the existing direct-scaling path for oversized bare images.
        // 2048 includes padding and fits D3D feature level 9_1's texture limit.
        if (!colorFill && !item.outline && (std::ceil(item.image->width*double(value.rasterX))+value.padding*2>maximumSide ||
            std::ceil(item.image->height*double(value.rasterY))+value.padding*2>maximumSide)) {
            value.rasterized=false; value.padding=0; value.presentationX=value.presentationY=1;
        }
    }
    return value;
}
// Canonical nearest-neighbor source intervals. Both the uploaded raster and
// the native alpha region consume these exact edges, including half-pixel ties.
inline double imageRasterEdge(double source,float scale) {
    return std::ceil(source*double(scale)-0.5);
}
inline unsigned imageRasterSource(unsigned pixel,float scale,unsigned limit) {
    unsigned first{},last=limit;
    while (first<last) {
        const auto middle=first+(last-first)/2;
        if (imageRasterEdge(double(middle)+1,scale)<=pixel) first=middle+1;
        else last=middle;
    }
    return first<limit && imageRasterEdge(first,scale)<=pixel?first:limit;
}
inline D2D1_MATRIX_3X2_F imagePixelMatrix(const ImagePixelPlacement& p,PixelRect bounds) {
    return {p.rasterized?p.presentationX:p.scaleX,0,0,p.rasterized?p.presentationY:p.scaleY,
        float(p.left-bounds.left-p.padding*p.presentationX),float(p.top-bounds.top-p.padding*p.presentationY)};
}
inline D2D1_MATRIX_3X2_F imagePixelMatrix(const RenderItem& item,const ImagePixelPlacement& p,PixelRect bounds) {
    auto matrix=item.nineSlice.enabled?D2D1_MATRIX_3X2_F{
        p.rasterized?p.presentationX:1.0f,0,0,p.rasterized?p.presentationY:1.0f,
        float(p.left-bounds.left-p.padding*p.presentationX),
        float(p.top-bounds.top-p.padding*p.presentationY)}:imagePixelMatrix(p,bounds);
    // Mirror inside the existing image paint box, before object rotation.
    // The source raster and the object's input/layout geometry stay shared.
    if (item.flipX) {
        matrix._11=-matrix._11;
        matrix._31=float(2*(p.left-bounds.left)+item.image->width*double(p.scaleX))-matrix._31;
    }
    if (item.flipY) {
        matrix._22=-matrix._22;
        matrix._32=float(2*(p.top-bounds.top)+item.image->height*double(p.scaleY))-matrix._32;
    }
    return matrix;
}
inline void reflectImageRect(const RenderItem& item,const ImagePixelPlacement& p,
    double& left,double& top,double& right,double& bottom,double offsetX=0,double offsetY=0) {
    if (item.flipX) {
        const auto sum=2*(p.left-offsetX)+item.image->width*double(p.scaleX);
        const auto previous=left;left=sum-right;right=sum-previous;
    }
    if (item.flipY) {
        const auto sum=2*(p.top-offsetY)+item.image->height*double(p.scaleY);
        const auto previous=top;top=sum-bottom;bottom=sum-previous;
    }
}
inline Point imageShadowOrigin(const RenderItem& item,const ImagePixelPlacement& p,float scaleX,float scaleY) {
    // A reduced effect raster rounds outwards; keep its mirrored origin at
    // the same logical edge as the primary image instead of shifting it.
    return {p.left+(item.flipX?(item.image->width*double(p.scaleX)-
        std::ceil(item.image->width*double(scaleX))*p.scaleX/scaleX):0),
        p.top+(item.flipY?(item.image->height*double(p.scaleY)-
        std::ceil(item.image->height*double(scaleY))*p.scaleY/scaleY):0)};
}
inline bool imageSourceCropActive(const RenderItem& item) {
    return item.cropTop!=0 || item.cropBottom!=0 || item.cropLeft!=0 || item.cropRight!=0;
}
inline bool imageCropActive(const RenderItem& item) {
    return imageSourceCropActive(item) || item.displayCropLeft!=0 || item.displayCropRight!=0;
}
inline D2D1_RECT_F imageCropRect(const RenderItem& item,const ImagePixelPlacement& p,
    unsigned rasterWidth,unsigned rasterHeight) {
    if (item.nineSlice.enabled) {
        const double width=p.rasterized?std::max(0.0,double(rasterWidth)-2*p.padding):
            double(item.image->width)*p.scaleX;
        const double height=p.rasterized?std::max(0.0,double(rasterHeight)-2*p.padding):
            double(item.image->height)*p.scaleY;
        if (!imageSourceCropActive(item)) return {0,0,
            p.rasterized?float(rasterWidth):float(width),
            p.rasterized?float(rasterHeight):float(height)};
        const double left=width*item.cropLeft,top=height*item.cropTop;
        return {float(p.padding+left),float(p.padding+top),
            float(p.padding+std::max(left,width*(1-item.cropRight))),
            float(p.padding+std::max(top,height*(1-item.cropBottom)))};
    }
    const double width=item.image->width,height=item.image->height;
    if (!imageCropActive(item))
        return {0,0,p.rasterized?float(rasterWidth):float(width),
            p.rasterized?float(rasterHeight):float(height)};
    const auto left=width*item.cropLeft,top=height*item.cropTop;
    const auto right=std::max(left,width*(1-item.cropRight));
    const auto bottom=std::max(top,height*(1-item.cropBottom));
    D2D1_RECT_F source=p.rasterized?
        D2D1::RectF(float(p.padding+imageRasterEdge(left,p.rasterX)),
            float(p.padding+imageRasterEdge(top,p.rasterY)),
            float(p.padding+imageRasterEdge(right,p.rasterX)),
            float(p.padding+imageRasterEdge(bottom,p.rasterY))):
        D2D1::RectF(float(left),float(top),float(right),float(bottom));
    if (item.displayCropLeft!=0 || item.displayCropRight!=0) {
        // Bar fill is a display-space mask, independent of image orientation.
        const auto displayLeft=item.flipX?item.displayCropRight:item.displayCropLeft;
        const auto displayRight=item.flipX?item.displayCropLeft:item.displayCropRight;
        const auto maskLeft=p.rasterized?p.padding+width*displayLeft*p.rasterX:width*displayLeft;
        const auto maskRight=p.rasterized?p.padding+width*(1-displayRight)*p.rasterX:width*(1-displayRight);
        source.left=std::max(source.left,float(maskLeft));
        source.right=std::max(source.left,std::min(source.right,float(maskRight)));
    }
    return source;
}
inline double imagePixelEdge(double pixel,float scale,float translation) {
    // Match the actual float transform, including the intermediate rounding.
    const float scaled=float(pixel)*scale;
    return std::ceil(double(scaled+translation)-0.5);
}
// Negative image scales reverse endpoint order. Use the same float matrix
// and pixel-centre rounding for alpha regions and conservative paint bounds.
inline PixelRect imagePixelRect(const D2D1_MATRIX_3X2_F& matrix,
    double left,double top,double right,double bottom,PixelRect clip) {
    const auto x0=imagePixelEdge(left,matrix._11,matrix._31),x1=imagePixelEdge(right,matrix._11,matrix._31);
    const auto y0=imagePixelEdge(top,matrix._22,matrix._32),y1=imagePixelEdge(bottom,matrix._22,matrix._32);
    return {int(std::clamp(std::min(x0,x1),double(clip.left),double(clip.right))),
        int(std::clamp(std::min(y0,y1),double(clip.top),double(clip.bottom))),
        int(std::clamp(std::max(x0,x1),double(clip.left),double(clip.right))),
        int(std::clamp(std::max(y0,y1),double(clip.top),double(clip.bottom)))};
}
struct ImageShadowRaster {
    float scaleX{},scaleY{};
    double effectScale{};
    unsigned width{},height{};
};
inline std::optional<ImageShadowRaster> imageShadowRaster(const RenderItem& item,
    float requestedX,float requestedY,unsigned limit) {
    if (!item.image || !item.shadow.valid() || !item.shadow.enabled || item.shadow.opacity<=0 ||
        !std::isfinite(requestedX) || !std::isfinite(requestedY) || requestedX<=0 || requestedY<=0 ||
        !std::isfinite(item.shadowRasterScale) || item.shadowRasterScale<=0 || limit<16) return {};
    const auto halo=item.shadow.blur+item.shadow.spread+item.shadow.distance+4;
    const auto estimateX=double(item.image->width)*requestedX+2*halo*item.shadowRasterScale;
    const auto estimateY=double(item.image->height)*requestedY+2*halo*item.shadowRasterScale;
    if (!std::isfinite(estimateX) || !std::isfinite(estimateY) || estimateX<=0 || estimateY<=0) return {};
    // Floor extrusion adds a one-pixel border and directional rounding before
    // the shared blur/spread pass; retain room for those effect-only pixels.
    const auto reserve=item.shadow.type==ImageShadowType::Floor?12.0:8.0;
    const auto reduction=std::min({1.0,(double(limit)-reserve)/estimateX,(double(limit)-reserve)/estimateY});
    if (!std::isfinite(reduction) || reduction<=0) return {};
    ImageShadowRaster raster;
    raster.scaleX=float(requestedX*reduction);raster.scaleY=float(requestedY*reduction);
    raster.effectScale=item.shadowRasterScale*reduction;
    if (!std::isfinite(raster.scaleX) || !std::isfinite(raster.scaleY) ||
        !std::isfinite(raster.effectScale) || raster.scaleX<=0 || raster.scaleY<=0 || raster.effectScale<=0) return {};
    const auto width=std::ceil(double(item.image->width)*raster.scaleX);
    const auto height=std::ceil(double(item.image->height)*raster.scaleY);
    if (!std::isfinite(width) || !std::isfinite(height) || width<1 || height<1 ||
        width>limit || height>limit) return {};
    raster.width=static_cast<unsigned>(width);raster.height=static_cast<unsigned>(height);
    return raster;
}
inline std::optional<PixelRect> imageShadowPaintBounds(const RenderItem& item,PixelRect bounds,double dpi) {
    if (!item.image || !shadowImagePart(item.part) || !item.shadow.enabled || item.shadow.opacity<=0 ||
        !item.shadow.valid() || !std::isfinite(item.shadowRasterScale) || item.shadowRasterScale<=0) return {};
    const auto p=imagePixelPlacement(item,dpi);
    const auto width=double(item.image->width),height=double(item.image->height);
    const auto rasterX=item.outlineRasterScale.x>0?item.outlineRasterScale.x:p.scaleX;
    const auto rasterY=item.outlineRasterScale.y>0?item.outlineRasterScale.y:p.scaleY;
    const auto raster=imageShadowRaster(item,float(rasterX),float(rasterY),2048);
    if (!raster) return {};
    auto left=item.nineSlice.enabled?raster->width*item.cropLeft:
        imageRasterEdge(width*item.cropLeft,raster->scaleX);
    auto right=item.nineSlice.enabled?raster->width*(1-item.cropRight):
        imageRasterEdge(std::max(width*item.cropLeft,width*(1-item.cropRight)),raster->scaleX);
    auto top=item.nineSlice.enabled?raster->height*item.cropTop:
        imageRasterEdge(height*item.cropTop,raster->scaleY);
    auto bottom=item.nineSlice.enabled?raster->height*(1-item.cropBottom):
        imageRasterEdge(std::max(height*item.cropTop,height*(1-item.cropBottom)),raster->scaleY);
    if (left>=right || top>=bottom) return {};
    if (item.flipX) {const auto previous=left;left=raster->width-right;right=raster->width-previous;}
    if (item.flipY) {const auto previous=top;top=raster->height-bottom;bottom=raster->height-previous;}
    const auto origin=imageShadowOrigin(item,p,raster->scaleX,raster->scaleY);
    const auto ratioX=p.scaleX/raster->scaleX,ratioY=p.scaleY/raster->scaleY;
    const auto dipX=raster->effectScale*ratioX,dipY=raster->effectScale*ratioY;
    const auto angle=item.shadow.angleRadians();
    const auto dx=item.shadow.distance*std::cos(angle)*dipX;
    const auto dy=item.shadow.distance*std::sin(angle)*dipY;
    const auto halo=item.shadow.blur+item.shadow.spread+2;
    const bool floor=item.shadow.type==ImageShadowType::Floor && item.shadow.floor.fill;
    double x0=origin.x+left*ratioX+(floor?std::min(0.0,dx):dx)-halo*dipX;
    double x1=origin.x+right*ratioX+(floor?std::max(0.0,dx):dx)+halo*dipX;
    double y0=origin.y+top*ratioY+(floor?std::min(0.0,dy):dy)-halo*dipY;
    double y1=origin.y+bottom*ratioY+(floor?std::max(0.0,dy):dy)+halo*dipY;
    if (!std::isfinite(x0) || !std::isfinite(x1) || !std::isfinite(y0) || !std::isfinite(y1)) return {};
    if (std::remainder(item.geometry.rotation,360.0)!=0) {
        const auto radians=std::remainder(item.geometry.rotation,360.0)*3.14159265358979323846/180;
        const auto cosine=std::cos(radians),sine=std::sin(radians);
        double minX=std::numeric_limits<double>::infinity(),minY=minX,maxX=-minX,maxY=-minX;
        for (const auto x:{x0,x1}) for (const auto y:{y0,y1}) {
            const auto ox=x-item.geometry.pivotPixels.x,oy=y-item.geometry.pivotPixels.y;
            const auto rx=item.geometry.pivotPixels.x+cosine*ox-sine*oy;
            const auto ry=item.geometry.pivotPixels.y+sine*ox+cosine*oy;
            minX=std::min(minX,rx);minY=std::min(minY,ry);
            maxX=std::max(maxX,rx);maxY=std::max(maxY,ry);
        }
        x0=minX;y0=minY;x1=maxX;y1=maxY;
    }
    const auto clampX=[&](double v) { return int(std::clamp(v,double(bounds.left),double(bounds.right))); };
    const auto clampY=[&](double v) { return int(std::clamp(v,double(bounds.top),double(bounds.bottom))); };
    const PixelRect result{clampX(std::floor(x0)),clampY(std::floor(y0)),clampX(std::ceil(x1)),clampY(std::ceil(y1))};
    return result.width()>0 && result.height()>0?std::optional(result):std::nullopt;
}
inline std::optional<PixelRect> imagePixelPaintBounds(const RenderItem& item,PixelRect bounds,double dpi) {
    // Shadow regions are built from the current frame's alpha runs, not this
    // conservative effect rectangle, so empty margins stay click-through.
    if (shadowImagePart(item.part)) return {};
    if (!item.image || !primaryImagePart(item.part) || item.text) return {};
    if (std::remainder(item.geometry.rotation,360.0)!=0) return item.geometry.window;
    const auto p=imagePixelPlacement(item,dpi);
    if (item.nineSlice.enabled) {
        const auto width=double(item.image->width)*p.scaleX;
        const auto height=double(item.image->height)*p.scaleY;
        const auto padding=p.rasterized?p.radius*p.presentationX:0.0;
        auto x0=p.left+(imageCropActive(item)?width*item.cropLeft:-padding);
        auto x1=p.left+(imageCropActive(item)?width*(1-item.cropRight):width+padding);
        auto y0=p.top+(imageCropActive(item)?height*item.cropTop:-padding);
        auto y1=p.top+(imageCropActive(item)?height*(1-item.cropBottom):height+padding);
        reflectImageRect(item,p,x0,y0,x1,y1);
        const PixelRect result{int(std::clamp(std::floor(x0),double(bounds.left),double(bounds.right))),
            int(std::clamp(std::floor(y0),double(bounds.top),double(bounds.bottom))),
            int(std::clamp(std::ceil(x1),double(bounds.left),double(bounds.right))),
            int(std::clamp(std::ceil(y1),double(bounds.top),double(bounds.bottom)))};
        return result.width()>0 && result.height()>0?std::optional(result):std::nullopt;
    }
    const auto width=p.rasterized?std::ceil(double(item.image->width)*p.rasterX):double(item.image->width);
    const auto height=p.rasterized?std::ceil(double(item.image->height)*p.rasterY):double(item.image->height);
    if (width<=0 || height<=0) return {};
    const auto m=imagePixelMatrix(item,p,bounds);
    const PixelRect clip{0,0,bounds.width(),bounds.height()};
    const auto local=imagePixelRect(m,p.padding-p.radius,p.padding-p.radius,
        p.padding+width+p.radius,p.padding+height+p.radius,clip);
    const PixelRect result{bounds.left+local.left,bounds.top+local.top,bounds.left+local.right,bounds.top+local.bottom};
    if (result.width()<=0 || result.height()<=0) return {};
    if (!imageCropActive(item)) return result;
    const auto crop=imageCropRect(item,p,0,0);
    const auto cropLocal=imagePixelRect(m,crop.left,crop.top,crop.right,crop.bottom,clip);
    const PixelRect cropped{bounds.left+cropLocal.left,bounds.top+cropLocal.top,
        bounds.left+cropLocal.right,bounds.top+cropLocal.bottom};
    const PixelRect clipped{std::max(result.left,cropped.left),std::max(result.top,cropped.top),
        std::min(result.right,cropped.right),std::min(result.bottom,cropped.bottom)};
    return clipped.width()>0 && clipped.height()>0?std::optional(clipped):std::nullopt;
}
}
