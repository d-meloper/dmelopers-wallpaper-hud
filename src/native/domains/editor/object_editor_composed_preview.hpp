#pragma once
#include "native/domains/rendering/renderer.hpp"
#include <wincodec.h>
#include <algorithm>
#include <span>
#include <tuple>

namespace hud {
struct ObjectEditorComposedPreview {
    struct Frame {
        RenderItem image;
        std::optional<RenderItem> shadow;
    };

    std::string viewId,session,styleToken,target;
    std::uint64_t version{},paintId{},revision{1};
    unsigned imagePart{};
    std::weak_ptr<const DecodedImage> source;
    Microsoft::WRL::ComPtr<IWICImagingFactory> pngFactory;
    double dpi{};

    bool ownsSourcePaint(const RenderItem& item) const {
        const auto original=source.lock();
        return original && item.id==paintId && item.part==imagePart && item.image &&
            (original==item.image || original==item.imageSource.lock());
    }

    bool record(std::span<const std::vector<RenderItem>> layers,const DecodedImage* displayRaster,double nextDpi) {
        const auto original=source.lock();
        if (original) for (const auto& layer:layers) {
            const auto primary=std::ranges::find_if(layer,[&](const RenderItem& item) {
                return item.id==paintId && item.part==imagePart && item.image &&
                    (item.image==original || item.image.get()==displayRaster || item.imageSource.lock()==original);
            });
            if (primary==layer.end()) continue;
            const auto effect=std::ranges::find_if(layer,[&](const RenderItem& item) {
                return item.id==paintId && item.part==imagePart+imageShadowPart && item.image &&
                    (item.image==original || item.imageSource.lock()==original);
            });
            return update(&*primary,effect==layer.end()?nullptr:&*effect,nextDpi);
        }
        return update(nullptr,nullptr,nextDpi);
    }

    bool update(const RenderItem* nextImage,const RenderItem* nextShadow,double nextDpi) {
        if (dpi==nextDpi && image_.matches(nextImage) && shadow_.matches(nextShadow)) return false;
        image_=Layer(nextImage);
        shadow_=Layer(nextShadow);
        dpi=nextDpi;
        ++revision;
        return true;
    }

    std::optional<Frame> frame(std::size_t animationFrame) const {
        auto image=image_.restore(animationFrame);
        if (!image) return {};
        return Frame{std::move(*image),shadow_.restore(animationFrame)};
    }
private:
    struct Layer {
        std::optional<RenderItem> paint;
        std::weak_ptr<const DecodedImage> raster;

        explicit Layer(const RenderItem* item=nullptr) {
            if (!item) return;
            paint=*item;
            // The scene owns the exact raster supplied to each draw.
            raster=paint->image;
            paint->image.reset();
        }

        std::optional<RenderItem> restore(std::size_t animationFrame) const {
            auto pixels=raster.lock();
            if (!paint || !pixels) return {};
            auto item=*paint;
            item.image=std::move(pixels);
            item.frame=item.image->animated()?animationFrame:0;
            return item;
        }

        static auto values(const RenderItem& item) {
            const auto& g=item.geometry;
            return std::tie(g.window,g.left,g.top,g.right,g.bottom,g.rotation,g.pivotPixels.x,g.pivotPixels.y,
                item.opacity,item.outline,item.outlineRasterScale.x,item.outlineRasterScale.y,
                item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,item.displayCropLeft,item.displayCropRight,
                item.shadow,item.shadowRasterScale,item.filterMode,item.nineSlice,item.pixelSnapTarget,item.flipX,item.flipY,
                item.detailSceneOwned,item.colorFill);
        }

        bool matches(const RenderItem* next) const {
            if (!paint || !next) return !paint && !next;
            // The editor GIF clock supplies the frame independently.
            return raster.lock()==next->image && values(*paint)==values(*next);
        }
    };
    Layer image_,shadow_;
};
} // namespace hud
