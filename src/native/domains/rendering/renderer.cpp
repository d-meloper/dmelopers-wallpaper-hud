#include "renderer.hpp"
#include "text_runtime.hpp"
#include "image_pixel_placement.hpp"
#include "image_visual_transform.hpp"
#include "image_resample.hpp"
#include "native/resource_fallback.hpp"
#include "image_shadow_mask.hpp"
#include "rectangle.hpp"
#include "text_scene.hpp"
#include "native/domains/editor/group_outline.hpp"
#include "hover_feedback_geometry.hpp"
#include "native/logging_system.hpp"
#include "native/domains/animation/animation_loop_clip.hpp"

#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <new>
#include <limits>
#include <set>
#include <atomic>
#include <tuple>
#include <cstring>

namespace hud {
using Microsoft::WRL::ComPtr;

#define HUD_TRY(call) do { const HRESULT hr_ = (call); if (FAILED(hr_)) return hr_; } while (false)

static std::uint64_t nextOpacityLoopGeneration() {
    static std::atomic<std::uint64_t> next{1};
    auto value=next.load(std::memory_order_relaxed);
    while (value && value<(std::numeric_limits<std::uint64_t>::max)()) {
        if (next.compare_exchange_weak(value,value+1,std::memory_order_relaxed)) return value;
    }
    return 0; // Exhaustion disables autonomous admission rather than reusing an identity.
}

static D2D1_MATRIX_3X2_F itemMatrix(D2D1_MATRIX_3X2_F base,const Geometry& geometry,PixelRect bounds) {
    if (std::remainder(geometry.rotation,360.0)==0) return base;
    const auto pivot=D2D1::Point2F(float(geometry.pivotPixels.x-bounds.left),
        float(geometry.pivotPixels.y-bounds.top));
    return D2D1::Matrix3x2F(base._11,base._12,base._21,base._22,base._31,base._32)*
        D2D1::Matrix3x2F::Rotation(
        float(std::remainder(geometry.rotation,360.0)),pivot);
}

static bool sameMatrix(const D2D1_MATRIX_3X2_F& a,const D2D1_MATRIX_3X2_F& b) {
    return a._11==b._11 && a._12==b._12 && a._21==b._21 &&
        a._22==b._22 && a._31==b._31 && a._32==b._32;
}

static D2D1_MATRIX_3X2_F shadowItemMatrix(const RenderItem& item,const ImagePixelPlacement& pixels,
    PixelRect bounds,float scaleX,float scaleY,float left,float top) {
    // The effect mask is mirrored before floor detection and lighting.
    const auto origin=imageShadowOrigin(item,pixels,scaleX,scaleY);
    const float ratioX=pixels.scaleX/scaleX,ratioY=pixels.scaleY/scaleY;
    const D2D1_MATRIX_3X2_F base{ratioX,0,0,ratioY,
        float(origin.x-bounds.left)+left*ratioX,float(origin.y-bounds.top)+top*ratioY};
    return itemMatrix(base,item.geometry,bounds);
}

std::optional<ImagePixelSnapTarget> RenderingSystem::pixelSnapTarget(const SceneObject& object,const Object& target,
    const Screen& screen,double itemSurfaceScale,ImageFit imageFit) {
    if (!object.basic.image || !object.componentEnabled(ComponentType::Image) || !object.image() ||
        object.basic.image->pixelGrid || object.basic.image->filterMode!=ImageFilterMode::Smooth) return {};
    const auto geometry=imageVisualGeometry(object,target,screen,itemSurfaceScale,{},imageFit);
    if (!geometry) return {};
    const auto factor=screen.renderFactor();
    const ImagePixelSnapTarget result{geometry->window.left+geometry->left*factor,
        geometry->window.top+geometry->top*factor,
        float((geometry->right-geometry->left)*factor/object.image()->width),
        float((geometry->bottom-geometry->top)*factor/object.image()->height)};
    return result.valid()?std::optional(result):std::nullopt;
}

static std::optional<OutlineStyle> composedOutline(const SceneObject& object,std::optional<bool> feedback,
    const ImageStylePreview* imageStyle) {
    if (feedback.value_or(false))
        return object.basic.hoverFeedback?object.basic.hoverFeedback->outlineStyle:OutlineStyle{};
    if (!object.componentEnabled(ComponentType::Outline)) return {};
    if (imageStyle && imageStyle->outline) {
        if (feedback.value_or(imageStyle->outline->enabled) && imageStyle->outline->style.width>0)
            return imageStyle->outline->style;
        return {};
    }
    const auto& outline=object.basic.outline;
    if (outline && feedback.value_or(outline->enabled) && outline->resolved.width>0)
        return outline->resolved;
    return {};
}

bool usesImageDisplayTiers(const SceneObject& object) {
    if (!object.basic.image || !object.componentEnabled(ComponentType::Image)) return false;
    const auto& component=*object.basic.image;
    const auto& image=component.image;
    return image && image->width && image->height && image->atlas.empty() && !image->sourceKey.empty() &&
        !component.nineSlice.enabled && !component.pixelGrid && !isMissingResourceImage(*image);
}

unsigned imageDisplayTier(const DecodedImage& image,const ImageRasterBasis& basis) {
    const auto sourceWidth=image.originalWidth(),sourceHeight=image.originalHeight();
    const auto sourceSide=std::max(sourceWidth,sourceHeight);
    if (!sourceWidth || !sourceHeight || !(basis.width>0) || !(basis.height>0) ||
        !std::isfinite(basis.width) || !std::isfinite(basis.height)) return 0;
    const auto neededWidth=std::min(basis.width,double(sourceWidth));
    const auto neededHeight=std::min(basis.height,double(sourceHeight));
    for (const auto limit:{initialSceneImageSide,256u}) {
        const auto size=imageDisplayExtent(sourceWidth,sourceHeight,limit);
        if (size.width>=neededWidth && size.height>=neededHeight) return std::min(limit,sourceSide);
    }
    return std::min(maximumSceneImageSide,sourceSide);
}

static Point sceneImageRasterSize(const SceneObject& object,double logicalFactor,const Screen& viewport,ImageFit imageFit) {
    const bool fillViewport=object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) &&
        object.basic.rectangle->fillViewport;
    return imageDrawSize(fillViewport?Point{double(viewport.pixels.width()),double(viewport.pixels.height())}:
        Point{object.object.width*logicalFactor,object.object.height*logicalFactor},
        object.basic.image?object.basic.image->image.get():nullptr,imageFit);
}

ImageRasterBasis RenderingSystem::imageRasterBasis(const SceneObject& object,const Object& stablePose,const Screen& screen,
    ImageFit imageFit) {
    if (!object.basic.image) return {};
    const auto viewport=screen.forMonitor(stablePose.monitorId);
    const auto logicalFactor=stablePose.scale*viewport.layoutFactor();
    const auto size=sceneImageRasterSize(object,logicalFactor,viewport,imageFit);
    const auto componentScale=object.basic.image->scale;
    return {size.x*componentScale,size.y*componentScale,logicalFactor*componentScale};
}

void RenderingSystem::composeObject(const SceneObject& object,const Object& display,const Object& logicalWorld,
    const Screen& screen,const std::optional<Geometry>& cachedGeometry,bool animatedGeometry,
    float opacity,std::vector<RenderItem>& destination,std::vector<Geometry>& placements,double itemSurfaceScale,
    const std::optional<ImagePixelSnapTarget>& snapTarget,std::optional<bool> outlineOverride,bool stableImageRaster,
    const ImageStylePreview* imageStyle,ImageFit imageFit,const ImageDisplayRaster& imageRaster) {
    if (opacity<=0) return;
    const bool feedbackOutline=outlineOverride.value_or(false);
    const auto outline=composedOutline(object,outlineOverride,imageStyle);
    if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle)) {
        if (auto rectangle=rectangleRenderItem(object,display,screen,opacity)) {
            rectangle->baseOpacity=static_cast<float>(object.basic.rectangle->opacity);
            placements.push_back(rectangle->geometry); destination.push_back(std::move(*rectangle));
        }
    }
    const auto appendText=[&] {
        if (object.componentEnabled(ComponentType::Text)) {
            if (auto text=textRenderItem(object,display,screen,opacity,logicalWorld.scale)) {
                text->baseOpacity=1.0f;
                if (const auto bounds=textVisualGeometry(object,display,screen,logicalWorld.scale)) placements.push_back(*bounds);
                destination.push_back(std::move(*text));
            }
        }
    };
    if (object.slotGroup() && object.componentEnabled(ComponentType::ObjectGroup) && outline) {
        for (auto& item:slotGroupOutlineItems(object,display,screen,*outline,true,logicalWorld.scale*screen.forMonitor(display.monitorId).layoutFactor())) {
            item.opacity=opacity;
            item.baseOpacity=1.0f;
            if(item.rectMask){
                item.rectOutlineDynamic=animatedGeometry;
            }
            placements.push_back(item.geometry); destination.push_back(std::move(item));
        }
    }
    if (feedbackOutline) {
        if (const auto bounds=hoverFeedbackRectangleOutlineBounds(object))
            for (auto& item:rectangularOutlineItems(object,display,screen,*outline,*bounds,logicalWorld.scale*screen.forMonitor(display.monitorId).layoutFactor())) {
                item.opacity=opacity;item.baseOpacity=1.0f;
                if(item.rectMask){
                    item.rectOutlineDynamic=animatedGeometry;
                }
                placements.push_back(item.geometry);destination.push_back(std::move(item));
            }
    }
    if (!object.basic.image || !object.componentEnabled(ComponentType::Image) || object.basic.image->scale==0) { appendText(); return; }
    if (object.image() && isMissingResourceImage(*object.image())) {
        if (const auto geometry=objectGeometry(object,display,screen)) {
            RenderItem fallback{object.id,rectanglePixel(missingObjectColor),*geometry,0,
                object.object.loadOrder,std::nullopt,0,opacity};
            fallback.sortingLayer=display.sortingLayer;
            placements.push_back(*geometry);destination.push_back(std::move(fallback));
        }
        appendText();return;
    }
    const bool useCachedGeometry=imageFit==ImageFit::Stretch && !imageVisualTransformed(*object.basic.image) &&
        !animatedGeometry && !(object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle)) &&
        !(object.basic.text && object.componentEnabled(ComponentType::Text));
    const auto g=useCachedGeometry?cachedGeometry:imageVisualGeometry(object,display,screen,itemSurfaceScale,{},imageFit);
    if (!g) { appendText(); return; }
    const auto viewport=screen.forMonitor(display.monitorId);
    const auto& component=*object.basic.image;
    const auto logicalFactor=logicalWorld.scale*viewport.layoutFactor();
    const auto rasterSize=sceneImageRasterSize(object,logicalFactor,viewport,imageFit);
    std::optional<PixelRect> shadowBounds;
    if (const auto& source=component.image) {
        const bool displayTier=imageRaster.image && usesImageDisplayTiers(object) &&
            imageRaster.image->sourceKey==source->sourceKey && imageRaster.image->width && imageRaster.image->height;
        const auto& painted=displayTier?imageRaster.image:source;
        const auto& shadow=imageStyle && imageStyle->shadow?*imageStyle->shadow:component.shadow;
        const auto& nineSlice=imageStyle && imageStyle->nineSlice?*imageStyle->nineSlice:component.nineSlice;
        // Reuse normal-size backing while the retained visual applies the
        // live adjustment. A frozen tiered basis also retains effect backing.
        const auto rasterScaleFactor=stableImageRaster && !outline && !nineSlice.enabled &&
            !shadow.enabled?1.0:component.scale;
        auto basis=ImageRasterBasis{rasterSize.x*rasterScaleFactor,rasterSize.y*rasterScaleFactor,
            logicalFactor*component.scale};
        if (displayTier && imageRaster.frozenBasis) basis=*imageRaster.frozenBasis;
        if (displayTier && basis.width>0 && basis.height>0) {
            // Keep large GPU bakes bounded and avoid enlarging a temporary
            // lower-quality raster before the higher tier is available.
            const bool reducedSource=painted->width<source->originalWidth() || painted->height<source->originalHeight();
            const auto limitWidth=double(reducedSource?painted->width:maximumSceneImageSide);
            const auto limitHeight=double(reducedSource?painted->height:maximumSceneImageSide);
            const auto outlineWidth=outline?relativeOutlineWidth(outline->width,basis.width,basis.height):0.0;
            constexpr auto surfaceLimit=D3D_FL9_1_REQ_TEXTURE2D_U_OR_V_DIMENSION-8;
            const auto density=std::min({1.0,limitWidth/basis.width,limitHeight/basis.height,
                surfaceLimit/(std::max(basis.width,basis.height)+outlineWidth*2)});
            basis.width*=density;basis.height*=density;basis.shadowScale*=density;
        }
        const Point rasterScale{basis.width/painted->width,basis.height/painted->height};
        RenderItem imageItem{object.id,painted,*g,component.frame(),
            object.object.loadOrder,outline,0,opacity,rasterScale,display.sortingLayer};
        if (painted!=source) imageItem.imageSource=source;
        imageItem.baseOpacity=1.0f;
        imageItem.cropTop=object.basic.image->cropTop;imageItem.cropBottom=object.basic.image->cropBottom;
        imageItem.cropLeft=object.basic.image->cropLeft;imageItem.cropRight=object.basic.image->cropRight;
        imageItem.shadow=shadow;
        imageItem.flipX=object.basic.image->flipX;imageItem.flipY=object.basic.image->flipY;
        imageItem.shadowRasterScale=basis.shadowScale;
        imageItem.filterMode=object.basic.image->pixelGrid?ImageFilterMode::Nearest:object.basic.image->filterMode;
        if (imageItem.filterMode==ImageFilterMode::Smooth && snapTarget && snapTarget->valid()) {
            imageItem.pixelSnapTarget=snapTarget;
            if (painted!=source) {
                imageItem.pixelSnapTarget->scaleX*=float(source->width)/painted->width;
                imageItem.pixelSnapTarget->scaleY*=float(source->height)/painted->height;
            }
        }
        if (imageItem.image->atlas.empty() && !isMissingResourceImage(*imageItem.image))
            imageItem.nineSlice=nineSlice;
        if (imageItem.shadow.enabled && imageItem.shadow.opacity>0 &&
            imageItem.cropLeft+imageItem.cropRight<1 && imageItem.cropTop+imageItem.cropBottom<1) {
            auto shadowItem=imageItem; shadowItem.part=imageShadowPart;
            shadowBounds=imageShadowPaintBounds(shadowItem,screen.desktopBounds(),viewport.dpi);
            destination.push_back(std::move(shadowItem));
        }
        imageItem.colorFill=imageStyle && imageStyle->colorFill?*imageStyle->colorFill:component.colorFill;
        destination.push_back(std::move(imageItem));
    }
    auto placement=*g;
    if (outline) {
        const auto padding=std::ceil(relativeOutlineWidth(outline->width,rasterSize.x*component.scale,rasterSize.y*component.scale))+2;
        const auto pad=static_cast<int>(std::min(padding,double(std::numeric_limits<int>::max()/2)));
        const auto r=g->window;
        placement.window={std::max(screen.desktopBounds().left,r.left-pad),std::max(screen.desktopBounds().top,r.top-pad),
            std::min(screen.desktopBounds().right,r.right+pad),std::min(screen.desktopBounds().bottom,r.bottom+pad)};
    }
    if (shadowBounds) {
        auto& r=placement.window;
        r={std::min(r.left,shadowBounds->left),std::min(r.top,shadowBounds->top),
            std::max(r.right,shadowBounds->right),std::max(r.bottom,shadowBounds->bottom)};
    }
    placements.push_back(placement);
    appendText();
}

