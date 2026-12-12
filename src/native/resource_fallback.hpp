#pragma once

#include "native/domains/rendering/decoded_image.hpp"
#include <algorithm>
#include <cmath>

namespace hud {
// This marker belongs only to a transient decoded image. A missing resource's
// declared path and image settings remain in the scene and are never replaced.
inline constexpr wchar_t missingResourceName[]=L"[DMeloper's Wallpaper HUD missing resource]";
inline bool isMissingResourceImage(const DecodedImage& image) noexcept {
    return image.storagePath.starts_with(L"missing-resource://v1/") &&
        image.originalName==missingResourceName;
}
inline constexpr unsigned missingObjectColor=0x20B2AA;
inline std::shared_ptr<const DecodedImage> missingObjectImage() {
    static const auto image=[] {
        auto value=std::make_shared<DecodedImage>();
        value->width=1;value->height=1;value->stride=4;
        value->originalName=missingResourceName;
        value->storagePath=L"missing-resource://v1/object";
        value->pixels={0xAA,0xB2,0x20,0xFF};
        return value;
    }();
    return image;
}

inline std::shared_ptr<DecodedImage> missingResourceImage(unsigned width=64,unsigned height=64) {
    width=std::clamp(width,1u,512u);height=std::clamp(height,1u,512u);
    auto image=std::make_shared<DecodedImage>();
    image->width=width;image->height=height;image->stride=width*4;
    image->originalName=missingResourceName;
    // Distinct transient content identity prevents a baked particle cache for
    // the original managed path from hiding the placeholder after file loss.
    image->storagePath=L"missing-resource://v1/"+std::to_wstring(width)+L"x"+std::to_wstring(height);
    image->pixels.resize(std::size_t(image->stride)*height);
    const auto tile=std::max(1u,std::min(width,height)/8);
    for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
        auto* pixel=image->pixels.data()+std::size_t(y)*image->stride+x*4;
        const bool cross=std::abs(double(x)/width-double(y)/height)<0.045 ||
            std::abs(double(x)/width+double(y)/height-1)<0.045;
        const bool light=((x/tile)^(y/tile))&1;
        pixel[0]=cross?245:light?105:35;
        pixel[1]=cross?245:light?35:20;
        pixel[2]=cross?245:light?200:65;
        pixel[3]=255;
    }
    return image;
}
} // namespace hud
