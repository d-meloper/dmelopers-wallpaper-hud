#pragma once
#include "native/domains/rendering/decoded_image.hpp"
#include "image_assets.hpp"

namespace hud {

struct SceneImageUses {
    bool exact{},ordinary{};

    template<class Image>
    void add(const Image& value,bool authoring=false) {
        const bool special=value.nineSlice.enabled || value.pixelGrid;
        exact|=special || authoring;
        ordinary|=!special;
    }

    ImageDecodeIntent intent() const {
        return exact?(ordinary?ImageDecodeIntent::ExactWithDisplay:ImageDecodeIntent::Exact):ImageDecodeIntent::SceneDisplay;
    }
};

inline bool sceneImagePrepared(const DecodedImage& image,ImageDecodeIntent intent) {
    if (!image.atlas.empty() || image.sourceKey.empty()) return true;
    const bool exact=image.width==image.originalWidth() && image.height==image.originalHeight();
    const bool display=std::max(image.width,image.height)<=initialSceneImageSide || bool(image.displayFallback);
    switch (intent) {
    case ImageDecodeIntent::Exact: return exact;
    case ImageDecodeIntent::SceneDisplay: return display;
    case ImageDecodeIntent::ExactWithDisplay: return exact && display;
    }
    return false;
}
} // namespace hud
