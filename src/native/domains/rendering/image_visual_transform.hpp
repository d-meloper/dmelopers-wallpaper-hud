#pragma once
#include "image_draw_size.hpp"
#include "native/domains/scene/scene_object.hpp"
#include <algorithm>
#include <span>
#include <vector>

namespace hud {
// An Item keeps the same image fit when its Slot attachment changes.
inline ImageFit objectImageFit(const SceneObject& object) {
    const auto* item=object.item();
    return item && !item->stretchImage && object.componentEnabled(ComponentType::Item)?ImageFit::Contain:ImageFit::Stretch;
}

class ImageScalePreview {
public:
    void synchronize(std::optional<std::span<const ObjectId>> refresh,
        std::optional<std::uint64_t> editorVersion) {
        if (!editorVersion) {
            objects_.clear();
        } else if (refresh) {
            objects_.assign(refresh->begin(),refresh->end());
            version_=*editorVersion;
        } else if (version_!=*editorVersion) {
            objects_.clear();
        }
    }
    bool pending() const { return !objects_.empty(); }
    bool contains(ObjectId id) const { return std::ranges::binary_search(objects_,id); }
private:
    std::vector<ObjectId> objects_; // Sorted by the edit path before publication.
    std::uint64_t version_{};
};

// Image presentation has its own paint box. Object geometry remains the sole
// authority for input, selection, children, layout and offscreen placement bounds.
inline bool imageVisualTransformed(const ImageComponent& image) {
    return image.offsetX!=0 || image.offsetY!=0 || image.scale!=1;
}
struct ImageVisualFrame {
    Point centre, size;
    double offsetScale, rotation;
};
inline std::optional<ImageVisualFrame> imageVisualFrame(const SceneObject& object,const Object& display,
    const Screen& viewport,double itemSurfaceScale=1,std::optional<Point> localSize={},ImageFit imageFit=ImageFit::Stretch) {
    if (!validTransform(display) || !std::isfinite(itemSurfaceScale) || itemSurfaceScale<=0) return {};
    const auto layout=viewport.layoutFactor();
    ImageVisualFrame frame{viewport.toPixels({display.x,display.y}),
        {(localSize?localSize->x:object.object.width)*display.scale*layout,
            (localSize?localSize->y:object.object.height)*display.scale*layout},
        display.scale/itemSurfaceScale*layout,display.rotation};
    if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) && object.basic.rectangle->fillViewport) {
        const auto bounds=viewport.pixels;
        frame.centre={bounds.left+bounds.width()/2.0,bounds.top+bounds.height()/2.0};
        frame.size={double(bounds.width()),double(bounds.height())};
        frame.rotation=0;
    }
    frame.size=imageDrawSize(frame.size,object.image().get(),imageFit);
    return frame;
}
inline std::optional<Geometry> imageVisualGeometry(const SceneObject& object,const Object& display,
    const Screen& screen,double itemSurfaceScale=1,std::optional<Point> localSize={},ImageFit imageFit=ImageFit::Stretch) {
    if (!object.basic.image || !object.componentEnabled(ComponentType::Image)) return {};
    const auto& image=*object.basic.image;
    if (!validImageVisualTransform(image.offsetX,image.offsetY,image.scale) || image.scale==0 ||
        !std::isfinite(itemSurfaceScale) || itemSurfaceScale<=0) return {};
    if (!imageVisualTransformed(image) && imageFit==ImageFit::Stretch) return objectGeometry(object,display,screen);
    const auto viewport=screen.forMonitor(display.monitorId);
    const auto frame=imageVisualFrame(object,display,viewport,itemSurfaceScale,localSize,imageFit);
    if (!frame) return {};
    // The Slot surface's extra Item scale and the image's own scale enlarge
    // pixels around their centre; neither multiplies this position correction.
    // Match the object's local coordinates: positive Y points upwards.
    const auto dx=image.offsetX*frame->offsetScale,dy=-image.offsetY*frame->offsetScale;
    const auto halfWidth=frame->size.x*image.scale/2,halfHeight=frame->size.y*image.scale/2;
    const auto centre=frame->centre;
    return rotatedPixelGeometry(centre.x-halfWidth+dx,centre.y-halfHeight+dy,
        centre.x+halfWidth+dx,centre.y+halfHeight+dy,viewport,frame->rotation,centre);
}
}