void RenderCompositionCache::append(const SceneObject& object,const Object& display,const Object& logicalWorld,
    const Screen& screen,const std::optional<Geometry>& cachedGeometry,bool animatedGeometry,
    float opacity,bool cacheEligible,bool allowReuse,
    std::vector<RenderItem>& destination,std::vector<Geometry>& placements,double itemSurfaceScale,
    const std::optional<ImagePixelSnapTarget>& snapTarget,std::optional<bool> outlineOverride,bool stableImageRaster,
    const ImageStylePreview* imageStyle,ImageFit imageFit,const ImageDisplayRaster& imageRaster) {
    if (!screen_ || *screen_!=screen) {
        clear();
        screen_=screen;
    }
    const auto sameGeometry=[](const std::optional<Geometry>& a,const std::optional<Geometry>& b) {
        if (a.has_value()!=b.has_value()) return false;
        if (!a) return true;
        return a->window==b->window && a->left==b->left && a->top==b->top &&
            a->right==b->right && a->bottom==b->bottom && a->rotation==b->rotation &&
            a->pivotPixels.x==b->pivotPixels.x && a->pivotPixels.y==b->pivotPixels.y;
    };
    const unsigned componentMask=(object.componentEnabled(ComponentType::Image)?1u:0u) |
        (object.componentEnabled(ComponentType::Text)?2u:0u) |
        (object.componentEnabled(ComponentType::Rectangle)?4u:0u) |
        (object.componentEnabled(ComponentType::Outline)?8u:0u) |
        (object.componentEnabled(ComponentType::ObjectGroup)?16u:0u);
    const auto* sourceImage=object.basic.image && object.componentEnabled(ComponentType::Image)?object.basic.image->image.get():nullptr;
    const auto sourceFrame=object.basic.image && object.componentEnabled(ComponentType::Image)?object.basic.image->frame():0;
    std::optional<ImagePaintProperties> imageProperties;
    if (const auto& image=object.basic.image;sourceImage) {
        imageProperties=ImagePaintProperties{{image->offsetX,image->offsetY,image->scale,
            image->cropTop,image->cropBottom,image->cropLeft,image->cropRight},
            imageStyle && imageStyle->shadow?*imageStyle->shadow:image->shadow,
            imageStyle && imageStyle->nineSlice?*imageStyle->nineSlice:image->nineSlice,
            imageStyle && imageStyle->colorFill?*imageStyle->colorFill:image->colorFill,
            image->filterMode,image->pixelGrid,image->flipX,image->flipY};
    }
    const auto outline=composedOutline(object,outlineOverride,imageStyle);
    if (cacheEligible && allowReuse) {
        if (const auto found=entries_.find(object.id);found!=entries_.end()) {
            const auto& entry=found->second;
            if (entry.display==display && entry.logicalWorld==logicalWorld &&
                sameGeometry(entry.geometry,cachedGeometry) && entry.animatedGeometry==animatedGeometry &&
                entry.sourceImage==sourceImage && entry.sourceFrame==sourceFrame &&
                entry.displayImage==imageRaster.image.get() && entry.frozenBasis==imageRaster.frozenBasis &&
                entry.preparedText==object.preparedText.get() && entry.componentMask==componentMask &&
                entry.imageProperties==imageProperties && entry.stableImageRaster==stableImageRaster &&
                entry.itemSurfaceScale==itemSurfaceScale && entry.imageFit==imageFit && entry.pixelSnapTarget==snapTarget &&
                entry.outline==outline && entry.feedbackOutline==outlineOverride.value_or(false)) {
                const auto first=destination.size();
                destination.insert(destination.end(),entry.items.begin(),entry.items.end());
                for (auto i=first;i<destination.size();++i)
                    destination[i].opacity=destination[i].baseOpacity.value_or(destination[i].opacity)*opacity;
                placements.insert(placements.end(),entry.placements.begin(),entry.placements.end());
                ++reuses_;
                return;
            }
        }
    }
    ++recompositions_;
    if (!cacheEligible) {
        entries_.erase(object.id);
        RenderingSystem::composeObject(object,display,logicalWorld,screen,cachedGeometry,
            animatedGeometry,opacity,destination,placements,itemSurfaceScale,snapTarget,outlineOverride,stableImageRaster,imageStyle,imageFit,imageRaster);
        return;
    }
    Entry entry;
    entry.display=display;
    entry.logicalWorld=logicalWorld;
    entry.geometry=cachedGeometry;
    entry.animatedGeometry=animatedGeometry;
    entry.sourceImage=sourceImage;
    entry.displayImage=imageRaster.image.get();
    entry.frozenBasis=imageRaster.frozenBasis;
    entry.sourceFrame=sourceFrame;
    entry.preparedText=object.preparedText.get();
    entry.componentMask=componentMask;
    entry.imageProperties=imageProperties;
    entry.stableImageRaster=stableImageRaster;entry.itemSurfaceScale=itemSurfaceScale;
    entry.imageFit=imageFit;
    entry.pixelSnapTarget=snapTarget;
    entry.outline=outline;
    entry.feedbackOutline=outlineOverride.value_or(false);
    RenderingSystem::composeObject(object,display,logicalWorld,screen,cachedGeometry,
        animatedGeometry,1.0f,entry.items,entry.placements,itemSurfaceScale,snapTarget,outlineOverride,stableImageRaster,imageStyle,imageFit,imageRaster);
    const auto first=destination.size();
    destination.insert(destination.end(),entry.items.begin(),entry.items.end());
    for (auto i=first;i<destination.size();++i)
        destination[i].opacity=destination[i].baseOpacity.value_or(destination[i].opacity)*opacity;
    placements.insert(placements.end(),entry.placements.begin(),entry.placements.end());
    entries_.insert_or_assign(object.id,std::move(entry));
}

HRESULT RenderingSystem::initialize(HWND window) {
    const auto token = diagnostics_ ? diagnostics_->token() : 0;
    const auto checked=[](HRESULT code) {
        if (FAILED(code)) try { HUD_LOG_EVENT(LogLevel::Error,"render","initialize_failed",
            {{"hresult",static_cast<std::int32_t>(code)},{"errorCode","RENDER_INIT_FAILED"}}); } catch (...) {}
        return code;
    };
    HUD_TRY(checked(counted(DiagnosticEvent::DeviceCreate, D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                              D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                              D3D11_SDK_VERSION, &d3d_, nullptr, nullptr), token)));
    ComPtr<IDXGIDevice> dxgi;
    HUD_TRY(checked(d3d_.As(&dxgi)));
    ComPtr<IDXGIAdapter> adapter;
    HUD_TRY(checked(dxgi->GetAdapter(&adapter)));
    adapter.As(&memoryAdapter_); // optional process-local video-memory diagnostics
    DXGI_ADAPTER_DESC description{};
    HUD_TRY(checked(adapter->GetDesc(&description)));
    description_ = L"GPU · " + std::wstring(description.Description) +
                   L" · Direct2D / DirectComposition";
    HUD_TRY(checked(adapter->GetParent(IID_PPV_ARGS(&dxgiFactory_))));
    HUD_TRY(checked(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                              d2dFactory_.GetAddressOf())));
    HUD_TRY(checked(d2dFactory_->CreateDevice(dxgi.Get(), &d2d_)));
    HUD_TRY(checked(d2d_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_)));
    HUD_TRY(checked(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition_))));
    opacityLoopGeneration_=nextOpacityLoopGeneration();
    rectDeviceGeneration_=nextOpacityLoopGeneration();
    opacityLoopFaulted_=opacityLoopDetachPending_=false;
    primaryWindow_=window;
    HUD_TRY(checked(counted(DiagnosticEvent::Commit, composition_->Commit(), token)));
    ++compositionCommits_;
    HUD_LOG_EVENT(LogLevel::Info,"render","initialized");
    return S_OK;
}

HRESULT RenderingSystem::upload(std::shared_ptr<const DecodedImage> owner, Asset& asset) {
    if (!owner->atlas.empty()) return uploadAtlas(std::move(owner), asset);
    const auto& image = *owner;
    DiagnosticScope timing(diagnostics_, DiagnosticTime::PrepareSubmit);
    const auto token = diagnostics_ ? diagnostics_->token() : 0;
    if (!context_) return E_UNEXPECTED;
    ComPtr<ID2D1Bitmap1> bitmap;
    const auto properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96, 96);
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(image.width, image.height),
                                    image.pixels.data(), image.stride,
                                    &properties, &bitmap));
    // Keep image pixels at source resolution. Moving, clipping and scaling do
    // not resize this buffer or render its pixels again.
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = image.width;
    description.Height = image.height;
    description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    description.Scaling = DXGI_SCALING_STRETCH;
    description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    ComPtr<IDXGISwapChain1> next;
    HUD_TRY(counted(DiagnosticEvent::SwapchainCreate,
        dxgiFactory_->CreateSwapChainForComposition(d3d_.Get(), &description, nullptr, &next), token));
    ComPtr<IDXGISurface> backbuffer;
    HUD_TRY(next->GetBuffer(0, IID_PPV_ARGS(&backbuffer)));
    const auto targetProperties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96, 96);
    ComPtr<ID2D1Bitmap1> targetBitmap;
    HUD_TRY(context_->CreateBitmapFromDxgiSurface(backbuffer.Get(), &targetProperties, &targetBitmap));
    context_->SetTarget(targetBitmap.Get());
    struct ResetTarget {
        ID2D1DeviceContext* context;
        ~ResetTarget() { context->SetTarget(nullptr); }
    } reset{context_.Get()};
    context_->SetDpi(96, 96);
    context_->BeginDraw();
    context_->Clear(D2D1::ColorF(0, 0, 0, 0));
    context_->DrawBitmap(bitmap.Get(), D2D1::RectF(0, 0, static_cast<float>(image.width),
                                                 static_cast<float>(image.height)),
                          1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    ++bitmapDrawCalls_; // actual public D2D command, not physical driver draw calls
    if (diagnostics_) diagnostics_->event(DiagnosticEvent::DrawBitmap, false, token); // void API, no success result
    HUD_TRY(counted(DiagnosticEvent::ImageRedraw, context_->EndDraw(), token));
    HUD_TRY(counted(DiagnosticEvent::Present, next->Present(1, 0), token));
    ++submissions_;

    asset = Asset{std::move(owner), std::move(next), {}};
    return S_OK;
}

HRESULT RenderingSystem::uploadAtlas(std::shared_ptr<const DecodedImage> owner, Asset& asset) {
    DiagnosticScope timing(diagnostics_, DiagnosticTime::PrepareSubmit);
    const auto token = diagnostics_ ? diagnostics_->token() : 0;
    Asset next;
    next.image = owner;
    for (const auto& page : owner->atlas) {
        if (page.width > context_->GetMaximumBitmapSize() || page.height > context_->GetMaximumBitmapSize())
            return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
        ComPtr<ID2D1Bitmap1> bitmap;
        const auto sourceProperties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        HUD_TRY(context_->CreateBitmap(D2D1::SizeU(page.width, page.height), page.pixels.data(),
                                      page.stride, &sourceProperties, &bitmap));
        ComPtr<IDCompositionSurface> surface;
        HUD_TRY(composition_->CreateSurface(page.width, page.height, DXGI_FORMAT_B8G8R8A8_UNORM,
                                            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface));
        ComPtr<IDXGISurface> targetSurface;
        POINT offset{};
        HUD_TRY(surface->BeginDraw(nullptr, IID_PPV_ARGS(&targetSurface), &offset));
        struct FinishSurface {
            IDCompositionSurface* surface; ID2D1DeviceContext* context; bool finished{};
            ~FinishSurface() { context->SetTarget(nullptr); if (!finished) surface->EndDraw(); }
        } finish{surface.Get(), context_.Get()};
        ComPtr<ID2D1Bitmap1> targetBitmap;
        const auto targetProperties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        HUD_TRY(context_->CreateBitmapFromDxgiSurface(targetSurface.Get(), &targetProperties, &targetBitmap));
        context_->SetTarget(targetBitmap.Get());
        context_->SetDpi(96, 96);
        context_->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x), static_cast<float>(offset.y)));
        context_->BeginDraw();
        context_->PushAxisAlignedClip(D2D1::RectF(0, 0, static_cast<float>(page.width), static_cast<float>(page.height)),
                                      D2D1_ANTIALIAS_MODE_ALIASED);
        context_->Clear(D2D1::ColorF(0, 0, 0, 0));
        context_->DrawBitmap(bitmap.Get(), D2D1::RectF(0, 0, static_cast<float>(page.width), static_cast<float>(page.height)),
                              1, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        context_->PopAxisAlignedClip();
        ++bitmapDrawCalls_;
        if (diagnostics_) diagnostics_->event(DiagnosticEvent::DrawBitmap, false, token);
        const auto drawResult = context_->EndDraw();
        context_->SetTransform(D2D1::Matrix3x2F::Identity());
        context_->SetTarget(nullptr);
        HUD_TRY(counted(DiagnosticEvent::ImageRedraw, drawResult, token));
        const auto surfaceResult = surface->EndDraw();
        finish.finished = true;
        HUD_TRY(surfaceResult);
        ++submissions_;
        next.atlas.push_back(std::move(surface));
    }
    asset = std::move(next);
    return S_OK;
}

HRESULT RenderingSystem::drawScene(std::span<const RenderItem> items, PixelRect bounds, double dpi) {
    const RenderLayer layer{primaryWindow_,items,bounds};
    return drawLayers(std::span(&layer,1),dpi);
}
void RenderingSystem::invalidatePresentation() {
    // SetOpacity(animation) copies the function. Clearing only our COM builder
    // would leave that copy running on a reused visual.
    (void)clearOpacityLoops(false);
    opacityLoopGeneration_=nextOpacityLoopGeneration();
    ++presentationEpoch_;
    if (!presentationEpoch_) ++presentationEpoch_;
    presentationVisuals_.clear();retainedPresentationVisuals_.clear();
}
HRESULT RenderingSystem::rebuildPresentation(std::span<const RenderLayer> inputs) try {
    std::size_t count{};
    for (const auto& input:inputs) count+=input.items.size();
    std::vector<PresentationVisual> views;views.reserve(count);
    std::vector<RetainedPresentationVisual> retained;retained.reserve(count);
    for (const auto& input:inputs) {
        const auto found=layers_.find(input.window);
        if (found==layers_.end() || found->second.invalid) return E_UNEXPECTED;
        auto& layer=found->second;
        for (const auto& item:input.items) {
            if (item.frozenViewport) continue;
            const auto visual=layer.visuals.find({item.id,item.part,item.viewport});
            if (visual==layer.visuals.end() || !visual->second.handle || !visual->second.matrix) return E_UNEXPECTED;
            views.push_back({input.window,item.id,item.part,views.size(),
                std::clamp(item.baseOpacity.value_or(item.opacity),0.0f,1.0f),*visual->second.matrix,
                visual->second.opacity.value_or(1.0f)});
            retained.push_back({&layer,&visual->second});
        }
    }
    presentationVisuals_=std::move(views);retainedPresentationVisuals_=std::move(retained);
    ++presentationCounters_.registryRebuilds;
    return S_OK;
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }

HRESULT RenderingSystem::preparePresentation(std::uint64_t epoch,std::span<const std::size_t> indices) {
    if (!context_ || !composition_) return E_UNEXPECTED;
    if (epoch!=presentationEpoch_) return S_FALSE;
    if (++presentationBatch_==0) {invalidatePresentation();return S_FALSE;}
    // Validate the complete batch before creating or attaching any effect.
    for (const auto index:indices) {
        if (index>=retainedPresentationVisuals_.size()) return S_FALSE;
        auto& retained=retainedPresentationVisuals_[index];
        if (!retained.layer || retained.layer->invalid || !retained.visual || !retained.visual->handle ||
            !retained.visual->matrix) return S_FALSE;
        if (retained.seen==presentationBatch_) return E_INVALIDARG;
        retained.seen=presentationBatch_;
    }
    const auto fail=[&](HRESULT code) {
        for (auto& [_,layer]:layers_) layer.invalid=true;
        invalidatePresentation();return code;
    };
    bool dirty=false;
    for (const auto index:indices) {
        auto& visual=*retainedPresentationVisuals_[index].visual;
        if (visual.opacityEffect) continue;
        auto code=composition_->CreateEffectGroup(&visual.opacityEffect);
        if (FAILED(code)) return fail(code);
        ++presentationCounters_.effectCreations;
        code=visual.opacityEffect->SetOpacity(visual.opacity.value_or(1.0f));
        if (FAILED(code)) return fail(code);
        code=visual.handle->SetEffect(visual.opacityEffect.Get());
        if (FAILED(code)) return fail(code);
        dirty=true;
    }
    if (dirty) {
        compositionDirty_=true;
        const auto code=flushComposition();
        if (FAILED(code)) return fail(code);
    }
    return S_OK;
}

HRESULT RenderingSystem::updatePresentation(std::uint64_t epoch,std::span<const PresentationUpdate> updates) {
    if (!context_ || !composition_) return E_UNEXPECTED;
    if (epoch!=presentationEpoch_) return S_FALSE;
    if (++presentationBatch_==0) {invalidatePresentation();return S_FALSE;}
    // No allocation, map rebuild, resource collection or GPU creation belongs
    // in this path. A stale or incomplete admission falls back before mutation.
    for (const auto& update:updates) {
        if (update.index>=retainedPresentationVisuals_.size()) return S_FALSE;
        auto& retained=retainedPresentationVisuals_[update.index];
        if (!retained.layer || retained.layer->invalid || !retained.visual ||
            !retained.visual->handle || !retained.visual->opacityEffect || !retained.visual->matrix) return S_FALSE;
        if (retained.visual->opacityLoopOwned) return S_FALSE;
        if (retained.seen==presentationBatch_) return E_INVALIDARG;
        retained.seen=presentationBatch_;
        if (!std::isfinite(update.opacity) || update.opacity<0 || update.opacity>1) return E_INVALIDARG;
        if (update.transform) {
            const auto& matrix=*update.transform;
            if (!std::isfinite(matrix._11) || !std::isfinite(matrix._12) || !std::isfinite(matrix._21) ||
                !std::isfinite(matrix._22) || !std::isfinite(matrix._31) || !std::isfinite(matrix._32)) return E_INVALIDARG;
        }
    }
    const auto fail=[&](HRESULT code) {
        for (auto& [_,layer]:layers_) layer.invalid=true;
        invalidatePresentation();return code;
    };
    bool dirty=false;
    std::uint64_t changed{};
    for (const auto& update:updates) {
        auto& visual=*retainedPresentationVisuals_[update.index].visual;
        const auto opacity=presentationVisuals_[update.index].baseOpacity*update.opacity;
        bool modified=false;
        if (visual.opacity!=opacity) {
            const auto code=visual.opacityEffect->SetOpacity(opacity);
            if (FAILED(code)) return fail(code);
            visual.opacity=opacity;presentationVisuals_[update.index].opacity=opacity;modified=true;
        }
        if (update.transform && !sameMatrix(*visual.matrix,*update.transform)) {
            const auto code=visual.handle->SetTransform(*update.transform);
            if (FAILED(code)) return fail(code);
            visual.matrix=*update.transform;modified=true;
        }
        if (modified) {dirty=true;++changed;}
    }
    if (dirty || compositionDirty_) {
        compositionDirty_=true;
        const auto code=flushComposition();
        if (FAILED(code)) return fail(code);
    }
    ++presentationCounters_.batches;
    presentationCounters_.visualUpdates+=changed;
    return S_OK;
}

std::optional<OpacityLoopClock> RenderingSystem::opacityLoopClock() const {
    if (!composition_ || !context_ || !opacityLoopGeneration_) return {};
    DCOMPOSITION_FRAME_STATISTICS statistics{};
    if (FAILED(composition_->GetFrameStatistics(&statistics)) ||
        !statistics.currentCompositionRate.Numerator || !statistics.currentCompositionRate.Denominator) return {};
    OpacityLoopClock clock;clock.rendererGeneration=opacityLoopGeneration_;
    clock.compositionRate=statistics.currentCompositionRate;
    if (!QueryPerformanceFrequency(&clock.frequency) || clock.frequency.QuadPart<=0) return {};
    const auto before=std::chrono::steady_clock::now();
    if (!QueryPerformanceCounter(&clock.counter)) return {};
    const auto after=std::chrono::steady_clock::now();
    clock.sampledAt=before+(after-before)/2;
    return clock;
}

