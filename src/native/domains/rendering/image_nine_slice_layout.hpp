#pragma once

#include "image_nine_slice.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace hud {

// Source cuts are image pixels. Destination cuts are positions in the image's
// output raster, before the object's whole-image rotation is applied.
struct ImageNineSliceAxis {
    std::array<double,4> source{};
    std::array<double,4> destination{};

    double map(double value) const {
        value=std::clamp(value,source.front(),source.back());
        for (unsigned section=0;section<3;++section) {
            if (value>source[section+1] && section<2) continue;
            const auto span=source[section+1]-source[section];
            return span>0?destination[section]+(value-source[section])*
                (destination[section+1]-destination[section])/span:destination[section+1];
        }
        return destination.back();
    }
};

struct ImageNineSliceLayout {
    ImageNineSliceAxis x,y;
};

inline std::array<double,4> imageNineSliceSourceCuts(unsigned size,std::uint32_t nearInset,
    std::uint32_t farInset) {
    return {0,double(nearInset),double(size-farInset),double(size)};
}

// Align two skins once in source pixels. The normal renderer can then reuse
// exactly the same layout and output transform for either image.
inline std::optional<ImageNineSliceLayout> matchImageNineSliceGrid(const ImageNineSlice& source,
    unsigned sourceWidth,unsigned sourceHeight,const ImageNineSlice& target,
    unsigned targetWidth,unsigned targetHeight) {
    if (!source.enabled || !target.enabled || !validImageNineSlice(source,sourceWidth,sourceHeight) ||
        !validImageNineSlice(target,targetWidth,targetHeight)) return {};
    return ImageNineSliceLayout{
        {imageNineSliceSourceCuts(sourceWidth,source.left,source.right),
            imageNineSliceSourceCuts(targetWidth,target.left,target.right)},
        {imageNineSliceSourceCuts(sourceHeight,source.top,source.bottom),
            imageNineSliceSourceCuts(targetHeight,target.top,target.bottom)}};
}

inline std::optional<ImageNineSliceAxis> imageNineSliceAxis(unsigned sourceSize,
    std::uint32_t nearInset,std::uint32_t farInset,double destinationSize,double borderScale) {
    if (!sourceSize || std::uint64_t(nearInset)+farInset>=sourceSize ||
        !std::isfinite(destinationSize) || destinationSize<=0 ||
        destinationSize>=std::numeric_limits<float>::max() ||
        !std::isfinite(borderScale) || borderScale<=0) return {};
    ImageNineSliceAxis result;
    result.source=imageNineSliceSourceCuts(sourceSize,nearInset,farInset);
    const auto nearSize=double(nearInset)*borderScale;
    const auto farSize=double(farInset)*borderScale;
    if (!std::isfinite(nearSize) || !std::isfinite(farSize)) return {};
    double nearOutput=nearSize,farOutput=farSize;
    if (nearSize+farSize>destinationSize) {
        const auto ratio=destinationSize/(nearSize+farSize);
        nearOutput*=ratio;farOutput*=ratio;
    }
    // Both adjacent patches use these exact cuts. Quantizing once prevents a
    // fractional display scale from opening a one-pixel seam between them.
    const auto cutNear=std::clamp(std::floor(nearOutput+0.5),0.0,destinationSize);
    const auto cutFar=std::clamp(std::floor(destinationSize-farOutput+0.5),cutNear,destinationSize);
    result.destination={0,cutNear,cutFar,destinationSize};
    return result;
}

inline std::optional<ImageNineSliceLayout> imageNineSliceLayout(const ImageNineSlice& value,
    unsigned sourceWidth,unsigned sourceHeight,double destinationWidth,double destinationHeight,
    double borderScaleX,double borderScaleY) {
    if (!value.enabled || !validImageNineSlice(value,sourceWidth,sourceHeight)) return {};
    if (!std::isfinite(destinationWidth) || !std::isfinite(destinationHeight) ||
        destinationWidth<=0 || destinationHeight<=0 ||
        !std::isfinite(borderScaleX) || !std::isfinite(borderScaleY) ||
        borderScaleX<=0 || borderScaleY<=0) return {};
    if (value.borderMode==ImageNineSliceBorderMode::FitShorterAxis) {
        const auto fit=std::min(destinationWidth/(sourceWidth*borderScaleX),
            destinationHeight/(sourceHeight*borderScaleY));
        if (!std::isfinite(fit) || fit<=0) return {};
        borderScaleX*=fit;
        borderScaleY*=fit;
    }
    const auto horizontalBorder=(double(value.left)+value.right)*borderScaleX;
    const auto verticalBorder=(double(value.top)+value.bottom)*borderScaleY;
    if (!std::isfinite(horizontalBorder) || !std::isfinite(verticalBorder)) return {};
    // Preserve the proportional small-target fit at density 1. Applying density
    // before that fit cancels values below 1 whenever one axis is already full.
    double fit=1;
    if (horizontalBorder>destinationWidth) fit=std::min(fit,destinationWidth/horizontalBorder);
    if (verticalBorder>destinationHeight) fit=std::min(fit,destinationHeight/verticalBorder);
    // A zero density takes the same limit as thickening the borders until
    // they fill each axis. Use the fitted scale before dividing to avoid overflow.
    const auto adjustedScale=[&](double borderScale,double insets,double destination) {
        const auto scaled=borderScale*fit;
        if (insets==0) return scaled;
        const auto limit=destination/insets;
        if (value.borderDensity==0 || scaled/limit>=value.borderDensity) return limit;
        return scaled/value.borderDensity;
    };
    const auto adjustedScaleX=adjustedScale(borderScaleX,double(value.left)+value.right,destinationWidth);
    const auto adjustedScaleY=adjustedScale(borderScaleY,double(value.top)+value.bottom,destinationHeight);
    auto x=imageNineSliceAxis(sourceWidth,value.left,value.right,destinationWidth,adjustedScaleX);
    auto y=imageNineSliceAxis(sourceHeight,value.top,value.bottom,destinationHeight,adjustedScaleY);
    if (!x || !y) return {};
    return ImageNineSliceLayout{*x,*y};
}

} // namespace hud
