#pragma once

#include "native/domains/rendering/image_nine_slice_layout.hpp"
#include "native/resource_fallback.hpp"
#include "scene_object.hpp"

namespace hud {

struct ImageBodyPixels {
    const std::uint8_t* data;
    unsigned stride;
};

inline std::optional<ImageBodyPixels> imageBodyPixels(const DecodedImage& image) {
    if (!image.width || !image.height) return {};
    if (image.atlas.empty()) {
        if (image.stride/4<image.width || image.pixels.size()<std::size_t(image.stride)*image.height) return {};
        return ImageBodyPixels{image.pixels.data(),image.stride};
    }
    if (image.frames.size()!=1) return {};
    const auto& frame=image.frames.front();
    if (frame.page>=image.atlas.size()) return {};
    const auto& page=image.atlas[frame.page];
    if (frame.x>page.width || frame.y>page.height ||
        image.width>page.width-frame.x || image.height>page.height-frame.y ||
        page.stride/4<page.width || page.pixels.size()<std::size_t(page.stride)*page.height) return {};
    return ImageBodyPixels{page.pixels.data()+std::size_t(frame.y)*page.stride+std::size_t(frame.x)*4,page.stride};
}

inline std::optional<double> nineSliceSourcePosition(const ImageNineSliceAxis& axis,double position) {
    for (std::size_t section=0;section<3;++section) {
        const auto end=axis.destination[section+1];
        const auto span=end-axis.destination[section];
        if (position>=end || span<=0) continue;
        const auto sourceSpan=axis.source[section+1]-axis.source[section];
        if (sourceSpan<=0) return {};
        return axis.source[section]+(position-axis.destination[section])*sourceSpan/span;
    }
    return {};
}

// Use the existing CPU source and the image's unrotated paint box. Smooth
// interpolation may cover neighboring source texels, so this is a point sample.
inline bool imageBodyCoversPoint(const ImageComponent& component,const DecodedImage& image,
    ImageBodyPixels pixels,const Geometry& paint,const Screen& screen,Point point,double borderScale,unsigned grid) {
    if (point.x<paint.window.left || point.x>=paint.window.right ||
        point.y<paint.window.top || point.y>=paint.window.bottom) return false;

    const auto factor=screen.renderFactor();
    const auto width=(paint.right-paint.left)*factor;
    const auto height=(paint.bottom-paint.top)*factor;
    if (!(width>0 && height>0)) return true;
    // The scene rotation helper uses y-up coordinates. Applied to a y-down
    // pixel vector with the same angle, it undoes the rendered rotation.
    Point pixel{point.x+0.5,point.y+0.5};
    if (paint.rotation!=0) {
        const auto offset=rotateScenePoint({pixel.x-paint.pivotPixels.x,pixel.y-paint.pivotPixels.y},paint.rotation);
        pixel={offset.x+paint.pivotPixels.x,offset.y+paint.pivotPixels.y};
    }
    const auto left=std::floor(paint.window.left+paint.left*factor+0.5);
    const auto top=std::floor(paint.window.top+paint.top*factor+0.5);
    const auto x=pixel.x-left;
    const auto y=pixel.y-top;
    const auto u=component.flipX?1-x/width:x/width;
    const auto v=component.flipY?1-y/height:y/height;
    if (!(u>=component.cropLeft && u<1-component.cropRight &&
          v>=component.cropTop && v<1-component.cropBottom)) return false;

    auto sourceX=u*image.width;
    auto sourceY=v*image.height;
    if (image.atlas.empty() && component.nineSlice.enabled) {
        const auto layout=imageNineSliceLayout(component.nineSlice,grid?grid:image.width,grid?grid:image.height,
            width,height,borderScale,borderScale);
        if (!layout) return true;
        const auto slicedX=nineSliceSourcePosition(layout->x,u*width);
        const auto slicedY=nineSliceSourcePosition(layout->y,v*height);
        if (!slicedX || !slicedY) return false;
        sourceX=*slicedX;
        sourceY=*slicedY;
    } else if (grid) {
        sourceX=u*grid;
        sourceY=v*grid;
    }
    if (grid) {
        // The static pixel grid picks the source texel at each cell center.
        sourceX=(std::floor(sourceX)+0.5)*image.width/grid;
        sourceY=(std::floor(sourceY)+0.5)*image.height/grid;
    }
    const auto ix=std::min(image.width-1,static_cast<unsigned>(sourceX));
    const auto iy=std::min(image.height-1,static_cast<unsigned>(sourceY));
    return pixels.data[std::size_t(iy)*pixels.stride+std::size_t(ix)*4+3]!=0;
}

} // namespace hud