void RenderingSystem::acknowledgeOpacityLoopRecovery() {
    if (!context_ || !composition_ || compositionDirty_ || opacityLoopDetachPending_ || !opacityLoops_.empty()) return;
    for (const auto& [_,layer]:layers_) if (layer.invalid) return;
    opacityLoopFaulted_=false;
}

void RenderingSystem::updateOpacityLoopScalar(const OpacityLoopBinding& binding,float opacity,bool nativeOwned) {
    if (binding.epoch_!=presentationEpoch_ || binding.visualIndex_>=retainedPresentationVisuals_.size() ||
        binding.visualIndex_>=presentationVisuals_.size()) return;
    auto& retained=retainedPresentationVisuals_[binding.visualIndex_];
    if (!retained.visual || retained.visual->opacityEffect.Get()!=binding.effect_.Get()) return;
    retained.visual->opacity=opacity;retained.visual->opacityLoopOwned=nativeOwned;
    presentationVisuals_[binding.visualIndex_].opacity=opacity;
}

HRESULT RenderingSystem::bindOpacityLoop(std::uint64_t epoch,std::size_t index,const LoopNativeToken& token,
    const AnimationLoopClip& clip,double phaseMs,const OpacityLoopClock& clock,float nonIdleFactor,bool commit) try {
    if (!context_ || !composition_) return E_UNEXPECTED;
    if (opacityLoopFaulted_) return S_FALSE;
    if (epoch!=presentationEpoch_ || !opacityLoopGeneration_ || clock.rendererGeneration!=opacityLoopGeneration_ ||
        token.rendererGeneration!=opacityLoopGeneration_ || index>=retainedPresentationVisuals_.size() ||
        index>=presentationVisuals_.size()) return S_FALSE;
    if (!token.owner.valid() || !token.preparationGeneration || clock.frequency.QuadPart<=0 ||
        !std::isfinite(nonIdleFactor) || nonIdleFactor<0 || nonIdleFactor>1 ||
        presentationVisuals_[index].objectId!=token.owner.objectId) return E_INVALIDARG;
    for (const auto& binding:opacityLoops_) if (binding.epoch_==epoch && binding.visualIndex_==index)
        return binding.token_==token && !binding.pendingCleared_?S_OK:S_FALSE;
    if (opacityLoops_.size()>=opacityLoopLimit) return S_FALSE;
    auto& retained=retainedPresentationVisuals_[index];
    if (!retained.layer || retained.layer->invalid || !retained.visual || !retained.visual->handle ||
        !retained.visual->matrix || retained.visual->opacityLoopOwned) return S_FALSE;
    const auto playback=prepareOpacityLoopPlayback(clip,phaseMs);
    if (!playback) return S_FALSE;
    auto& visual=*retained.visual;
    const auto& view=presentationVisuals_[index];
    const auto factor=view.baseOpacity*nonIdleFactor;
    if (!(factor>0) || !std::isfinite(factor)) return S_FALSE;
    // Complete all potentially throwing CPU allocation before binding a native
    // property. There is no unowned copied animation on a later allocation error.
    if (opacityLoops_.size()==opacityLoops_.capacity())
        opacityLoops_.reserve(std::min(opacityLoopLimit,std::max<std::size_t>(1,opacityLoops_.capacity()*2)));
    OpacityLoopBinding pending(token,epoch,index,view.window);
    pending.baseOpacity_=view.baseOpacity;
    HUD_TRY(composition_->CreateAnimation(&pending.animation_));
    HUD_TRY(pending.animation_->Reset());
    HUD_TRY(pending.animation_->SetAbsoluteBeginTime(clock.counter));
    for (const auto& segment:playback->segments) {
        auto coefficients=segment.coefficients;
        for (auto& coefficient:coefficients) coefficient*=factor;
        if (!animation_loop_clip_detail::nativeCoefficients(coefficients)) return S_FALSE;
        HUD_TRY(pending.animation_->AddCubic(segment.begin,static_cast<float>(coefficients[0]),
            static_cast<float>(coefficients[1]),static_cast<float>(coefficients[2]),static_cast<float>(coefficients[3])));
    }
    // A repeat tail with no End is an infinite function. Every bind has its own
    // builder and absolute epoch; mutable native phase is never shared.
    HUD_TRY(pending.animation_->AddRepeat(playback->cycleSeconds,playback->cycleSeconds));
    pending.lastOpacity_=std::clamp(static_cast<float>(playback->segments.front().coefficients[0]*factor),0.0f,1.0f);
    if (epoch!=presentationEpoch_ || token.rendererGeneration!=opacityLoopGeneration_) return S_FALSE;
    const auto rollbackOpacity=visual.opacity.value_or(view.opacity);
    if (!visual.opacityEffect) {
        ComPtr<IDCompositionEffectGroup> effect;
        HUD_TRY(composition_->CreateEffectGroup(&effect));
        HUD_TRY(effect->SetOpacity(rollbackOpacity));
        HUD_TRY(visual.handle->SetEffect(effect.Get()));
        visual.opacityEffect=std::move(effect);++presentationCounters_.effectCreations;
        compositionDirty_=true;
    }
    pending.effect_=visual.opacityEffect;
    const auto bound=pending.effect_->SetOpacity(pending.animation_.Get());
    if (FAILED(bound)) {
        opacityLoopFaulted_=true;retained.layer->invalid=true;
        opacityLoops_.push_back(std::move(pending));return bound;
    }
    visual.opacityLoopOwned=true;compositionDirty_=true;
    const auto result=commit?flushComposition():S_OK;
    if (FAILED(result)) {
        // SetOpacity(float) removes DComp's copied function, not merely our
        // builder reference. Ordinary rollback does not change registry epoch.
        const auto rolled=pending.effect_->SetOpacity(rollbackOpacity);
        if (SUCCEEDED(rolled)) opacityLoopDetachPending_=true;
        compositionDirty_=true;
        const auto settled=SUCCEEDED(rolled)?flushComposition():rolled;
        if (SUCCEEDED(settled)) {
            visual.opacity=rollbackOpacity;visual.opacityLoopOwned=false;
            return result;
        }
        // Keep the last execution-resource owner when device failure prevents
        // detachment. A successful full replacement or host/device teardown
        // releases it; the caller latches the fault instead of CPU/native writes.
        retained.layer->invalid=true;
        opacityLoopFaulted_=true;
        pending.lastOpacity_=rollbackOpacity;
        opacityLoops_.push_back(std::move(pending));
        return result;
    }
    updateOpacityLoopScalar(pending,pending.lastOpacity_,true);
    opacityLoops_.push_back(std::move(pending));
    return S_OK;
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }

HRESULT RenderingSystem::clearOpacityLoop(std::uint64_t epoch,std::size_t index,const LoopNativeToken& token,
    float currentFactor,bool commit) {
    if (!std::isfinite(currentFactor) || currentFactor<0 || currentFactor>1) return E_INVALIDARG;
    const auto found=std::find_if(opacityLoops_.begin(),opacityLoops_.end(),[&](const auto& binding) {
        return binding.epoch_==epoch && binding.visualIndex_==index && binding.token_==token;
    });
    if (found==opacityLoops_.end()) return S_FALSE;
    const auto opacity=found->baseOpacity_*currentFactor;
    const auto code=found->effect_?found->effect_->SetOpacity(opacity):E_UNEXPECTED;
    if (FAILED(code)) {
        opacityLoopFaulted_=true;
        if (const auto layer=layers_.find(found->window_);layer!=layers_.end()) layer->second.invalid=true;
        return code;
    }
    compositionDirty_=true;opacityLoopDetachPending_=true;
    found->pendingCleared_=true;found->lastOpacity_=opacity;
    updateOpacityLoopScalar(*found,opacity,false);
    const auto settled=commit?flushComposition():S_OK;
    if (FAILED(settled)) {
        opacityLoopFaulted_=true;
        found->pendingCleared_=false;updateOpacityLoopScalar(*found,opacity,true);
        if (const auto layer=layers_.find(found->window_);layer!=layers_.end()) layer->second.invalid=true;
        return settled;
    }
    opacityLoops_.erase(found);
    if (opacityLoops_.empty()) std::vector<OpacityLoopBinding>().swap(opacityLoops_);
    return S_OK;
}

HRESULT RenderingSystem::clearOpacityLoops(bool commit) {
    HRESULT first=S_OK;bool dirty=false;
    for (auto& binding:opacityLoops_) {
        const auto code=binding.effect_?binding.effect_->SetOpacity(binding.lastOpacity_):E_UNEXPECTED;
        if (FAILED(code)) {
            opacityLoopFaulted_=true;
            if (SUCCEEDED(first)) first=code;
            if (const auto layer=layers_.find(binding.window_);layer!=layers_.end()) layer->second.invalid=true;
            continue;
        }
        binding.pendingCleared_=true;dirty=true;
        updateOpacityLoopScalar(binding,binding.lastOpacity_,false);
    }
    if (dirty) {compositionDirty_=true;opacityLoopDetachPending_=true;}
    const auto settled=commit && dirty?flushComposition():S_OK;
    if (FAILED(settled)) {
        opacityLoopFaulted_=true;
        for (auto& binding:opacityLoops_) if (binding.pendingCleared_) {
            binding.pendingCleared_=false;updateOpacityLoopScalar(binding,binding.lastOpacity_,true);
            if (const auto layer=layers_.find(binding.window_);layer!=layers_.end()) layer->second.invalid=true;
        }
        return settled;
    }
    std::erase_if(opacityLoops_,[](const auto& binding){return binding.pendingCleared_;});
    if (opacityLoops_.empty()) std::vector<OpacityLoopBinding>().swap(opacityLoops_);
    return first;
}

HRESULT RenderingSystem::flushComposition() {
    if (!composition_) return E_UNEXPECTED;
    if (!compositionDirty_) return S_OK;
    const auto token=diagnostics_?diagnostics_->token():0;
    const auto code=counted(DiagnosticEvent::Commit,composition_->Commit(),token);
    if (FAILED(code)) {
        if (opacityLoopDetachPending_ || !opacityLoops_.empty()) opacityLoopFaulted_=true;
        return code;
    }
    compositionDirty_=false;
    opacityLoopDetachPending_=false;
    ++compositionCommits_;
    // Only a real successful submission retires pins for older visual batches.
    // Keep the ordinary empty-queue presentation Commit path constant-time.
    if (!rectRetiredFrames_.empty()) {
        for (auto& frame:rectRetiredFrames_) if (frame.use_count()==1 && keepsRasterScope(frame->detailScope)) {
            // Idle caching is optional after publication has already succeeded.
            // Allocation failure may release this exclusive inactive frame.
            try { rectIdleFrames_.push_back(std::move(frame)); }
            catch (const std::bad_alloc&) { frame.reset(); }
        }
        rectRetiredFrames_.clear();
        trimRectFrames();
    }
    return S_OK;
}

HRESULT RenderingSystem::insertParticleVisual(Layer& layer) {
    // Keep the effect within its Position/window band, interleaved with scene
    // visuals by the same detail tier, layer priority and signed order. Equal
    // keys place the effect above the object's complete set of component visuals.
    const auto effectOrder=std::tuple{particles_.detailTier,sortingLayerPriority(particles_.sortingLayer),
        particles_.orderInLayer};
    IDCompositionVisual* next=nullptr;
    for (const auto& key:layer.order) {
        const auto& visual=layer.visuals.at(key);
        const auto visualOrder=std::tuple{visual.detailTier,sortingLayerPriority(visual.sortingLayer),
            visual.orderInLayer};
        if (visualOrder>effectOrder) {
            next=visual.node();break;
        }
    }
    // FALSE inserts behind a reference, or above all siblings for null.
    return layer.sceneRoot->AddVisual(particles_.root.Get(),FALSE,next);
}

HRESULT RenderingSystem::prepareParticleEffect(HWND window,std::shared_ptr<const DecodedImage> image,
    PixelRect monitorBounds,std::size_t capacity,SortingLayer sortingLayer,std::int64_t orderInLayer,
    DetailPaintTier detailTier) {
    if (!context_ || !composition_) return E_UNEXPECTED;
    if (particles_.attached) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (!window || !image || !image->width || !image->height || !image->atlas.empty() ||
        image->animated() || !capacity || !validSortingLayer(sortingLayer) ||
        monitorBounds.width()<=0 || monitorBounds.height()<=0 ||
        std::uint64_t(image->stride)<std::uint64_t(image->width)*4 ||
        std::uint64_t(image->pixels.size())<std::uint64_t(image->stride)*image->height) return E_INVALIDARG;
    if (!ParticleClipSet::trackCountFitsBudget(capacity)) return E_OUTOFMEMORY;
    const auto layer=layers_.find(window);
    if (layer==layers_.end() || layer->second.invalid || !layer->second.sceneRoot) return S_FALSE;
    const auto fail=[&](HRESULT code) {
        releaseParticleEffect(false);
        return code;
    };
    const auto prepare=[&]() -> HRESULT {
        const bool imageChanged=particles_.asset.image.get()!=image.get();
        if (imageChanged) {
            Asset asset;
            if (const auto found=assets_.find(image.get());found!=assets_.end() && found->second.hasBacking()) asset=found->second;
            else HUD_TRY(upload(image,asset));
            particles_.asset=std::move(asset);
        }
        if (!particles_.root) {
            HUD_TRY(composition_->CreateVisual(&particles_.root));
            HUD_TRY(particles_.root->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD));
        }
        const auto& bounds=layer->second.bounds;
        HUD_TRY(particles_.root->SetOffsetX(float(monitorBounds.left-bounds.left)));
        HUD_TRY(particles_.root->SetOffsetY(float(monitorBounds.top-bounds.top)));
        HUD_TRY(particles_.root->SetClip(D2D1::RectF(
            0,0,float(monitorBounds.width()),float(monitorBounds.height()))));
        if (particles_.visuals.size()!=capacity) {
            // Replace the container as well as the native children when the
            // requested count shrinks, so the previous high-water mark retires.
            std::vector<ParticlePoolVisual> next(capacity);
            const auto reused=(std::min)(particles_.prepared,capacity);
            for (std::size_t index=capacity;index<particles_.prepared;++index) {
                HUD_TRY(particles_.root->RemoveVisual(particles_.visuals[index].handle.Get()));
                compositionDirty_=true;
            }
            for (std::size_t index=0;index<reused;++index) next[index]=std::move(particles_.visuals[index]);
            particles_.visuals=std::move(next);
            particles_.prepared=reused;
        }
        const auto prepared=capacity;
        const auto largest=float(std::max(image->width,image->height));
        for (std::size_t index=0;index<prepared;++index) {
            auto& visual=particles_.visuals[index];
            const bool created=index>=particles_.prepared;
            if (created) {
                HUD_TRY(composition_->CreateVisual(&visual.handle));
                HUD_TRY(composition_->CreateVisual(&visual.imageVisual));
                HUD_TRY(visual.imageVisual->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR));
                HUD_TRY(composition_->CreateEffectGroup(&visual.opacityEffect));
                HUD_TRY(visual.handle->SetEffect(visual.opacityEffect.Get()));
                HUD_TRY(composition_->CreateScaleTransform(&visual.scale));
                HUD_TRY(visual.scale->SetCenterX(0.0f));
                HUD_TRY(visual.scale->SetCenterY(0.0f));
                // Offset precedes Transform in DirectComposition. Keep the
                // animated position on the parent so size never scales it.
                HUD_TRY(visual.imageVisual->SetTransform(visual.scale.Get()));
                for (auto& animation:visual.animations) HUD_TRY(composition_->CreateAnimation(&animation));
                HUD_TRY(visual.handle->AddVisual(visual.imageVisual.Get(),FALSE,nullptr));
            }
            if (imageChanged || created) {
                HUD_TRY(visual.imageVisual->SetContent(particles_.asset.swapchain.Get()));
                // Center the source bitmap in the nominal square before its
                // uniform animated scale, preserving transparent image edges.
                HUD_TRY(visual.imageVisual->SetOffsetX((largest-float(image->width))*0.5f));
                HUD_TRY(visual.imageVisual->SetOffsetY((largest-float(image->height))*0.5f));
            }
            HUD_TRY(visual.handle->SetOffsetX(0.0f));
            HUD_TRY(visual.handle->SetOffsetY(0.0f));
            HUD_TRY(visual.scale->SetScaleX(0.0f));
            HUD_TRY(visual.scale->SetScaleY(0.0f));
            HUD_TRY(visual.opacityEffect->SetOpacity(0.0f));
            if (created) HUD_TRY(particles_.root->AddVisual(visual.handle.Get(),FALSE,nullptr));
        }
        particles_.prepared=prepared;
        particles_.capacity=capacity;
        particles_.playing=false;
        particles_.monitorBounds=monitorBounds;
        particles_.detailTier=detailTier;
        particles_.sortingLayer=sortingLayer;
        particles_.orderInLayer=orderInLayer;
        HUD_TRY(insertParticleVisual(layer->second));
        particles_.window=window;
        particles_.attached=true;
        compositionDirty_=true;
        return S_OK;
    };
    try {
        const auto code=prepare();
        return FAILED(code)?fail(code):code;
    } catch (const std::bad_alloc&) { return fail(E_OUTOFMEMORY); }
}

