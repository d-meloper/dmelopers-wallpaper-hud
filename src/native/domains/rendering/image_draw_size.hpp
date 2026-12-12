#pragma once

#include "core/object.hpp"
#include "decoded_image.hpp"

namespace hud {
enum class ImageFit { Stretch, Contain };

inline Point imageDrawSize(Point box,const DecodedImage* image,ImageFit fit) {
    if (fit==ImageFit::Stretch || !image || !image->originalWidth() || !image->originalHeight()) return box;
    const auto widthScale=box.x/image->originalWidth();
    const auto heightScale=box.y/image->originalHeight();
    if (widthScale<=heightScale) return {box.x,image->originalHeight()*widthScale};
    return {image->originalWidth()*heightScale,box.y};
}
}