HRESULT RenderingSystem::playParticleClip(const ParticleClip& clip,LARGE_INTEGER absoluteBeginTime,bool commit) {
    if (!context_ || !composition_) return E_UNEXPECTED;
    if (!particles_.attached || !particles_.asset.image) return S_FALSE;
    const auto layer=layers_.find(particles_.window);
    if (layer==layers_.end() || layer->second.invalid || !layer->second.root) return S_FALSE;
    if (particles_.playing) return HRESULT_FROM_WIN32(ERROR_BUSY);
    if (!std::isfinite(clip.duration) || clip.duration<=0 ||
        clip.tracks.empty() || clip.tracks.size()>particles_.capacity || absoluteBeginTime.QuadPart<=0) return E_INVALIDARG;
    auto descriptorBytes=sizeof(ParticleClip);
    if (clip.tracks.size()>(ParticleClipSet::memoryLimit-descriptorBytes)/sizeof(ParticleClipTrack)) return E_OUTOFMEMORY;
    descriptorBytes+=clip.tracks.size()*sizeof(ParticleClipTrack);
    const auto validCurve=[&](const ParticleCurve& curve) {
        if (curve.segments.empty() || !std::isfinite(curve.endValue) ||
            curve.segments.front().begin!=0) return false;
        if (curve.segments.size()>(ParticleClipSet::memoryLimit-descriptorBytes)/sizeof(ParticleCurveSegment)) return false;
        descriptorBytes+=curve.segments.size()*sizeof(ParticleCurveSegment);
        double previous=-1;
        for (const auto& segment:curve.segments) {
            if (!std::isfinite(segment.begin) || segment.begin<=previous || segment.begin>=clip.duration ||
                !std::isfinite(segment.a) || !std::isfinite(segment.b) || !std::isfinite(segment.c) ||
                !std::isfinite(segment.d) ||
                (segment.kind!=ParticleCurveKind::Cubic && segment.kind!=ParticleCurveKind::Sine)) return false;
            previous=segment.begin;
        }
        return true;
    };
    for (const auto& track:clip.tracks) {
        if (!validCurve(track.x) || !validCurve(track.y) || !validCurve(track.size) ||
            !validCurve(track.opacity) || track.opacity.endValue!=0) return E_INVALIDARG;
    }
    const auto fail=[&](HRESULT code) {
        releaseParticleEffect(false);
        return code;
    };
    // Descriptor sine units are radians; DirectComposition takes Hertz and
    // degrees. Rebuilding the bounded native functions happens only at play.
    constexpr double tau=6.283185307179586476925286766559;
    const auto compile=[&](IDCompositionAnimation* animation,const ParticleCurve& curve,float scale) -> HRESULT {
        HUD_TRY(animation->Reset());
        HUD_TRY(animation->SetAbsoluteBeginTime(absoluteBeginTime));
        for (const auto& segment:curve.segments) {
            if (segment.kind==ParticleCurveKind::Cubic) {
                HUD_TRY(animation->AddCubic(segment.begin,segment.a*scale,segment.b*scale,
                    segment.c*scale,segment.d*scale));
            } else {
                HUD_TRY(animation->AddSinusoidal(segment.begin,segment.a*scale,segment.b*scale,
                    float(double(segment.c)/tau),float(double(segment.d)*360.0/tau)));
            }
        }
        // End seals the animation; SetAbsoluteBeginTime must precede it.
        return animation->End(clip.duration,curve.endValue*scale);
    };
    const auto play=[&]() -> HRESULT {
        const auto inverseSize=1.0f/float(std::max(particles_.asset.image->width,particles_.asset.image->height));
        for (std::size_t index=0;index<clip.tracks.size();++index) {
            auto& visual=particles_.visuals[index];
            const auto& track=clip.tracks[index];
            HUD_TRY(compile(visual.animations[0].Get(),track.x,1));
            HUD_TRY(compile(visual.animations[1].Get(),track.y,1));
            HUD_TRY(compile(visual.animations[2].Get(),track.size,inverseSize));
            HUD_TRY(compile(visual.animations[3].Get(),track.opacity,1));
            HUD_TRY(visual.handle->SetOffsetX(visual.animations[0].Get()));
            HUD_TRY(visual.handle->SetOffsetY(visual.animations[1].Get()));
            HUD_TRY(visual.scale->SetScaleX(visual.animations[2].Get()));
            HUD_TRY(visual.scale->SetScaleY(visual.animations[2].Get()));
            HUD_TRY(visual.opacityEffect->SetOpacity(visual.animations[3].Get()));
        }
        return S_OK;
    };
    const auto code=play();
    if (FAILED(code)) return fail(code);
    particles_.playing=true;
    compositionDirty_=true;
    return commit?flushComposition():S_OK;
}

HRESULT RenderingSystem::freezeParticleClip(const ParticleClip& clip,double elapsed) {
    if (!particles_.attached || !particles_.playing || !particles_.asset.image ||
        clip.tracks.size()>particles_.capacity) return E_UNEXPECTED;
    const auto sample=[&](const ParticleCurve& curve) {
        if (elapsed>=clip.duration) return curve.endValue;
        const auto segment=std::upper_bound(curve.segments.begin(),curve.segments.end(),elapsed,
            [](double time,const auto& value) { return time<value.begin; });
        const auto& value=*std::prev(segment);
        const auto time=elapsed-value.begin;
        if (value.kind==ParticleCurveKind::Sine)
            return float(value.a+value.b*std::sin(value.c*time+value.d));
        return float(value.a+time*(value.b+time*(value.c+time*value.d)));
    };
    elapsed=std::clamp(elapsed,0.0,clip.duration);
    const auto inverseSize=1.0f/float(std::max(particles_.asset.image->width,particles_.asset.image->height));
    for (std::size_t index=0;index<clip.tracks.size();++index) {
        auto& visual=particles_.visuals[index];
        const auto& track=clip.tracks[index];
        const auto scale=sample(track.size)*inverseSize;
        HUD_TRY(visual.handle->SetOffsetX(sample(track.x)));
        HUD_TRY(visual.handle->SetOffsetY(sample(track.y)));
        HUD_TRY(visual.scale->SetScaleX(scale));
        HUD_TRY(visual.scale->SetScaleY(scale));
        HUD_TRY(visual.opacityEffect->SetOpacity(std::clamp(sample(track.opacity),0.0f,1.0f)));
    }
    particles_.playing=false;compositionDirty_=true;
    return S_OK;
}

HRESULT RenderingSystem::clearParticleEffect(bool commit) {
    if (!particles_.attached && !particles_.playing) return commit?flushComposition():S_OK;
    HRESULT code=S_OK;
    const auto remember=[&](HRESULT next) { if (SUCCEEDED(code) && FAILED(next)) code=next; };
    // Replacing every animated scalar with a constant disconnects compositor
    // bindings, including admission failures and slots unused by the next clip.
    for (auto& visual:particles_.visuals) {
        if (visual.handle) {
            remember(visual.handle->SetOffsetX(0.0f));
            remember(visual.handle->SetOffsetY(0.0f));
        }
        if (visual.scale) {
            remember(visual.scale->SetScaleX(0.0f));
            remember(visual.scale->SetScaleY(0.0f));
        }
        if (visual.opacityEffect) remember(visual.opacityEffect->SetOpacity(0.0f));
        for (auto& animation:visual.animations) if (animation) remember(animation->Reset());
    }
    if (particles_.attached) {
        if (const auto layer=layers_.find(particles_.window);layer!=layers_.end() && layer->second.sceneRoot) {
            const auto detached=layer->second.sceneRoot->RemoveVisual(particles_.root.Get());
            if (FAILED(detached)) layer->second.invalid=true;
            remember(detached);
        }
        compositionDirty_=true;
    }
    particles_.attached=false;
    particles_.window=nullptr;
    particles_.capacity=0;
    particles_.playing=false;
    if (FAILED(code)) return code;
    return commit?flushComposition():S_OK;
}

HRESULT RenderingSystem::releaseParticleEffect(bool commit) {
    const auto code=clearParticleEffect(false);
    particles_=ParticlePool{};
    if (FAILED(code)) return code;
    return commit?flushComposition():S_OK;
}

void RenderingSystem::forgetWindow(HWND window) {
    const auto found=layers_.find(window);
    if (found==layers_.end()) return;
    if (particles_.window==window) releaseParticleEffect(false);
    invalidatePresentation();
    HUD_LOG_EVENT(LogLevel::Info,"render","target_released");
    // An Explorer-owned parent may already have destroyed this HWND. Release
    // its target before a recycled handle can be used for a new desktop child.
    if (found->second.target) found->second.target->SetRoot(nullptr);
    layers_.erase(found);
    trimRectFrames();
    // The target/visual owner is gone even if a failed device prevented a
    // scalar detachment. Do not retain its last builder/effect backing.
    std::erase_if(opacityLoops_,[&](const auto& binding){return binding.window_==window;});
    if (opacityLoops_.empty()) std::vector<OpacityLoopBinding>().swap(opacityLoops_);
}
void RenderingSystem::setSceneRasterContext(std::optional<std::pair<std::uint64_t,std::uint64_t>> context,
    DetailRasterContext detailContext,std::optional<DetailRasterReuseContext> detailReuseContext,bool detailTransition) {
    const bool reuseContextChanged=detailReuseContext_!=detailReuseContext;
    if (reuseContextChanged || detailRasterContext_!=detailContext) {
        // A stable return to the root can keep the last detail's static image backing.
        closedDetailReuseScope_=detailReuseContext && !reuseContextChanged && detailRasterContext_.second &&
            !detailContext.second?detailReuseSerial_:0;
        if (++detailReuseSerial_==0) ++detailReuseSerial_;
        detailReuseContext_=detailReuseContext;
    }
    stampDetailRasters_=detailReuseContext && detailTransition && detailContext.second;
    if (sceneRasterContext_!=context) {
        sceneRasterContext_=context;
        retainInactiveRasters_=false;
    }
    if (detailRasterContext_==detailContext) return;
    detailRasterContext_=detailContext;
    if (++detailRasterScopeSerial_==0) ++detailRasterScopeSerial_;
    // The live tree and uncommitted retirement pins keep their own references.
    std::erase_if(rectIdleFrames_,[&](const auto& frame) { return !keepsRasterScope(frame->detailScope); });
}

HRESULT RenderingSystem::drawLayers(std::span<const RenderLayer> inputs,double dpi,bool* submitted,bool discardInactive) {
    if (submitted) *submitted=false;
    if (!context_) return E_UNEXPECTED;
    ++presentationCounters_.fullSubmissions;
    ++imageFrameTick_; collectImageFrames(inputs,dpi,discardInactive);trimRectFrames();
    textCache_.beginFrame();
    struct Invalidate {
        std::map<HWND,Layer>& layers; bool armed{},success{};
        ~Invalidate() { if (armed && !success) for (auto& [_,layer]:layers) layer.invalid=true; }
    } guard{layers_};
    std::map<const DecodedImage*,Asset> nextAssets;
    for (const auto& input:inputs) for (const auto& item:input.items) {
        if (!std::isfinite(item.opacity) || (item.baseOpacity &&
            (!std::isfinite(*item.baseOpacity) || *item.baseOpacity<0 || *item.baseOpacity>1))) return E_INVALIDARG;
        const auto sources=unsigned(bool(item.image))+unsigned(bool(item.text))+unsigned(bool(item.rectMask));
        if (sources!=1) return E_INVALIDARG;
        if (item.rectMask) {
            if (!item.outline || !item.outline->valid() || (item.part!=1 && item.part!=1+linkedSlotAliasPart)) return E_INVALIDARG;
            continue;
        }
        if (item.text) continue;
        if (!item.image) return E_INVALIDARG;
        const auto key=item.image.get();
        const auto [queued,inserted]=nextAssets.try_emplace(key);
        auto& asset=queued->second;
        if (inserted) asset.image=item.image;
        if (asset.hasBacking()) continue;
        const auto needsBacking=[&] {
            return !shadowImagePart(item.part) && !imagePixelPlacement(item,dpi).rasterized;
        };
        if (discardInactive && !needsBacking()) continue;
        // Keep previously used backing while the scene still uses the image.
        // A first appearance through a derived raster needs only its decoded owner.
        if (const auto found=assets_.find(key);found!=assets_.end() && found->second.hasBacking())
            asset=found->second;
        else if (particles_.asset.image.get()==key && particles_.asset.hasBacking())
            asset=particles_.asset;
        else if (discardInactive || needsBacking())
            HUD_TRY(upload(item.image,asset));
    }
    // Complete all Rect COW preparation before any retained visual/opacity is
    // changed. Preparation failures leave the committed frame and its ink
    // metadata together; unpublished candidates can simply lose their owners.
    std::vector<std::shared_ptr<RectFrame>> preparedRects;
    try {
    for(const auto& input:inputs)for(const auto& item:input.items)if(item.rectMask){
        std::shared_ptr<const RectOutlineRaster> plan;
        if(const auto layer=layers_.find(input.window);layer!=layers_.end())
            if(const auto visual=layer->second.visuals.find({item.id,item.part,item.viewport});visual!=layer->second.visuals.end())
                plan=visual->second.rectRaster;
        const auto radius=relativeOutlineWidth(item.outline->width,
            item.rectMask->unclippedLocalBounds.width()*item.rectMask->stablePixelsPerLocalUnit,
            item.rectMask->unclippedLocalBounds.height()*item.rectMask->stablePixelsPerLocalUnit);
        if(!plan || plan->spec.mask!=*item.rectMask || plan->spec.dilation.radiusExact!=radius){
            auto value=makeRectOutlineRaster(*item.rectMask,item.outline->width);if(!value)return E_INVALIDARG;
            plan=std::make_shared<const RectOutlineRaster>(std::move(*value));}
        std::shared_ptr<RectFrame> frame;HUD_TRY(prepareRectFrame(item,*plan,frame));preparedRects.push_back(std::move(frame));
    }
    } catch(const std::bad_alloc&){return E_OUTOFMEMORY;}
    // Revocation is a publish operation too: do not detach a native opacity
    // binding until all off-tree Rect preparation has succeeded.
    guard.armed=true;
    invalidatePresentation();
    bool dirty=false;
    for (const auto& input:inputs) {
        auto& layer=layers_[input.window];
        if (!layer.target) {
            ComPtr<IDCompositionTarget> target;
            ComPtr<IDCompositionVisual> root,sceneRoot;
            HUD_TRY(composition_->CreateTargetForHwnd(input.window,TRUE,&target));
            HUD_TRY(composition_->CreateVisual(&root));
            HUD_TRY(composition_->CreateVisual(&sceneRoot));
            HUD_TRY(root->AddVisual(sceneRoot.Get(),TRUE,nullptr));
            HUD_TRY(root->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD));
            HUD_TRY(target->SetRoot(root.Get()));
            layer.target=std::move(target);layer.root=std::move(root);layer.sceneRoot=std::move(sceneRoot);
            dirty=true;
        }
        HUD_TRY(drawLayer(layer,input,nextAssets,dpi,dirty));
    }
    for (auto it=layers_.begin();it!=layers_.end();) {
        if (std::none_of(inputs.begin(),inputs.end(),[&](const auto& input) { return input.window==it->first; })) {
            if (particles_.window==it->first) HUD_TRY(releaseParticleEffect(false));
            HUD_TRY(it->second.target->SetRoot(nullptr)); it=layers_.erase(it); dirty=true;
        } else ++it;
    }
    if (dirty || compositionDirty_) {
        compositionDirty_=true;
        HUD_TRY(flushComposition());
    }
    if (submitted) *submitted=true;
    // Every old native property was either replaced by a scalar or removed
    // with its visual tree in this successful full-scene Commit.
    if (!opacityLoops_.empty()) std::vector<OpacityLoopBinding>().swap(opacityLoops_);
    assets_=std::move(nextAssets); // all placement layers share one GPU asset pool
    trimImageFrames();
    trimRectFrames();
    textCache_.endFrame(activeDetailRasterScope(),discardInactive);
    if (discardInactive && preparedRects.empty()) {
        rectInputs_={};rectAuxSurface_.Reset();
    }
    HUD_TRY(rebuildPresentation(inputs));
    retainInactiveRasters_=sceneRasterContext_.has_value();
    guard.success=true;
    return S_OK;
}
HRESULT RenderingSystem::drawLayer(Layer& layer,const RenderLayer& input,const std::map<const DecodedImage*,Asset>& assets,double dpi,bool& dirty) {
    const auto items=input.items; const auto bounds=input.bounds;
    std::map<Layer::VisualKey,Visual> nextVisuals;
    std::vector<Layer::VisualKey> nextOrder;
    bool sortingChanged=false;
    for (const auto& item : items) {
        const Layer::VisualKey key{item.id,item.part,item.viewport};
        if (unsigned(bool(item.image))+unsigned(bool(item.text))+unsigned(bool(item.rectMask))!=1 || nextVisuals.contains(key)) return E_INVALIDARG;
        auto visual = layer.visuals.contains(key) ? layer.visuals.at(key) : Visual{};
        sortingChanged=sortingChanged || visual.detailTier!=item.detailTier ||
            visual.sortingLayer!=item.sortingLayer || visual.orderInLayer!=item.loadOrder;
        visual.detailTier=item.detailTier;
        visual.sortingLayer=item.sortingLayer;visual.orderInLayer=item.loadOrder;
        if (!visual.handle) {
            HUD_TRY(composition_->CreateVisual(&visual.handle));
            HUD_TRY(visual.handle->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
            HUD_TRY(composition_->CreateVisual(&visual.content));
            HUD_TRY(visual.content->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
            HUD_TRY(composition_->CreateVisual(&visual.imageClip));
            HUD_TRY(visual.imageClip->AddVisual(visual.content.Get(),TRUE,nullptr));
            HUD_TRY(visual.handle->AddVisual(visual.imageClip.Get(),TRUE,nullptr));
        }
        if (item.viewportClip && !visual.viewport) {
            HUD_TRY(composition_->CreateVisual(&visual.viewport));
            HUD_TRY(visual.viewport->SetBorderMode(DCOMPOSITION_BORDER_MODE_HARD));
            HUD_TRY(visual.viewport->AddVisual(visual.handle.Get(),TRUE,nullptr));
        }
        nextVisuals.emplace(key,std::move(visual));
        nextOrder.push_back(key);
    }
    const bool orderChanged=layer.invalid || layer.order!=nextOrder || sortingChanged;
    bool changed=orderChanged;
    if (layer.invalid || layer.scaleX!=input.scaleX || layer.scaleY!=input.scaleY) {
        HUD_TRY(layer.root->SetTransform(D2D1::Matrix3x2F::Scale(input.scaleX,input.scaleY)));
        layer.scaleX=input.scaleX; layer.scaleY=input.scaleY;
        changed=true;
    }
    if (layer.invalid || bounds.width() != layer.bounds.width() || bounds.height() != layer.bounds.height()) {
        HUD_TRY(layer.root->SetClip(D2D1::RectF(0, 0, static_cast<float>(bounds.width()),
                                                   static_cast<float>(bounds.height()))));
        changed = true;
    }
    if (particles_.attached && particles_.window==input.window &&
        (bounds.left!=layer.bounds.left || bounds.top!=layer.bounds.top)) {
        // Only a host-origin change needs placement work. Particle tracks stay
        // in monitor-local coordinates and keep their original compositor time.
        HUD_TRY(particles_.root->SetOffsetX(float(particles_.monitorBounds.left-bounds.left)));
        HUD_TRY(particles_.root->SetOffsetY(float(particles_.monitorBounds.top-bounds.top)));
        changed=true;
    }
    for (const auto& item : items) {
        auto& visual = nextVisuals.at({item.id,item.part,item.viewport});
        if (item.viewportClip) {
            const auto& clip=*item.viewportClip;
            const PixelRect local{clip.left-bounds.left,clip.top-bounds.top,clip.right-bounds.left,clip.bottom-bounds.top};
            if (layer.invalid || visual.viewportClip!=local) {
                HUD_TRY(visual.viewport->SetClip(D2D1::RectF(float(local.left),float(local.top),float(local.right),float(local.bottom))));
                visual.viewportClip=local;changed=true;
            }
        }
        const bool softClip=item.displayCropLeft!=0 || item.displayCropRight!=0;
        if (layer.invalid || visual.softClip!=softClip) {
            HUD_TRY(visual.handle->SetBorderMode(softClip?DCOMPOSITION_BORDER_MODE_SOFT:DCOMPOSITION_BORDER_MODE_INHERIT));
            visual.softClip=softClip;changed=true;
        }
        const auto opacity=std::clamp(item.opacity,0.0f,1.0f);
        if (layer.invalid || visual.opacityLoopOwned || visual.opacity!=opacity) {
            const auto nativeOwned=visual.opacityLoopOwned;
            if (opacity!=1.0f || visual.opacityEffect) {
                if (!visual.opacityEffect) {
                    HUD_TRY(composition_->CreateEffectGroup(&visual.opacityEffect));
                    ++presentationCounters_.effectCreations;
                    HUD_TRY(visual.handle->SetEffect(visual.opacityEffect.Get()));
                }
                HUD_TRY(visual.opacityEffect->SetOpacity(opacity));
            }
            if (nativeOwned) opacityLoopDetachPending_=true;
            visual.opacityLoopOwned=false;
            visual.opacity=opacity; changed=true;
        }
        const auto& g = item.geometry;
        const auto factor = dpi / 96.0;
        if (item.rectMask) {
            HUD_TRY(drawRectOutline(visual,item,bounds,dpi,layer.invalid,changed));
            continue;
        }
        if (visual.rectRaster) {
            visual.rectRaster.reset();visual.rectFrame.reset();visual.rectContentMatrix.reset();visual.rectFilter.reset();
            HUD_TRY(visual.content->SetTransform(D2D1::Matrix3x2F::Identity()));
            HUD_TRY(visual.content->SetOffsetX(0.0f));HUD_TRY(visual.content->SetOffsetY(0.0f));
            HUD_TRY(visual.imageClip->SetClip(nullptr));
            visual.image=nullptr;visual.text=nullptr;visual.textSurface=nullptr;
            visual.imageFilter.reset();visual.rasterized=false;changed=true;
        }
        if (item.image && (layer.invalid || visual.imageFilter!=item.filterMode)) {
            const auto mode=item.filterMode==ImageFilterMode::Smooth?
                DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
            HUD_TRY(visual.content->SetBitmapInterpolationMode(mode));
            if (visual.raster) HUD_TRY(visual.raster->SetBitmapInterpolationMode(mode));
            visual.imageFilter=item.filterMode;changed=true;
        }
        if (shadowImagePart(item.part)) {
            const auto pixels=imagePixelPlacement(item,dpi);
            ImageFrame* shadow{};
            HUD_TRY(shadowFrame(item,pixels.rasterX,pixels.rasterY,shadow));
            const auto transform=shadowItemMatrix(item,pixels,bounds,shadow->scaleX,shadow->scaleY,shadow->left,shadow->top);
            const auto& old=visual.matrix;
            if (layer.invalid || !old || !sameMatrix(*old,transform)) {
                HUD_TRY(visual.handle->SetTransform(transform));visual.matrix=transform;changed=true;
            }
            if (layer.invalid || visual.rasterSurface.Get()!=shadow->surface.Get()) {
                HUD_TRY(visual.content->SetContent(shadow->surface.Get()));
                HUD_TRY(visual.imageClip->SetClip(D2D1::RectF(0,0,float(shadow->width),float(shadow->height))));
                visual.rasterSurface=shadow->surface;changed=true;
            }
            if (visual.clip) { HUD_TRY(visual.handle->SetClip(nullptr));visual.clip.reset();changed=true; }
            continue;
        }
        if (item.text) {
            if (visual.clip) { HUD_TRY(visual.handle->SetClip(nullptr));visual.clip.reset();changed=true; }
            const auto displayScale=(g.right-g.left)*factor/item.text->width;
            const auto rasterScale=item.textRasterScale>0?item.textRasterScale:displayScale;
            TextRaster raster;HUD_TRY(textCache_.frame(context_.Get(),composition_.Get(),item.text,rasterScale,raster,
                detailRasterScope(item)));
            const float ratio=static_cast<float>(displayScale/raster.scale);
            const D2D1_MATRIX_3X2_F base{ratio,0,0,ratio,
                static_cast<float>(g.left*factor+g.window.left-bounds.left+raster.left*displayScale),
                static_cast<float>(g.top*factor+g.window.top-bounds.top+raster.top*displayScale)};
            const auto transform=itemMatrix(base,g,bounds);
            const auto& old=visual.matrix;
            if (layer.invalid || !old || !sameMatrix(*old,transform)) {
                HUD_TRY(visual.handle->SetTransform(transform));visual.matrix=transform;changed=true;
            }
            if (layer.invalid || visual.textSurface!=raster.surface.Get()) {
                HUD_TRY(visual.content->SetContent(raster.surface.Get()));
                HUD_TRY(visual.imageClip->SetClip(D2D1::RectF(0,0,static_cast<float>(raster.width*raster.scale),static_cast<float>(raster.height*raster.scale))));
                const auto mode=item.text->value.smooth?DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
                HUD_TRY(visual.handle->SetBitmapInterpolationMode(mode));HUD_TRY(visual.content->SetBitmapInterpolationMode(mode));
                visual.textSurface=raster.surface.Get();changed=true;
            }
            visual.text=item.text.get();continue;
        }
        const auto pixels=imagePixelPlacement(item,dpi);
        if (item.nineSlice.enabled && (!item.image->atlas.empty() ||
            !validImageNineSlice(item.nineSlice,item.image->width,item.image->height)))
            return E_INVALIDARG;
        ImageFrame* raster{};
        if (pixels.rasterized)
            HUD_TRY(imageFrame(item,pixels.rasterX,pixels.rasterY,pixels.radius,raster));
        const auto matrix=itemMatrix(imagePixelMatrix(item,pixels,bounds),g,bounds);
        const bool matrixChanged=layer.invalid || !visual.matrix || !sameMatrix(*visual.matrix,matrix);
        if (matrixChanged) {
            HUD_TRY(visual.handle->SetTransform(matrix));
            visual.matrix = matrix; changed = true;
        }
        const bool imageChanged = layer.invalid || visual.image != item.image.get();
        const bool rasterModeChanged=visual.rasterized!=pixels.rasterized;
        const bool nineDirect=item.nineSlice.enabled && !pixels.rasterized;
        const bool leavingNine=visual.ninePatchVisible && !nineDirect;
        const auto crop=imageCropRect(item,pixels,raster?raster->width:0,raster?raster->height:0);
        const bool clipChanged=layer.invalid || !visual.clip ||
            visual.clip->left!=crop.left || visual.clip->top!=crop.top ||
            visual.clip->right!=crop.right || visual.clip->bottom!=crop.bottom;
        if (clipChanged) {
            HUD_TRY(visual.handle->SetClip(crop));visual.clip=crop;changed=true;
        }
        if (imageChanged || rasterModeChanged || visual.ninePatchVisible!=nineDirect) {
            // A cached raster already contains the original and optional ring.
            HUD_TRY(visual.imageClip->SetClip(pixels.rasterized || nineDirect?D2D1::RectF(0,0,0,0):
                D2D1::RectF(0,0,float(item.image->width),float(item.image->height))));
            visual.rasterized=pixels.rasterized; changed=true;
        }
        if (raster) {
            if (!visual.raster) {
                HUD_TRY(composition_->CreateVisual(&visual.raster));
                HUD_TRY(visual.raster->SetBitmapInterpolationMode(item.filterMode==ImageFilterMode::Smooth?
                    DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
                HUD_TRY(visual.handle->AddVisual(visual.raster.Get(),FALSE,visual.imageClip.Get()));
            }
            if (layer.invalid || visual.rasterSurface.Get()!=raster->surface.Get()) {
                HUD_TRY(visual.raster->SetContent(raster->surface.Get()));
                visual.rasterSurface=raster->surface; changed=true;
            }
        } else {
            if (visual.rasterSurface) {
                HUD_TRY(visual.raster->SetContent(nullptr)); visual.rasterSurface.Reset(); changed=true;
            }
        }
        if (leavingNine) {
            for (auto& patch:visual.ninePatches) if (patch.handle) {
                HUD_TRY(visual.handle->RemoveVisual(patch.handle.Get()));
                patch=Visual::NinePatch{};
            }
            visual.ninePatchVisible=false;visual.nineFilter.reset();changed=true;
        }
        if (nineDirect) {
            const auto& asset=assets.at(item.image.get());
            if (!visual.ninePatchVisible) {
                HUD_TRY(visual.content->SetContent(nullptr));
                changed=true;
            }
            const auto width=double(item.image->width)*pixels.scaleX;
            const auto height=double(item.image->height)*pixels.scaleY;
            const auto layout=imageNineSliceLayout(item.nineSlice,item.image->width,item.image->height,
                width,height,item.shadowRasterScale,item.shadowRasterScale);
            if (!layout) return E_INVALIDARG;
            for (unsigned row=0;row<3;++row) for (unsigned column=0;column<3;++column) {
                auto& patch=visual.ninePatches[row*3+column];
                const auto sourceLeft=layout->x.source[column],sourceTop=layout->y.source[row];
                const auto sourceRight=layout->x.source[column+1],sourceBottom=layout->y.source[row+1];
                const auto targetLeft=layout->x.destination[column],targetTop=layout->y.destination[row];
                const auto targetRight=layout->x.destination[column+1],targetBottom=layout->y.destination[row+1];
                if (sourceLeft==sourceRight || sourceTop==sourceBottom ||
                    targetLeft==targetRight || targetTop==targetBottom) {
                    if (patch.handle && (!patch.clip || patch.clip->right!=0 || patch.clip->bottom!=0)) {
                        HUD_TRY(patch.clipVisual->SetClip(D2D1::RectF(0,0,0,0)));
                        HUD_TRY(patch.content->SetContent(nullptr));
                        patch.clip=D2D1::RectF(0,0,0,0);changed=true;
                    }
                    continue;
                }
                const bool wasHidden=patch.clip && patch.clip->right==0 && patch.clip->bottom==0;
                bool created=false;
                if (!patch.handle) {
                    HUD_TRY(composition_->CreateVisual(&patch.handle));
                    HUD_TRY(composition_->CreateVisual(&patch.clipVisual));
                    HUD_TRY(composition_->CreateVisual(&patch.content));
                    HUD_TRY(patch.clipVisual->AddVisual(patch.content.Get(),TRUE,nullptr));
                    HUD_TRY(patch.handle->AddVisual(patch.clipVisual.Get(),TRUE,nullptr));
                    HUD_TRY(visual.handle->AddVisual(patch.handle.Get(),FALSE,nullptr));
                    created=true;changed=true;
                }
                const auto clip=D2D1::RectF(float(sourceLeft),float(sourceTop),float(sourceRight),float(sourceBottom));
                if (created || !patch.clip || patch.clip->left!=clip.left || patch.clip->top!=clip.top ||
                    patch.clip->right!=clip.right || patch.clip->bottom!=clip.bottom) {
                    HUD_TRY(patch.clipVisual->SetClip(clip));patch.clip=clip;changed=true;
                }
                const auto sx=float((targetRight-targetLeft)/(sourceRight-sourceLeft));
                const auto sy=float((targetBottom-targetTop)/(sourceBottom-sourceTop));
                const D2D1_MATRIX_3X2_F patchMatrix{sx,0,0,sy,
                    float(targetLeft-sourceLeft*sx),float(targetTop-sourceTop*sy)};
                if (created || !patch.matrix || !sameMatrix(*patch.matrix,patchMatrix)) {
                    HUD_TRY(patch.handle->SetTransform(patchMatrix));patch.matrix=patchMatrix;changed=true;
                }
                if (created || wasHidden || imageChanged) {
                    HUD_TRY(patch.content->SetContent(asset.swapchain.Get()));
                    HUD_TRY(patch.content->SetOffsetX(0.0f));
                    HUD_TRY(patch.content->SetOffsetY(0.0f));
                    changed=true;
                }
                if (created || visual.nineFilter!=item.filterMode) {
                    HUD_TRY(patch.content->SetBitmapInterpolationMode(item.filterMode==ImageFilterMode::Smooth?
                        DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:
                        DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));
                    changed=true;
                }
            }
            visual.ninePatchVisible=true;visual.nineFilter=item.filterMode;
            visual.frame=item.frame;visual.image=item.image.get();
            continue;
        }
        if (raster) {
            // The finished raster already includes the source image and outline.
            if (imageChanged || rasterModeChanged || leavingNine) {
                HUD_TRY(visual.content->SetContent(nullptr));
                changed=true;
            }
            visual.frame=item.frame;visual.image=item.image.get();
            continue;
        }
        const auto& asset=assets.at(item.image.get());
        if (item.image->atlas.empty()) {
            if (imageChanged || rasterModeChanged || leavingNine) {
                HUD_TRY(visual.content->SetContent(asset.swapchain.Get()));
                HUD_TRY(visual.content->SetOffsetX(0.0f));
                HUD_TRY(visual.content->SetOffsetY(0.0f));
                changed = true;
            }
        } else {
            if (item.frame >= item.image->frames.size()) return E_INVALIDARG;
            const auto& frame = item.image->frames[item.frame];
            if (frame.page >= asset.atlas.size()) return E_INVALIDARG;
            if (imageChanged || rasterModeChanged || leavingNine || visual.frame != item.frame) {
                if (imageChanged || rasterModeChanged || leavingNine || visual.page != frame.page)
                    HUD_TRY(visual.content->SetContent(asset.atlas[frame.page].Get()));
                HUD_TRY(visual.content->SetOffsetX(-static_cast<float>(frame.x)));
                HUD_TRY(visual.content->SetOffsetY(-static_cast<float>(frame.y)));
                visual.page = frame.page;
                changed = true;
            }
        }
        visual.frame = item.frame;
        visual.image = item.image.get();
    }
    std::vector<std::shared_ptr<RectFrame>> retired;
    for (const auto& [_,old]:layer.visuals) if (old.rectFrame &&
        std::none_of(nextVisuals.begin(),nextVisuals.end(),[&](const auto& entry){return entry.second.rectFrame==old.rectFrame;}) &&
        std::none_of(retired.begin(),retired.end(),[&](const auto& frame){return frame==old.rectFrame;})) retired.push_back(old.rectFrame);
    const bool particleOnLayer=particles_.attached && particles_.window==input.window;
    if (orderChanged) {
        auto previousOrder=layer.order.begin();
        bool preservesOrder=!layer.invalid;
        std::size_t survivors{};
        for (const auto& id:nextOrder) if (preservesOrder && layer.visuals.contains(id)) {
            while (previousOrder!=layer.order.end() && !nextVisuals.contains(*previousOrder)) ++previousOrder;
            preservesOrder=previousOrder!=layer.order.end() && *previousOrder==id;
            if (preservesOrder) { ++previousOrder;++survivors; }
        }
        const auto removals=layer.order.size()-survivors;
        if (preservesOrder && removals+unsigned(particleOnLayer)<survivors+1) {
            // Keep surviving children attached when visibility is the only
            // change to their relative order. Insert new children back to front.
            if (particleOnLayer)
                HUD_TRY(layer.sceneRoot->RemoveVisual(particles_.root.Get()));
            for (const auto& [id,visual]:layer.visuals) if (!nextVisuals.contains(id))
                HUD_TRY(layer.sceneRoot->RemoveVisual(visual.node()));
            IDCompositionVisual* previous=nullptr;
            for (const auto& id:nextOrder) {
                auto* current=nextVisuals.at(id).node();
                if (!layer.visuals.contains(id))
                    HUD_TRY(layer.sceneRoot->AddVisual(current,TRUE,previous));
                previous=current;
            }
        } else {
            HUD_TRY(layer.sceneRoot->RemoveAllVisuals());
            for (const auto& id:nextOrder)
                HUD_TRY(layer.sceneRoot->AddVisual(nextVisuals.at(id).node(),FALSE,nullptr));
        }
    }
    layer.visuals = std::move(nextVisuals);
    for (auto& frame:retired) if(frame.use_count()==1)rectRetiredFrames_.push_back(std::move(frame));
    layer.order = std::move(nextOrder);
    if (orderChanged && particleOnLayer) HUD_TRY(insertParticleVisual(layer));
    layer.bounds = bounds;
    layer.invalid = false;
    dirty = dirty || changed;
    return S_OK;
}

bool RenderingSystem::RectAuxKey::operator<(const RectAuxKey& b) const {
    return std::tie(deviceGeneration,formatTag,algorithmVersion,recipe.width,recipe.height,recipe.fraction,recipe.source,recipe.lower,recipe.upper,color)<
        std::tie(b.deviceGeneration,b.formatTag,b.algorithmVersion,b.recipe.width,b.recipe.height,b.recipe.fraction,b.recipe.source,b.recipe.lower,b.recipe.upper,b.color);
}

bool RenderingSystem::RectFrameKey::operator<(const RectFrameKey& b) const {
    if(aux<b.aux)return true;if(b.aux<aux)return false;
    const auto scalar=std::tie(domainFirstX,domainFirstY,width,height,sourceGridScale,logicalWidth,logicalHeight,radiusExact,percent,sampler,outputMode);
    const auto other=std::tie(b.domainFirstX,b.domainFirstY,b.width,b.height,b.sourceGridScale,b.logicalWidth,b.logicalHeight,b.radiusExact,b.percent,b.sampler,b.outputMode);
    if(scalar<other)return true;if(other<scalar)return false;
    const auto less=[](const RectOutlineAxis& a,const RectOutlineAxis& c) {
        const auto ak=std::tie(a.maskBegin,a.maskEnd,a.spanCount,a.compactSize,a.sampleIndices);
        const auto ck=std::tie(c.maskBegin,c.maskEnd,c.spanCount,c.compactSize,c.sampleIndices);
        if(ak<ck)return true;if(ck<ak)return false;
        for(std::size_t i=0;i<a.spans.size();++i){const auto& u=a.spans[i];const auto& v=c.spans[i];
            const auto uk=std::tie(u.sourceBegin,u.sourceEnd,u.destinationBegin,u.destinationEnd);
            const auto vk=std::tie(v.sourceBegin,v.sourceEnd,v.destinationBegin,v.destinationEnd);
            if(uk<vk)return true;if(vk<uk)return false;}
        return false;
    };
    if(less(x,b.x))return true;if(less(b.x,x))return false;return less(y,b.y);
}

std::optional<RectOutlinePaint> RenderingSystem::rectOutlinePaint(HWND window,std::uint64_t id,unsigned part,unsigned viewport) const {
    const auto layer=layers_.find(window);if(layer==layers_.end())return {};
    const auto found=layer->second.visuals.find({id,part,viewport});
    if(found==layer->second.visuals.end() || !found->second.rectFrame || !found->second.rectRaster)return {};
    const auto& visual=found->second;const auto& frame=*visual.rectFrame;
    return RectOutlinePaint{visual.rectRaster,frame.aux->pixels,frame.fullPixels,frame.generation,frame.aux->generation,
        frame.key.aux.deviceGeneration,frame.key.domainFirstX,frame.key.domainFirstY,frame.key.width,frame.key.height};
}

RectOutlineCounters RenderingSystem::rectOutlineCounters() const {
    RectOutlineCounters result;result.bakes=rectBakes_;result.uploads=rectUploads_;
    result.fullBakes=rectFullBakes_;result.surfaceCreates=rectSurfaceCreates_;result.spanBlits=rectSpanBlits_;
    for(const auto& weak:rectAllFrames_)if(const auto frame=weak.lock()){
        ++result.liveSurfaces;result.fullNominalBytes+=frame->bytes;
        if(frame->fullPixels)result.cpuReadbackBytes+=frame->fullPixels->bgra.size();
    }
    for(const auto& weak:rectAllAux_)if(!weak.expired())result.auxNominalBytes+=rectOutlinePlaneCapacity*4;
    for(const auto& frame:rectIdleFrames_)result.idleFullBytes+=frame->bytes;
    result.workspaceNominalBytes=rectAuxSurface_?rectOutlinePlaneCapacity*4:0;
    for(const auto& input:rectInputs_)if(input)result.workspaceNominalBytes+=rectOutlinePlaneCapacity*4;
    result.nominalBytes=result.fullNominalBytes+result.auxNominalBytes;
    // childVisuals counts the old extra patch set. Single-output Rects use the
    // existing handle/imageClip/content hierarchy and add no patch visuals.
    return result;
}

void RenderingSystem::trimRectFrames() {
    const bool active=std::any_of(layers_.begin(),layers_.end(),[](const auto& layer){
        return std::any_of(layer.second.visuals.begin(),layer.second.visuals.end(),[](const auto& entry){return bool(entry.second.rectFrame);});
    });
    if(!active){rectIdleFrames_.clear();rectRetiredFrames_.clear();rectFrames_.clear();rectAux_.clear();
        for(auto& input:rectInputs_)input.Reset();rectAuxSurface_.Reset();}
    const auto prune=[&]{
        std::erase_if(rectFrames_,[](const auto& entry){return entry.second.expired();});
        std::erase_if(rectAux_,[](const auto& entry){return entry.second.expired();});
        std::erase_if(rectAllFrames_,[](const auto& frame){return frame.expired();});
        std::erase_if(rectAllAux_,[](const auto& aux){return aux.expired();});
    };
    prune();
    constexpr std::size_t budget=64*1024*1024;
    const auto bytes=[&]{auto count=rectOutlineCounters().nominalBytes;
        const auto add=[&](std::size_t n){count=n>(std::numeric_limits<std::size_t>::max)()-count?
            (std::numeric_limits<std::size_t>::max)():count+n;};
        for(const auto& [_,frame]:imageFrames_)add(frame.bytes);for(const auto& [_,frame]:shadowFrames_)add(frame.bytes);
        return count;};
    std::sort(rectIdleFrames_.begin(),rectIdleFrames_.end(),[](const auto& a,const auto& b){return a->used<b->used;});
    while(bytes()>budget && !rectIdleFrames_.empty()){rectIdleFrames_.erase(rectIdleFrames_.begin());prune();}
    // The budget admits cache/idle owners only. Immutable active aliases and
    // old/new COW frames survive over budget; this is not a total GPU/RAM cap.
}

HRESULT RenderingSystem::prepareRectAux(const RenderItem& item,const RectOutlineRaster& raster,
    std::shared_ptr<RectAux>& result) try {
    const RectAuxKey key{raster.recipe,item.outline->color,rectDeviceGeneration_};
    if(result && result->key==key)return S_OK;
    if(!item.rectOutlineDynamic)if(const auto found=rectAux_.find(key);found!=rectAux_.end())if(auto shared=found->second.lock()){
        result=std::move(shared);return S_OK;}
    // Dynamic actors do not insert every floating recipe in the global cache.
    // The weak resource registry still permits exact sharing between live peers.
    for(const auto& weak:rectAllAux_)if(auto shared=weak.lock();shared && shared->key==key){result=std::move(shared);return S_OK;}
    auto next=std::make_shared<RectAux>();
    if(!rectAuxSurface_)HUD_TRY(composition_->CreateSurface(rectOutlineMaximumSide,rectOutlineMaximumSide,
        DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&rectAuxSurface_));
    std::array<std::uint8_t,rectOutlinePlaneCapacity*4> staging{};
    const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
    const auto sourceProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,format,96,96);
    const auto count=raster.recipe.fraction>0?3u:2u;
    for(unsigned plane=0;plane<count;++plane){
        if(!rectOutlineBgraPlane(raster.recipe,static_cast<RectOutlinePlane>(plane),staging))return E_INVALIDARG;
        if(!rectInputs_[plane])HUD_TRY(context_->CreateBitmap(D2D1::SizeU(rectOutlineMaximumSide,rectOutlineMaximumSide),
            staging.data(),rectOutlineMaximumSide*4,&sourceProperties,&rectInputs_[plane]));
        else HUD_TRY(rectInputs_[plane]->CopyFromMemory(nullptr,staging.data(),rectOutlineMaximumSide*4));
        ++rectUploads_;
    }
    ComPtr<ID2D1Effect> color;HUD_TRY(outlineColor(rectInputs_[0].Get(),rectInputs_[1].Get(),
        count==3?rectInputs_[2].Get():nullptr,raster.recipe.fraction,key.color,color));
    ComPtr<IDXGISurface> surface;POINT offset{};HUD_TRY(rectAuxSurface_->BeginDraw(nullptr,IID_PPV_ARGS(&surface),&offset));
    struct Finish{IDCompositionSurface* surface;ID2D1DeviceContext* context;bool finished{};
        ~Finish(){context->SetTransform(D2D1::Matrix3x2F::Identity());context->SetTarget(nullptr);if(!finished)surface->EndDraw();}
    }finish{rectAuxSurface_.Get(),context_.Get()};
    ComPtr<ID2D1Bitmap1> target;
    const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
    HUD_TRY(context_->CreateBitmapFromDxgiSurface(surface.Get(),&properties,&target));
    context_->SetTarget(target.Get());context_->SetDpi(96,96);
    context_->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));context_->BeginDraw();
    context_->PushAxisAlignedClip(D2D1::RectF(0,0,float(rectOutlineMaximumSide),float(rectOutlineMaximumSide)),D2D1_ANTIALIAS_MODE_ALIASED);
    context_->Clear(D2D1::ColorF(0,0,0,0));const auto valid=D2D1::RectF(0,0,float(raster.recipe.width),float(raster.recipe.height));
    context_->DrawImage(color.Get(),nullptr,&valid,D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);context_->PopAxisAlignedClip();
    HUD_TRY(context_->EndDraw());context_->SetTarget(nullptr);
    ComPtr<ID2D1Bitmap1> readback;
    const auto readProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(rectOutlineMaximumSide,rectOutlineMaximumSide),nullptr,0,&readProperties,&readback));
    const auto size=target->GetPixelSize();
    if(offset.x<0 || offset.y<0 || std::uint64_t(offset.x)+rectOutlineMaximumSide>size.width ||
        std::uint64_t(offset.y)+rectOutlineMaximumSide>size.height)return E_UNEXPECTED;
    const D2D1_RECT_U region{unsigned(offset.x),unsigned(offset.y),unsigned(offset.x)+rectOutlineMaximumSide,unsigned(offset.y)+rectOutlineMaximumSide};
    HUD_TRY(readback->CopyFromBitmap(nullptr,target.Get(),&region));
    auto pixels=std::make_shared<RectOutlinePixels>();pixels->width=raster.recipe.width;pixels->height=raster.recipe.height;
    D2D1_MAPPED_RECT mapped{};HUD_TRY(readback->Map(D2D1_MAP_OPTIONS_READ,&mapped));
    for(unsigned y=0;y<rectOutlineMaximumSide;++y)std::memcpy(pixels->bgra.data()+y*rectOutlineMaximumSide*4,
        mapped.bits+y*mapped.pitch,rectOutlineMaximumSide*4);
    HUD_TRY(readback->Unmap());const auto ended=rectAuxSurface_->EndDraw();finish.finished=true;HUD_TRY(ended);
    // BeginDraw's update object/target never becomes a persistent source. The
    // finished GPU bytes are uploaded once to an independently owned bitmap.
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(rectOutlineMaximumSide,rectOutlineMaximumSide),pixels->bgra.data(),
        rectOutlineMaximumSide*4,&sourceProperties,&next->source));++rectUploads_;
    if(rectGeneration_==(std::numeric_limits<std::uint64_t>::max)())return E_UNEXPECTED;
    next->key=key;next->pixels=std::move(pixels);next->generation=++rectGeneration_;
    ++rectBakes_;++submissions_;rectAllAux_.push_back(next);
    if(!item.rectOutlineDynamic)rectAux_.insert_or_assign(key,next);result=std::move(next);return S_OK;
} catch(const std::bad_alloc&){return E_OUTOFMEMORY;}

HRESULT RenderingSystem::bakeRectFrame(RectFrame& frame,const RectOutlineRaster& raster) try {
    const auto width=unsigned(frame.key.width),height=unsigned(frame.key.height);
    const auto validAxis=[](const RectOutlineAxis& axis){
        if(!axis.spanCount || axis.spanCount>rectOutlineMaximumAxisSpans)return false;
        for(unsigned i=0;i<axis.spanCount;++i){const auto& span=axis.spans[i];
            const auto source=span.sourceEnd-span.sourceBegin;
            const auto destination=span.destinationEnd-span.destinationBegin;
            if(span.sourceBegin>=span.sourceEnd || span.sourceEnd>rectOutlineMaximumSide ||
                destination<=0 || (destination!=source && source!=1))return false;}
        return true;};
    if(!validAxis(raster.x) || !validAxis(raster.y))return E_INVALIDARG;
    std::shared_ptr<RectOutlineFullPixels> observed;
    if(rectOutlineReadback_){observed=std::make_shared<RectOutlineFullPixels>();observed->width=width;observed->height=height;
        observed->bgra.resize(frame.bytes);}
    const auto format=D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED);
    const auto write=[&](RECT update)->HRESULT {
        const unsigned w=unsigned(update.right-update.left),h=unsigned(update.bottom-update.top);
        if(!w || !h)return S_OK;
        ComPtr<IDXGISurface> surface;POINT offset{};
        HUD_TRY(frame.surface->BeginDraw(frame.virtualSurface?&update:nullptr,IID_PPV_ARGS(&surface),&offset));
        struct Finish{IDCompositionSurface* surface;ID2D1DeviceContext* context;bool finished{},drawing{},clipped{};
            ~Finish(){if(drawing){if(clipped)context->PopAxisAlignedClip();context->EndDraw();}
                context->SetTarget(nullptr);context->SetTransform(D2D1::Matrix3x2F::Identity());if(!finished)surface->EndDraw();}
        }finish{frame.surface.Get(),context_.Get()};
        ComPtr<ID2D1Bitmap1> target;
        const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
        HUD_TRY(context_->CreateBitmapFromDxgiSurface(surface.Get(),&properties,&target));
        context_->SetTarget(target.Get());context_->SetDpi(96,96);
        context_->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));context_->BeginDraw();finish.drawing=true;
        context_->PushAxisAlignedClip(D2D1::RectF(0,0,float(w),float(h)),D2D1_ANTIALIAS_MODE_ALIASED);
        finish.clipped=true;
        context_->Clear(D2D1::ColorF(0,0,0,0));
        for(unsigned y=0;y<raster.y.spanCount;++y)for(unsigned x=0;x<raster.x.spanCount;++x){
            const auto& xs=raster.x.spans[x];const auto& ys=raster.y.spans[y];
            const auto left=xs.destinationBegin-raster.domainFirstX,top=ys.destinationBegin-raster.domainFirstY;
            const auto right=xs.destinationEnd-raster.domainFirstX,bottom=ys.destinationEnd-raster.domainFirstY;
            const auto l=std::max(left,std::int64_t(update.left)),t=std::max(top,std::int64_t(update.top));
            const auto r=std::min(right,std::int64_t(update.right)),b=std::min(bottom,std::int64_t(update.bottom));
            if(l>=r || t>=b)continue;
            const auto sw=xs.sourceEnd-xs.sourceBegin,sh=ys.sourceEnd-ys.sourceBegin;
            const auto dw=right-left,dh=bottom-top;
            if(!sw || !sh || (dw!=sw && sw!=1) || (dh!=sh && sh!=1))return E_INVALIDARG;
            // A long span is exactly one constant source pixel. Reuse that
            // whole pixel in each chunk; tiny UV fractions near 2^24 would
            // otherwise round away. Native 1:1 ranges retain integer phase.
            const auto sl=dw==sw?std::int64_t(xs.sourceBegin)+l-left:xs.sourceBegin;
            const auto sr=dw==sw?std::int64_t(xs.sourceBegin)+r-left:xs.sourceEnd;
            const auto st=dh==sh?std::int64_t(ys.sourceBegin)+t-top:ys.sourceBegin;
            const auto sb=dh==sh?std::int64_t(ys.sourceBegin)+b-top:ys.sourceEnd;
            const auto destination=D2D1::RectF(float(l-update.left),float(t-update.top),float(r-update.left),float(b-update.top));
            const auto source=D2D1::RectF(float(sl),float(st),float(sr),float(sb));
            context_->DrawBitmap(frame.aux->source.Get(),destination,1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,source);
            ++rectSpanBlits_;++bitmapDrawCalls_;
        }
        context_->PopAxisAlignedClip();finish.clipped=false;const auto drawEnded=context_->EndDraw();finish.drawing=false;
        HUD_TRY(drawEnded);context_->SetTarget(nullptr);
        if(observed){
            const auto size=target->GetPixelSize();if(offset.x<0 || offset.y<0 || std::uint64_t(offset.x)+w>size.width ||
                std::uint64_t(offset.y)+h>size.height)return E_UNEXPECTED;
            const auto readbackProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,format,96,96);
            ComPtr<ID2D1Bitmap1> cpu;HUD_TRY(context_->CreateBitmap(D2D1::SizeU(w,h),nullptr,0,&readbackProperties,&cpu));
            const D2D1_RECT_U region{unsigned(offset.x),unsigned(offset.y),unsigned(offset.x)+w,unsigned(offset.y)+h};
            HUD_TRY(cpu->CopyFromBitmap(nullptr,target.Get(),&region));D2D1_MAPPED_RECT mapped{};HUD_TRY(cpu->Map(D2D1_MAP_OPTIONS_READ,&mapped));
            for(unsigned y=0;y<h;++y)std::memcpy(observed->bgra.data()+(std::size_t(update.top+y)*width+update.left)*4,
                mapped.bits+std::size_t(y)*mapped.pitch,std::size_t(w)*4);
            HUD_TRY(cpu->Unmap());
        }
        const auto ended=frame.surface->EndDraw();finish.finished=true;HUD_TRY(ended);return S_OK;
    };
    if(!frame.virtualSurface)HUD_TRY(write({0,0,LONG(width),LONG(height)}));
    else {
        // New virtual surfaces start transparent. Populate every nonzero
        // original-grid cell, not merely the currently visible ROI. Each
        // update is local and device-sized; later autonomous poses need no fill.
        constexpr std::int64_t chunk=1024;
        for(unsigned yi=0;yi<raster.y.spanCount;++yi)for(unsigned xi=0;xi<raster.x.spanCount;++xi){
            const auto& xs=raster.x.spans[xi];const auto& ys=raster.y.spans[yi];
            for(unsigned sy=ys.sourceBegin;sy<ys.sourceEnd;++sy)for(unsigned sx=xs.sourceBegin;sx<xs.sourceEnd;++sx){
                if(!frame.aux->pixels->bgra[(sy*rectOutlineMaximumSide+sx)*4+3])continue;
                const bool xUnit=xs.destinationEnd-xs.destinationBegin==xs.sourceEnd-xs.sourceBegin;
                const bool yUnit=ys.destinationEnd-ys.destinationBegin==ys.sourceEnd-ys.sourceBegin;
                const auto left=(xUnit?xs.destinationBegin+sx-xs.sourceBegin:xs.destinationBegin)-raster.domainFirstX;
                const auto right=xUnit?left+1:xs.destinationEnd-raster.domainFirstX;
                const auto top=(yUnit?ys.destinationBegin+sy-ys.sourceBegin:ys.destinationBegin)-raster.domainFirstY;
                const auto bottom=yUnit?top+1:ys.destinationEnd-raster.domainFirstY;
                for(auto y=top;y<bottom;y+=chunk)for(auto x=left;x<right;x+=chunk)
                    HUD_TRY(write({LONG(x),LONG(y),LONG(std::min(x+chunk,right)),LONG(std::min(y+chunk,bottom))}));
            }
        }
    }
    frame.fullPixels=std::move(observed);++rectFullBakes_;++submissions_;return S_OK;
} catch(const std::bad_alloc&){return E_OUTOFMEMORY;}

HRESULT RenderingSystem::prepareRectFrame(const RenderItem& item,const RectOutlineRaster& raster,
    std::shared_ptr<RectFrame>& result) try {
    const RectFrameKey key{{raster.recipe,item.outline->color,rectDeviceGeneration_},raster.x,raster.y,
        raster.domainFirstX,raster.domainFirstY,raster.fullWidth,raster.fullHeight,raster.spec.mask.stablePixelsPerLocalUnit,
        raster.spec.width,raster.spec.height,raster.spec.dilation.radiusExact,item.outline->width,item.filterMode};
    const auto detailScope=detailRasterScope(item);
    const auto ready=[&](const auto& frame){return frame && frame->key==key && (!rectOutlineReadback_ || frame->fullPixels);};
    const auto markUsed=[&](RectFrame& frame) {
        frame.used=imageFrameTick_;
        if (frame.detailScope) frame.detailScope=detailScope;
    };
    if(ready(result)){markUsed(*result);return S_OK;}
    if(!item.rectOutlineDynamic)if(const auto found=rectFrames_.find(key);found!=rectFrames_.end())if(auto shared=found->second.lock();ready(shared)){
        std::erase_if(rectIdleFrames_,[&](const auto& frame){return frame==shared;});markUsed(*shared);result=std::move(shared);return S_OK;}
    for(const auto& weak:rectAllFrames_)if(auto shared=weak.lock();ready(shared)){
        std::erase_if(rectIdleFrames_,[&](const auto& frame){return frame==shared;});markUsed(*shared);result=std::move(shared);return S_OK;}
    // These are actual native interface/device limits, never a new scene-data
    // cap or a silent drop/downscale policy. Leave the previous frame intact.
    constexpr std::uint64_t virtualMaximum=1ull<<24;
    if(!key.width || !key.height || key.width>virtualMaximum || key.height>virtualMaximum ||
        key.width>(std::numeric_limits<std::size_t>::max)()/4/key.height)return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    const auto maximum=context_->GetMaximumBitmapSize();const bool sparse=key.width>maximum || key.height>maximum;
    std::shared_ptr<RectAux> aux;HUD_TRY(prepareRectAux(item,raster,aux));
    std::shared_ptr<RectFrame> next;
    if(!sparse)for(auto it=rectIdleFrames_.begin();it!=rectIdleFrames_.end();++it)
        if(it->use_count()==1 && !(*it)->virtualSurface && (*it)->key.width==key.width && (*it)->key.height==key.height){
            next=std::move(*it);rectIdleFrames_.erase(it);break;}
    if(next)std::erase_if(rectFrames_,[&](const auto& entry){return entry.second.lock()==next;});
    else {
        next=std::make_shared<RectFrame>();
        if(sparse){HUD_TRY(composition_->CreateVirtualSurface(UINT(key.width),UINT(key.height),DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED,&next->virtualSurface));HUD_TRY(next->virtualSurface.As(&next->surface));}
        else HUD_TRY(composition_->CreateSurface(UINT(key.width),UINT(key.height),DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED,&next->surface));
        ++rectSurfaceCreates_;rectAllFrames_.push_back(next);
    }
    next->key=key;next->aux=std::move(aux);next->fullPixels.reset();next->bytes=std::size_t(key.width*key.height*4);
    HUD_TRY(bakeRectFrame(*next,raster));
    if(rectGeneration_==(std::numeric_limits<std::uint64_t>::max)())return E_UNEXPECTED;
    next->generation=++rectGeneration_;next->used=imageFrameTick_;next->detailScope=detailScope;
    if(!item.rectOutlineDynamic)rectFrames_.insert_or_assign(key,next);result=std::move(next);return S_OK;
} catch(const std::bad_alloc&){return E_OUTOFMEMORY;}

HRESULT RenderingSystem::drawRectOutline(Visual& visual,const RenderItem& item,PixelRect bounds,double dpi,
    bool invalid,bool& changed) try {
    if(!item.rectMask || !item.outline || !item.outline->valid())return E_INVALIDARG;
    const auto radius=relativeOutlineWidth(item.outline->width,
        item.rectMask->unclippedLocalBounds.width()*item.rectMask->stablePixelsPerLocalUnit,
        item.rectMask->unclippedLocalBounds.height()*item.rectMask->stablePixelsPerLocalUnit);
    auto plan=visual.rectRaster;
    if(!plan || plan->spec.mask!=*item.rectMask || plan->spec.dilation.radiusExact!=radius){
        auto prepared=makeRectOutlineRaster(*item.rectMask,item.outline->width);if(!prepared)return E_INVALIDARG;
        plan=std::make_shared<const RectOutlineRaster>(std::move(*prepared));}
    auto frame=visual.rectFrame;HUD_TRY(prepareRectFrame(item,*plan,frame));
    const auto placement=rectOutlinePlacement(item,*plan,bounds,dpi);if(!placement.valid())return E_INVALIDARG;
    const auto parent=itemMatrix({float(placement.scaleX),0,0,float(placement.scaleY),float(placement.x),float(placement.y)},item.geometry,bounds);
    const auto content=D2D1::Matrix3x2F::Translation(float(plan->domainFirstX),float(plan->domainFirstY));
    if(!visual.rectRaster){
        HUD_TRY(visual.content->SetContent(nullptr));HUD_TRY(visual.content->SetOffsetX(0.0f));HUD_TRY(visual.content->SetOffsetY(0.0f));
        HUD_TRY(visual.imageClip->SetClip(nullptr));HUD_TRY(visual.handle->SetClip(nullptr));visual.clip.reset();
        if(visual.raster)HUD_TRY(visual.raster->SetContent(nullptr));visual.rasterSurface.Reset();
        for(auto& patch:visual.ninePatches)if(patch.handle){HUD_TRY(visual.handle->RemoveVisual(patch.handle.Get()));patch={};}
        visual.ninePatchVisible=false;visual.nineFilter.reset();visual.image=nullptr;visual.text=nullptr;visual.textSurface=nullptr;
        changed=true;
    }
    if(invalid || !visual.matrix || !sameMatrix(*visual.matrix,parent)){
        HUD_TRY(visual.handle->SetTransform(parent));visual.matrix=parent;changed=true;}
    if(invalid || !visual.rectContentMatrix || !sameMatrix(*visual.rectContentMatrix,content)){
        HUD_TRY(visual.content->SetTransform(content));visual.rectContentMatrix=content;changed=true;}
    if(invalid || visual.rectFilter!=item.filterMode){HUD_TRY(visual.content->SetBitmapInterpolationMode(item.filterMode==ImageFilterMode::Smooth?
        DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR:DCOMPOSITION_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR));changed=true;}
    if(invalid || visual.rectFrame!=frame){HUD_TRY(visual.content->SetContent(frame->surface.Get()));changed=true;}
    visual.rectFrame=std::move(frame);visual.rectRaster=std::move(plan);visual.rectFilter=item.filterMode;return S_OK;
} catch(const std::bad_alloc&){return E_OUTOFMEMORY;}

HRESULT RenderingSystem::outlineColor(ID2D1Image* source,ID2D1Image* lower,ID2D1Image* upper,float fraction,
    std::uint32_t rgb,ComPtr<ID2D1Effect>& color) {
    if (!source || !lower || !std::isfinite(fraction) || fraction<0 || fraction>1 || (fraction>0 && !upper))
        return E_INVALIDARG;
    ComPtr<ID2D1Image> dilated=lower;
    if (fraction>0) {
        ComPtr<ID2D1Effect> blend;
        HUD_TRY(context_->CreateEffect(CLSID_D2D1ArithmeticComposite,&blend));
        blend->SetInput(0,lower);blend->SetInput(1,upper);
        HUD_TRY(blend->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,D2D1::Vector4F(0,1-fraction,fraction,0)));
        HUD_TRY(blend->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT,TRUE));
        blend->GetOutput(&dilated);
    }
    ComPtr<ID2D1Effect> ring;
    HUD_TRY(context_->CreateEffect(CLSID_D2D1ArithmeticComposite,&ring));
    ring->SetInput(0,dilated.Get());ring->SetInput(1,source);
    HUD_TRY(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,D2D1::Vector4F(0,1,-1,0)));
    HUD_TRY(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT,TRUE));
    HUD_TRY(context_->CreateEffect(CLSID_D2D1ColorMatrix,&color));color->SetInputEffect(0,ring.Get());
    const auto matrix=D2D1::Matrix5x4F(0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1,
        float((rgb>>16)&255)/255,float((rgb>>8)&255)/255,float(rgb&255)/255,0);
    return color->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX,matrix);
}

static constexpr unsigned imageDetailsRasterLimit=768;

static D2D1_BITMAP_PROPERTIES1 imageDetailsBitmapProperties(D2D1_BITMAP_OPTIONS options) {
    return D2D1::BitmapProperties1(options,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
}

template<class Paint>
static HRESULT bakeOffscreenImageFrame(ID2D1DeviceContext& context,unsigned width,unsigned height,
    ComPtr<ID2D1Bitmap1>& bitmap,Paint paint) {
    const auto properties=imageDetailsBitmapProperties(D2D1_BITMAP_OPTIONS_TARGET);
    HUD_TRY(context.CreateBitmap(D2D1::SizeU(width,height),nullptr,0,&properties,&bitmap));
    context.SetTarget(bitmap.Get());context.SetDpi(96,96);
    context.SetTransform(D2D1::Matrix3x2F::Identity());
    context.BeginDraw();context.Clear(D2D1::ColorF(0,0,0,0));
    paint();
    const auto code=context.EndDraw();
    context.SetTarget(nullptr);context.SetTransform(D2D1::Matrix3x2F::Identity());
    return code;
}

void RenderingSystem::useImageFrame(ImageFrame& frame,const RenderItem& item) {
    frame.used=imageFrameTick_;
    // A held Release can use the surface without adopting it into the root
    // or the newly opened detail. An ordinary consumer can still share it.
    if (item.outgoingDetailRelease) return;
    if (frame.detailScope || frame.releaseOnly) {
        frame.detailScope=detailRasterScope(item);
        frame.releaseOnly=false;
    }
    if (const auto reuseScope=detailImageReuseScope(item)) frame.detailReuseScope=reuseScope;
}

HRESULT RenderingSystem::imageFrame(const RenderItem& item,float scaleX,float scaleY,unsigned radius,ImageFrame*& result,
    OffscreenImageFrame* offscreen) try {
    const auto& image=*item.image;
    const auto radiusExact=imageOutlineRadius(item,scaleX,scaleY);
    const auto padding=radius+2;
    const auto rasterWidth=std::ceil(double(image.width)*scaleX),rasterHeight=std::ceil(double(image.height)*scaleY);
    if (!std::isfinite(rasterWidth) || !std::isfinite(rasterHeight) || rasterWidth<1 || rasterHeight<1) return E_INVALIDARG;
    const auto width=rasterWidth+double(padding)*2,height=rasterHeight+double(padding)*2;
    if (width>context_->GetMaximumBitmapSize() || height>context_->GetMaximumBitmapSize()) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    const auto w=static_cast<unsigned>(width),h=static_cast<unsigned>(height);
    const auto rw=static_cast<unsigned>(rasterWidth),rh=static_cast<unsigned>(rasterHeight);
    const bool cropPrefilter=!item.nineSlice.enabled && smoothImageReduction(item.filterMode,image,rw,rh);
    const auto fill=item.colorFill.active()?item.colorFill:ImageColorFill{};
    const ImageFrameKey key{&image,image.atlas.empty()?0:item.frame,item.outline?item.outline->color:0,
        radius,scaleX,scaleY,item.filterMode,cropPrefilter?item.cropTop:0,cropPrefilter?item.cropBottom:0,
        cropPrefilter?item.cropLeft:0,cropPrefilter?item.cropRight:0,item.nineSlice,
        rw,rh,item.nineSlice.enabled?item.shadowRasterScale:0,radiusExact,fill};
    const bool slotHighlight=item.part==slotHoverImagePart && item.nineSlice.enabled && image.atlas.empty();
    if (const auto found=offscreen?imageFrames_.end():imageFrames_.find(key);found!=imageFrames_.end()) {
        useImageFrame(found->second,item);
        found->second.slotHighlight|=slotHighlight;
        result=&found->second;return S_OK;
    }
    std::vector<std::uint8_t> canonical;
    if (item.nineSlice.enabled)
        HUD_TRY(imageNineSliceRasterPixels(image,item.nineSlice,rw,rh,
            item.shadowRasterScale,item.filterMode,canonical));
    else
        HUD_TRY(imageRasterPixels(image,item.frame,rw,rh,scaleX,scaleY,item.filterMode,canonical,&item.image,
            item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,item.detailSceneOwned));
    if (fill.active()) {
        // The source buffer is premultiplied BGRA. Blend each channel against
        // the replacement color times source alpha, leaving alpha untouched.
        const auto sourceWeight=(100-fill.strength)*255;
        const std::array replacementWeights{
            (fill.color&255)*fill.strength,((fill.color>>8)&255)*fill.strength,((fill.color>>16)&255)*fill.strength};
        for (std::size_t offset=0;offset<canonical.size();offset+=4) {
            const auto alpha=canonical[offset+3];
            for (std::size_t channel=0;channel<replacementWeights.size();++channel) {
                auto& source=canonical[offset+channel];
                source=static_cast<std::uint8_t>((sourceWeight*source+replacementWeights[channel]*alpha+12750)/25500);
            }
        }
    }
    ComPtr<ID2D1Bitmap1> bitmap;
    const auto sourceProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(rw,rh),canonical.data(),rw*4,&sourceProperties,&bitmap));
    ComPtr<ID2D1Effect> color;
    if (radius) {
        // Morphology has integral kernels. Interpolate the adjacent dilation
        // alphas to preserve subpixel width instead of rounding every outline up.
        ComPtr<ID2D1Image> dilated;HUD_TRY(bitmap.As(&dilated));
        const auto whole=static_cast<unsigned>(std::floor(radiusExact));
        const auto fraction=static_cast<float>(radiusExact-whole);
        for (auto remaining=whole;remaining;) {
            const auto step=std::min(remaining,49u); remaining-=step;
            ComPtr<ID2D1Effect> next; HUD_TRY(context_->CreateEffect(CLSID_D2D1Morphology,&next));
            next->SetInput(0,dilated.Get());
            HUD_TRY(next->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
            HUD_TRY(next->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,step*2+1));
            HUD_TRY(next->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,step*2+1));
            next->GetOutput(&dilated);
        }
        ComPtr<ID2D1Image> upperImage;
        if (fraction>0) {
            ComPtr<ID2D1Effect> upper;
            HUD_TRY(context_->CreateEffect(CLSID_D2D1Morphology,&upper));upper->SetInput(0,dilated.Get());
            HUD_TRY(upper->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
            HUD_TRY(upper->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,3u));
            HUD_TRY(upper->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,3u));
            upper->GetOutput(&upperImage);
        }
        HUD_TRY(outlineColor(bitmap.Get(),dilated.Get(),upperImage.Get(),fraction,item.outline->color,color));
    }
    ImageFrame next; next.owner=item.image; next.width=w; next.height=h; next.bytes=std::size_t(w)*h*4;
    next.detailScope=detailRasterScope(item);next.slotHighlight=slotHighlight;next.releaseOnly=item.outgoingDetailRelease;
    if (!offscreen) useImageFrame(next,item);
    const auto drawImage=[&](float x,float y) {
        context_->SetTransform(D2D1::Matrix3x2F::Translation(x+float(padding),y+float(padding)));
        if (color) context_->DrawImage(color.Get());
        context_->DrawBitmap(bitmap.Get(),D2D1::RectF(0,0,float(rw),float(rh)),1,D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
    };
    if (offscreen) {
        HUD_TRY(bakeOffscreenImageFrame(*context_.Get(),w,h,offscreen->bitmap,[&] { drawImage(0,0); }));
        offscreen->frame=std::move(next);result=&offscreen->frame;
        return S_OK;
    }
    HUD_TRY(composition_->CreateSurface(w,h,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&next.surface));
    ComPtr<IDXGISurface> surface; POINT offset{};
    HUD_TRY(next.surface->BeginDraw(nullptr,IID_PPV_ARGS(&surface),&offset));
    struct Finish {
        IDCompositionSurface* surface; ID2D1DeviceContext* context; bool finished{};
        ~Finish() { context->SetTransform(D2D1::Matrix3x2F::Identity()); context->SetTarget(nullptr); if (!finished) surface->EndDraw(); }
    } finish{next.surface.Get(),context_.Get()};
    ComPtr<ID2D1Bitmap1> target;
    const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    HUD_TRY(context_->CreateBitmapFromDxgiSurface(surface.Get(),&properties,&target));
    context_->SetTarget(target.Get()); context_->SetDpi(96,96);
    context_->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
    context_->BeginDraw();
    context_->PushAxisAlignedClip(D2D1::RectF(0,0,float(w),float(h)),D2D1_ANTIALIAS_MODE_ALIASED);
    context_->Clear(D2D1::ColorF(0,0,0,0));
    drawImage(float(offset.x),float(offset.y));
    ++bitmapDrawCalls_;
    if (diagnostics_) diagnostics_->event(DiagnosticEvent::DrawBitmap,false,diagnostics_->token());
    context_->PopAxisAlignedClip();
    const auto token=diagnostics_?diagnostics_->token():0;
    HUD_TRY(counted(DiagnosticEvent::ImageRedraw,context_->EndDraw(),token));
    context_->SetTarget(nullptr);
    const auto completed=next.surface->EndDraw(); finish.finished=true; HUD_TRY(completed);
    ++submissions_;
    const auto inserted=imageFrames_.emplace(key,std::move(next)); result=&inserted.first->second;
    return S_OK;
} catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
}

HRESULT RenderingSystem::shadowFrame(const RenderItem& item,float requestedX,float requestedY,ImageFrame*& result,
    OffscreenImageFrame* offscreen) try {
    if (!item.image || !item.shadow.valid() || !item.shadow.enabled || item.shadow.opacity<=0 ||
        !std::isfinite(requestedX) || !std::isfinite(requestedY) || requestedX<=0 || requestedY<=0 ||
        !std::isfinite(item.shadowRasterScale) || item.shadowRasterScale<=0) return E_INVALIDARG;
    const auto& image=*item.image;
    const auto limit=std::min(context_->GetMaximumBitmapSize(),offscreen?imageDetailsRasterLimit:2048u);
    if (limit<16) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    // Keep the effect-only reduction in one place for the D2D surface,
    // Desktop alpha region and conservative paint bounds.
    const auto raster=imageShadowRaster(item,requestedX,requestedY,limit);
    if (!raster) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    const float scaleX=raster->scaleX,scaleY=raster->scaleY;
    const auto effectScale=raster->effectScale;
    const ShadowFrameKey key{&image,image.atlas.empty()?0:item.frame,item.shadow.color,
        item.shadow.opacity,item.shadow.blur,item.shadow.angle,item.shadow.distance,item.shadow.spread,
        item.cropTop,item.cropBottom,item.cropLeft,item.cropRight,scaleX,scaleY,item.filterMode,
        item.nineSlice,raster->width,raster->height,
        effectScale,item.shadow.type,item.shadow.floor,item.flipX,item.flipY};
    if (const auto found=offscreen?shadowFrames_.end():shadowFrames_.find(key);found!=shadowFrames_.end()) {
        useImageFrame(found->second,item);
        result=&found->second;return S_OK;
    }
    ImageShadowMask mask;
    HUD_TRY(imageShadowMaskPixels(item,*raster,mask));
    const auto rw=mask.width,rh=mask.height;
    ComPtr<ID2D1Bitmap1> bitmap;
    const auto sourceProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(rw,rh),mask.pixels.data(),rw*4,&sourceProperties,&bitmap));
    context_->SetDpi(96,96);context_->SetTransform(D2D1::Matrix3x2F::Identity());
    ComPtr<ID2D1Image> expanded;HUD_TRY(bitmap.As(&expanded));
    auto radius=static_cast<unsigned>(std::ceil(item.shadow.spread*effectScale));
    while (radius) {
        const auto step=std::min(radius,49u);radius-=step;
        ComPtr<ID2D1Effect> dilation;
        HUD_TRY(context_->CreateEffect(CLSID_D2D1Morphology,&dilation));dilation->SetInput(0,expanded.Get());
        HUD_TRY(dilation->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
        HUD_TRY(dilation->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,step*2+1));
        HUD_TRY(dilation->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,step*2+1));
        dilation->GetOutput(&expanded);
    }
    ComPtr<ID2D1Effect> shadow;
    HUD_TRY(context_->CreateEffect(CLSID_D2D1Shadow,&shadow));shadow->SetInput(0,expanded.Get());
    HUD_TRY(shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,float(item.shadow.blur*effectScale/3)));
    const auto color=D2D1::Vector4F(float((item.shadow.color>>16)&255)/255,
        float((item.shadow.color>>8)&255)/255,float(item.shadow.color&255)/255,float(item.shadow.opacity));
    HUD_TRY(shadow->SetValue(D2D1_SHADOW_PROP_COLOR,color));
    HUD_TRY(shadow->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION,D2D1_SHADOW_OPTIMIZATION_BALANCED));
    ComPtr<ID2D1Image> output;shadow->GetOutput(&output);
    D2D1_RECT_F effectBounds{};HUD_TRY(context_->GetImageLocalBounds(output.Get(),&effectBounds));
    const auto angle=item.shadow.angleRadians();
    const bool filledFloor=item.shadow.type==ImageShadowType::Floor && item.shadow.floor.fill;
    const auto dx=filledFloor?double(mask.left):item.shadow.distance*std::cos(angle)*effectScale;
    const auto dy=filledFloor?double(mask.top):item.shadow.distance*std::sin(angle)*effectScale;
    const auto left=std::floor(effectBounds.left+dx)-2,top=std::floor(effectBounds.top+dy)-2;
    const auto right=std::ceil(effectBounds.right+dx)+2,bottom=std::ceil(effectBounds.bottom+dy)+2;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom) ||
        right-left<1 || bottom-top<1 || right-left>limit || bottom-top>limit) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    ImageFrame next;next.owner=item.image;next.width=static_cast<unsigned>(right-left);next.height=static_cast<unsigned>(bottom-top);
    next.left=static_cast<float>(left);next.top=static_cast<float>(top);next.scaleX=scaleX;next.scaleY=scaleY;
    next.bytes=std::size_t(next.width)*next.height*4;
    next.detailScope=detailRasterScope(item);next.releaseOnly=item.outgoingDetailRelease;
    if (!offscreen) useImageFrame(next,item);
    const auto drawShadow=[&] {
        context_->DrawImage(output.Get(),D2D1::Point2F(float(effectBounds.left+dx-left),float(effectBounds.top+dy-top)),effectBounds);
    };
    if (offscreen) {
        HUD_TRY(bakeOffscreenImageFrame(*context_.Get(),next.width,next.height,offscreen->bitmap,drawShadow));
        offscreen->frame=std::move(next);result=&offscreen->frame;
        return S_OK;
    }
    HUD_TRY(composition_->CreateSurface(next.width,next.height,DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&next.surface));
    ComPtr<IDXGISurface> surface;POINT offset{};
    HUD_TRY(next.surface->BeginDraw(nullptr,IID_PPV_ARGS(&surface),&offset));
    struct Finish {
        IDCompositionSurface* surface;ID2D1DeviceContext* context;bool finished{};
        ~Finish() {context->SetTransform(D2D1::Matrix3x2F::Identity());context->SetTarget(nullptr);if (!finished) surface->EndDraw();}
    } finish{next.surface.Get(),context_.Get()};
    ComPtr<ID2D1Bitmap1> target;
    const auto properties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    HUD_TRY(context_->CreateBitmapFromDxgiSurface(surface.Get(),&properties,&target));
    context_->SetTarget(target.Get());context_->SetDpi(96,96);
    context_->SetTransform(D2D1::Matrix3x2F::Translation(float(offset.x),float(offset.y)));
    context_->BeginDraw();
    context_->PushAxisAlignedClip(D2D1::RectF(0,0,float(next.width),float(next.height)),D2D1_ANTIALIAS_MODE_ALIASED);
    context_->Clear(D2D1::ColorF(0,0,0,0));
    drawShadow();
    context_->PopAxisAlignedClip();
    const auto token=diagnostics_?diagnostics_->token():0;
    HUD_TRY(counted(DiagnosticEvent::ImageRedraw,context_->EndDraw(),token));
    context_->SetTarget(nullptr);
    const auto completed=next.surface->EndDraw();finish.finished=true;HUD_TRY(completed);
    ++submissions_;
    const auto inserted=shadowFrames_.emplace(key,std::move(next));result=&inserted.first->second;
    return S_OK;
} catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
}

#include "object_editor_offscreen_render.inl"

void RenderingSystem::collectImageFrames(std::span<const RenderLayer> layers,double dpi,bool discardInactive) {
    imageMipCache.collectExpired();
    std::set<ImageFrameKey> variants;
    std::set<ShadowFrameKey> shadowVariants;
    for (const auto& layer:layers) for (const auto& item:layer.items) if (item.image) {
        const auto pixels=imagePixelPlacement(item,dpi);
        if (shadowImagePart(item.part) && item.shadow.enabled && item.shadow.opacity>0) {
            const auto limit=std::min(context_->GetMaximumBitmapSize(),2048u);
            if (const auto raster=imageShadowRaster(item,pixels.rasterX,pixels.rasterY,limit)) {
                shadowVariants.insert({item.image.get(),0,item.shadow.color,item.shadow.opacity,item.shadow.blur,
                    item.shadow.angle,item.shadow.distance,item.shadow.spread,item.cropTop,item.cropBottom,
                    item.cropLeft,item.cropRight,raster->scaleX,raster->scaleY,item.filterMode,
                    item.nineSlice,raster->width,raster->height,
                    raster->effectScale,item.shadow.type,item.shadow.floor,item.flipX,item.flipY});
            }
        } else if (pixels.rasterized) {
            const auto rw=std::ceil(double(item.image->width)*pixels.rasterX);
            const auto rh=std::ceil(double(item.image->height)*pixels.rasterY);
            const bool cropPrefilter=std::isfinite(rw) && std::isfinite(rh) && rw>=1 && rh>=1 &&
                rw<=std::numeric_limits<unsigned>::max() && rh<=std::numeric_limits<unsigned>::max() &&
                !item.nineSlice.enabled &&
                smoothImageReduction(item.filterMode,*item.image,static_cast<unsigned>(rw),static_cast<unsigned>(rh));
            variants.insert({item.image.get(),0,item.outline?item.outline->color:0,pixels.radius,
                pixels.rasterX,pixels.rasterY,item.filterMode,cropPrefilter?item.cropTop:0,
                cropPrefilter?item.cropBottom:0,cropPrefilter?item.cropLeft:0,cropPrefilter?item.cropRight:0,
                item.nineSlice,static_cast<unsigned>(rw),static_cast<unsigned>(rh),
                item.nineSlice.enabled?item.shadowRasterScale:0,imageOutlineRadius(item,pixels.rasterX,pixels.rasterY),
                item.colorFill.active()?item.colorFill:ImageColorFill{}});
        }
    }
    const auto activeVariant=[&](ImageFrameKey key) {
        key.frame=0;
        return variants.contains(key);
    };
    const auto activeShadow=[&](ShadowFrameKey key) {
        key.frame=0;
        return shadowVariants.contains(key);
    };
    // One highlight receiver serves Slots with different sizes. Keep its two
    // most recent small inactive rasters so changing targets or leaving a gap
    // does not rebuild a bitmap and native surface in the pointer handler.
    constexpr std::size_t maximumIdleHighlightBytes=1024*1024;
    std::array<const ImageFrame*,2> idleHighlights{};
    for (const auto& [key,frame]:imageFrames_) {
        if (discardInactive || frame.releaseOnly || !frame.slotHighlight || !keepsRasterScope(frame.detailScope) || frame.bytes>maximumIdleHighlightBytes ||
            frame.owner.expired() || activeVariant(key)) continue;
        if (!idleHighlights[0] || frame.used>idleHighlights[0]->used) {
            idleHighlights[1]=idleHighlights[0];
            idleHighlights[0]=&frame;
        } else if (!idleHighlights[1] || frame.used>idleHighlights[1]->used) idleHighlights[1]=&frame;
    }
    // A visibility transition can omit otherwise unchanged static backing.
    // Keep a bounded set within the same accepted scene, still under the
    // shared image/outline frame budget and only while the decoded owner lives.
    constexpr std::size_t idleRasterBudget=8u*1024u*1024u;
    const auto reusableIdle=[&](const ImageFrame& frame) {
        const bool sameView=retainInactiveRasters_ && keepsRasterScope(frame.detailScope);
        const bool closedDetail=closedDetailReuseScope_ && frame.detailScope && frame.detailReuseScope==closedDetailReuseScope_;
        if (frame.releaseOnly || frame.slotHighlight || (!sameView && !closedDetail) || frame.bytes>idleRasterBudget) return false;
        const auto image=frame.owner.lock();
        return image && image->atlas.empty() && !image->animated();
    };
    std::size_t remaining=idleRasterBudget;
    const auto withinIdleBudget=[&](const auto& frames,const auto& active) {
        for (const auto& [key,frame]:frames) if (!active(key) && reusableIdle(frame)) {
            if (frame.bytes>remaining) return false;
            remaining-=frame.bytes;
        }
        return true;
    };
    const bool retainIdle=!discardInactive && (retainInactiveRasters_ || closedDetailReuseScope_);
    const bool retainAllIdle=retainIdle && withinIdleBudget(imageFrames_,activeVariant) &&
        withinIdleBudget(shadowFrames_,activeShadow);
    std::vector<const ImageFrame*> idleRasters;
    if (retainIdle && !retainAllIdle) {
        const auto collectInactive=[&](const auto& frames,const auto& active) {
            for (const auto& [key,frame]:frames) if (!active(key) && reusableIdle(frame)) idleRasters.push_back(&frame);
        };
        collectInactive(imageFrames_,activeVariant);
        collectInactive(shadowFrames_,activeShadow);
        std::ranges::sort(idleRasters,[](const auto* a,const auto* b) {return a->used>b->used;});
        remaining=idleRasterBudget;
        auto kept=idleRasters.begin();
        for (const auto* frame:idleRasters) if (frame->bytes<=remaining) {
            remaining-=frame->bytes;
            *kept++=frame;
        }
        idleRasters.erase(kept,idleRasters.end());
        std::ranges::sort(idleRasters,std::less<>{});
    }
    const auto keptIdle=[&](const ImageFrame& frame) {
        return retainAllIdle?reusableIdle(frame):std::ranges::binary_search(idleRasters,&frame,std::less<>{});
    };
    std::erase_if(imageFrames_,[&](const auto& entry) {
        return entry.second.owner.expired() || (!activeVariant(entry.first) &&
            std::ranges::find(idleHighlights,&entry.second)==idleHighlights.end() && !keptIdle(entry.second));
    });
    std::erase_if(shadowFrames_,[&](const auto& entry) {
        return entry.second.owner.expired() || (!activeShadow(entry.first) && !keptIdle(entry.second));
    });
}
void RenderingSystem::trimImageFrames() {
    constexpr std::size_t budget=64*1024*1024;
    std::size_t bytes{};
    for (auto it=imageFrames_.begin();it!=imageFrames_.end();) {
        const auto& frame=it->second;
        // Replacing the active assets can release the last decoded owner.
        if (frame.owner.expired()) {
            it=imageFrames_.erase(it);
        } else {
            bytes+=frame.bytes;
            ++it;
        }
    }
    std::erase_if(shadowFrames_,[](const auto& entry) { return entry.second.owner.expired(); });
    for (const auto& [_,frame]:shadowFrames_) bytes+=frame.bytes;
    const auto rectBytes=rectOutlineCounters().nominalBytes;
    bytes=rectBytes>(std::numeric_limits<std::size_t>::max)()-bytes?
        (std::numeric_limits<std::size_t>::max)():bytes+rectBytes;
    if (bytes<=budget) return;
    struct Candidate {
        std::uint64_t used{};
        std::size_t bytes{};
        std::optional<ImageFrameKey> image;
        std::optional<ShadowFrameKey> shadow;
    };
    std::vector<Candidate> candidates;
    for (const auto& [key,frame]:imageFrames_) if (frame.used!=imageFrameTick_)
        candidates.push_back({frame.used,frame.bytes,key,{}});
    for (const auto& [key,frame]:shadowFrames_) if (frame.used!=imageFrameTick_)
        candidates.push_back({frame.used,frame.bytes,{},key});
    std::sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b) { return a.used<b.used; });
    for (const auto& candidate:candidates) {
        if (bytes<=budget) break;
        bytes-=candidate.bytes;
        if (candidate.image) imageFrames_.erase(*candidate.image);
        else shadowFrames_.erase(*candidate.shadow);
    }
}

#undef HUD_TRY
} // namespace hud
