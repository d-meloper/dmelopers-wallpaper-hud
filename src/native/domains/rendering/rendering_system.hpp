#pragma once

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dxgi1_2.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <cstdint>
#include <cmath>
#include <array>
#include <compare>
#include <chrono>
#include <optional>
#include <string>
#include <map>
#include <limits>
#include <span>
#include <vector>
#include <utility>

#include "core/object.hpp"
#include "core/outline.hpp"
#include "decoded_image.hpp"
#include "image_draw_size.hpp"
#include "native/particle_clip.hpp"
#include "native/domains/animation/animation_loop_state.hpp"
#include "image_color_fill.hpp"
#include "image_filter.hpp"
#include "image_shadow.hpp"
#include "image_nine_slice.hpp"
#include "native/diagnostics.hpp"
#include "text_render.hpp"
#include "rect_outline_raster.hpp"
#include "native/domains/scene/detail_scene_paint.hpp"

namespace hud {
struct SceneObject;
struct AnimationLoopClip;

struct OpacityLoopClock {
    std::uint64_t rendererGeneration{};
    std::chrono::steady_clock::time_point sampledAt{};
    LARGE_INTEGER counter{},frequency{};
    DXGI_RATIONAL compositionRate{};
};

// A read-only lease view. Native resources remain private to the renderer and
// cannot gain an accidental extra owner by copying a public binding record.
class OpacityLoopBinding {
public:
    OpacityLoopBinding(OpacityLoopBinding&&) noexcept=default;
    OpacityLoopBinding& operator=(OpacityLoopBinding&&) noexcept=default;
    OpacityLoopBinding(const OpacityLoopBinding&)=delete;
    OpacityLoopBinding& operator=(const OpacityLoopBinding&)=delete;
    const LoopNativeToken& token() const { return token_; }
    std::uint64_t epoch() const { return epoch_; }
    std::size_t visualIndex() const { return visualIndex_; }
private:
    friend class RenderingSystem;
    OpacityLoopBinding(LoopNativeToken token,std::uint64_t epoch,std::size_t visual,HWND window)
        :token_(std::move(token)),epoch_(epoch),visualIndex_(visual),window_(window) {}
    LoopNativeToken token_;
    std::uint64_t epoch_{};
    std::size_t visualIndex_{};
    HWND window_{};
    float baseOpacity_{1},lastOpacity_{1};
    bool pendingCleared_{};
    Microsoft::WRL::ComPtr<IDCompositionAnimation> animation_;
    Microsoft::WRL::ComPtr<IDCompositionEffectGroup> effect_;
};

struct ImagePixelSnapTarget {
    double left{},top{}; // Unrounded target image origin, in physical pixels.
    float scaleX{},scaleY{}; // Target pixels per source pixel.
    bool valid() const {
        return std::isfinite(left) && std::isfinite(top) && std::isfinite(scaleX) && std::isfinite(scaleY) &&
            scaleX>0 && scaleY>0;
    }
    bool operator==(const ImagePixelSnapTarget&) const = default;
};

struct ImageRasterBasis {
    double width{},height{},shadowScale{}; // Physical pixels before rotation or clipping.
    bool operator==(const ImageRasterBasis&) const = default;
};

bool usesImageDisplayTiers(const SceneObject& object);
unsigned imageDisplayTier(const DecodedImage& image,const ImageRasterBasis& basis);

struct ImageDisplayRaster {
    std::shared_ptr<const DecodedImage> image;
    std::optional<ImageRasterBasis> frozenBasis;
};

struct RenderItem {
    std::uint64_t id;
    std::shared_ptr<const DecodedImage> image;
    Geometry geometry;
    std::size_t frame{};
    std::int64_t loadOrder{};
    std::optional<OutlineStyle> outline;
    unsigned part{}; // Additional visuals owned by the same scene object.
    float opacity{1.0f};
    Point outlineRasterScale{}; // Stable image raster scale while presentation scales the visual.
    SortingLayer sortingLayer{SortingLayer::Desktop};
    std::shared_ptr<const PreparedText> text;
    double textRasterScale{};
    double cropTop{},cropBottom{},cropLeft{},cropRight{};
    // Runtime bar fill clips the displayed image without changing its cached source pixels.
    double displayCropLeft{},displayCropRight{};
    ImageShadow shadow;
    double shadowRasterScale{}; // Stable local-DIP scale before presentation DPI.
    ImageFilterMode filterMode{ImageFilterMode::Smooth};
    ImageNineSlice nineSlice;
    // Component-local alpha before the runtime presentation multiplier. This
    // avoids recovering local alpha by division when a frame starts at zero.
    std::optional<float> baseOpacity;
    std::optional<ImagePixelSnapTarget> pixelSnapTarget;
    bool flipX{},flipY{};
    // Renderer-only source. It never becomes a scene/image/input component.
    std::optional<RectMaskDescriptor> rectMask;
    bool rectOutlineDynamic{};
    unsigned slotDepth{}; // Paint after the owning Slot at the same layer and OIL.
    DetailPaintTier detailTier{};
    bool detailSceneOwned{};
    std::weak_ptr<const DecodedImage> imageSource; // Logical owner when pixels come from a display variant.
    bool outgoingDetailRelease{}; // The old detail still paints, without adopting the current raster scope.
    ImageColorFill colorFill;
    // A projected copy shares source pixels but owns its screen-space clip.
    unsigned viewport{};
    std::optional<PixelRect> viewportClip;
    bool frozenViewport{};
};
template<class Paint> inline constexpr bool sortingLessWithSlotDepth(const Paint& a,const Paint& b) {
    if (a.detailTier!=b.detailTier) return a.detailTier<b.detailTier;
    if (a.sortingLayer!=b.sortingLayer || a.loadOrder!=b.loadOrder) return sortingLess<Paint>(a,b);
    return a.slotDepth<b.slotDepth;
}
inline constexpr bool sortingLess(const RenderItem& a,const RenderItem& b) {
    return sortingLessWithSlotDepth(a,b);
}
struct RectOutlinePixels {
    unsigned width{},height{};
    std::array<std::uint8_t,25*25*4> bgra{};
};
struct RectOutlineFullPixels {
    unsigned width{},height{};
    std::vector<std::uint8_t> bgra;
};
struct RectOutlinePaint {
    std::shared_ptr<const RectOutlineRaster> raster;
    std::shared_ptr<const RectOutlinePixels> pixels;
    // Explicit diagnostic sessions only; normal rendering keeps no full CPU copy.
    std::shared_ptr<const RectOutlineFullPixels> fullPixels;
    std::uint64_t frameGeneration{},auxGeneration{},deviceGeneration{};
    std::int64_t domainFirstX{},domainFirstY{};
    std::uint64_t fullWidth{},fullHeight{};
};
struct RectOutlineCounters {
    // bakes/uploads describe the bounded common source; fullBakes describes
    // final raster preparation. Nominal GPU bytes exclude Windows allocations,
    // CPU containers and optional diagnostic copies.
    std::uint64_t bakes{},uploads{};
    std::size_t liveSurfaces{},childVisuals{},nominalBytes{};
    std::uint64_t fullBakes{},surfaceCreates{},spanBlits{};
    std::size_t fullNominalBytes{},auxNominalBytes{},workspaceNominalBytes{},cpuReadbackBytes{},idleFullBytes{};
};
inline constexpr unsigned linkedSlotAliasPart=16;
inline constexpr unsigned imageShadowPart=32;
// A paired Slot hover uses its own image visual, outside alias and shadow parts.
inline constexpr unsigned slotHoverImagePart=40;
inline constexpr bool shadowImagePart(unsigned part) { return part==imageShadowPart || part==imageShadowPart+linkedSlotAliasPart; }
inline constexpr bool primaryImagePart(unsigned part) {
    return part==0 || part==linkedSlotAliasPart || part==slotHoverImagePart;
}
static_assert(slotHoverImagePart!=0 && slotHoverImagePart<64 &&
    (slotHoverImagePart&linkedSlotAliasPart)==0 && !shadowImagePart(slotHoverImagePart));
struct RenderLayer {
    HWND window{};
    std::span<const RenderItem> items;
    PixelRect bounds;
    float scaleX{1},scaleY{1};
};

struct PresentationVisual {
    HWND window{};
    std::uint64_t objectId{};
    unsigned part{};
    std::size_t index{};
    float baseOpacity{1};
    D2D1_MATRIX_3X2_F baseTransform{1,0,0,1,0,0};
    float opacity{1}; // Last successfully submitted visual alpha.
};
struct PresentationUpdate {
    std::size_t index{};
    float opacity{1}; // Runtime factor; the retained component alpha is applied once.
    std::optional<D2D1_MATRIX_3X2_F> transform; // Absolute layer-local matrix.
};
struct PresentationCounters {
    std::uint64_t fullSubmissions{},registryRebuilds{},effectCreations{},batches{},visualUpdates{};
};
// Retains only composed CPU descriptors. A normal scene synchronization clears
// this cache; runtime frames may reuse unchanged static objects, including
// component-local alpha when only the presentation multiplier changes. GPU visual
// ownership stays with RenderingSystem.
struct ImageStylePreview {
    struct Outline {
        bool enabled{};
        OutlineStyle style;
        bool operator==(const Outline&) const=default;
    };
    std::optional<ImageShadow> shadow;
    std::optional<Outline> outline;
    std::optional<ImageNineSlice> nineSlice;
    std::optional<ImageColorFill> colorFill;
    bool operator==(const ImageStylePreview&) const=default;
};

struct ImageDetailsPreviewPixels {
    unsigned width{},height{};
    std::vector<std::uint8_t> premultipliedBgra;
};

class RenderCompositionCache {
public:
    void clear() { entries_.clear(); screen_.reset(); }
    template<class Predicate> void eraseIf(Predicate&& matches) {
        std::erase_if(entries_,[&](const auto& entry) { return matches(entry.first); });
    }
    void append(const SceneObject& object,const Object& display,const Object& logicalWorld,
        const Screen& screen,const std::optional<Geometry>& cachedGeometry,bool animatedGeometry,
        float opacity,bool cacheEligible,bool allowReuse,
        std::vector<RenderItem>& destination,std::vector<Geometry>& placements,double itemSurfaceScale=1,
        const std::optional<ImagePixelSnapTarget>& snapTarget={},std::optional<bool> outlineOverride={},
        bool stableImageRaster=false,const ImageStylePreview* imageStyle=nullptr,ImageFit imageFit=ImageFit::Stretch,
        const ImageDisplayRaster& imageRaster={});
    std::uint64_t recompositions() const { return recompositions_; }
    std::uint64_t reuses() const { return reuses_; }
private:
    struct ImagePaintProperties {
        std::array<double,7> placementAndCrop{};
        ImageShadow shadow;
        ImageNineSlice nineSlice;
        ImageColorFill colorFill;
        ImageFilterMode filterMode{};
        unsigned pixelGrid{};
        bool flipX{},flipY{};
        bool operator==(const ImagePaintProperties&) const=default;
    };
    struct Entry {
        Object display,logicalWorld;
        std::optional<Geometry> geometry;
        bool animatedGeometry{};
        const DecodedImage* sourceImage{};
        const DecodedImage* displayImage{};
        std::optional<ImageRasterBasis> frozenBasis;
        std::size_t sourceFrame{};
        const PreparedText* preparedText{};
        unsigned componentMask{};
        std::optional<ImagePaintProperties> imageProperties;
        std::optional<OutlineStyle> outline;
        bool feedbackOutline{};
        bool stableImageRaster{};
        double itemSurfaceScale{1};
        ImageFit imageFit{};
        std::optional<ImagePixelSnapTarget> pixelSnapTarget;
        std::vector<RenderItem> items;
        std::vector<Geometry> placements;
    };
    std::map<std::uint64_t,Entry> entries_;
    std::optional<Screen> screen_;
    std::uint64_t recompositions_{},reuses_{};
};

class RenderingSystem {
public:
    class Presentation;
    using DetailRasterContext=std::pair<std::uint64_t,std::uint64_t>; // Workspace epoch and detail object ID.
    struct DetailRasterReuseContext {
        std::uint64_t epoch{},generation{};
        bool editing{};
        bool operator==(const DetailRasterReuseContext&) const = default;
    };
    explicit RenderingSystem(DiagnosticsStore* diagnostics = nullptr,bool rectOutlineReadback = false)
        : diagnostics_(diagnostics),rectOutlineReadback_(rectOutlineReadback) {}
    void setDiagnostics(DiagnosticsStore* diagnostics) { diagnostics_=diagnostics; }
    HRESULT initialize(HWND window);
    HRESULT drawScene(std::span<const RenderItem> items, PixelRect bounds, double dpi);
    HRESULT drawLayers(std::span<const RenderLayer> layers,double dpi,bool* submitted=nullptr,bool discardInactive=false);
    void setSceneRasterContext(std::optional<std::pair<std::uint64_t,std::uint64_t>> context,
        DetailRasterContext detailContext,std::optional<DetailRasterReuseContext> detailReuseContext,
        bool detailTransition);
    std::uint64_t presentationEpoch() const { return presentationEpoch_; }
    std::span<const PresentationVisual> presentationVisuals() const { return presentationVisuals_; }
    // Admission may prepare an existing visual's opacity effect. Stable updates
    // allocate no resources and return S_FALSE when full synchronization is required.
    HRESULT preparePresentation(std::uint64_t epoch,std::span<const std::size_t> indices);
    HRESULT updatePresentation(std::uint64_t epoch,std::span<const PresentationUpdate> updates);
    std::optional<OpacityLoopClock> opacityLoopClock() const;
    std::span<const OpacityLoopBinding> opacityLoopBindings() const { return opacityLoops_; }
    bool opacityLoopFaulted() const { return opacityLoopFaulted_; }
    void acknowledgeOpacityLoopRecovery();
    HRESULT bindOpacityLoop(std::uint64_t epoch,std::size_t visualIndex,const LoopNativeToken&,
        const AnimationLoopClip&,double phaseMs,const OpacityLoopClock&,float nonIdleFactor=1,bool commit=true);
    HRESULT clearOpacityLoop(std::uint64_t epoch,std::size_t visualIndex,const LoopNativeToken&,
        float currentFactor,bool commit=true);
    // Deferred cleanup joins a full scene replacement or shutdown. Normal
    // pause/takeover uses clearOpacityLoop with the current logical sample.
    HRESULT clearOpacityLoops(bool commit=false);
    // One shared image and bounded visual/animation pool. Playback submits time
    // curves once; the compositor advances them without application frame work.
    HRESULT prepareParticleEffect(HWND window,std::shared_ptr<const DecodedImage> image,
        PixelRect monitorBounds,std::size_t capacity=64,
        SortingLayer sortingLayer=SortingLayer::InventoryHighlight,
        std::int64_t orderInLayer=(std::numeric_limits<std::int64_t>::max)(),
        DetailPaintTier detailTier=DetailPaintTier::Scene);
    HRESULT playParticleClip(const ParticleClip& clip,LARGE_INTEGER absoluteBeginTime,bool commit=true);
    HRESULT freezeParticleClip(const ParticleClip& clip,double elapsed);
    HRESULT clearParticleEffect(bool commit=true);
    HRESULT releaseParticleEffect(bool commit=true);
    bool particleEffectActive() const { return particles_.attached; }
    const DecodedImage* particleEffectImage() const { return particles_.asset.image.get(); }
    // Admission/cleanup can join the same composition batch as a scene change.
    HRESULT flushComposition();
    PresentationCounters presentationCounters() const { return presentationCounters_; }
    static ImageRasterBasis imageRasterBasis(const SceneObject& object,const Object& stablePose,const Screen& screen,
        ImageFit imageFit=ImageFit::Stretch);
    static void composeObject(const SceneObject& object,const Object& display,const Object& logicalWorld,
        const Screen& screen,const std::optional<Geometry>& cachedGeometry,bool animatedGeometry,
        float opacity,std::vector<RenderItem>& destination,std::vector<Geometry>& placements,
        double itemSurfaceScale=1,const std::optional<ImagePixelSnapTarget>& snapTarget={},
        std::optional<bool> outlineOverride={},bool stableImageRaster=false,const ImageStylePreview* imageStyle=nullptr,
        ImageFit imageFit=ImageFit::Stretch,const ImageDisplayRaster& imageRaster={});
    static std::optional<ImagePixelSnapTarget> pixelSnapTarget(const SceneObject& object,const Object& target,
        const Screen& screen,double itemSurfaceScale=1,ImageFit imageFit=ImageFit::Stretch);
    HRESULT renderImageDetailsPreview(const RenderItem& image,const RenderItem* shadow,double dpi,
        ImageDetailsPreviewPixels& result);
    HRESULT renderSceneThumbnail(std::span<const RenderItem* const> items,double dpi,
        ImageDetailsPreviewPixels& result);
    void forgetWindow(HWND window);
    std::wstring description() const { return description_; }
    std::uint64_t submissions() const { return submissions_; }
    std::uint64_t bitmapDrawCalls() const { return bitmapDrawCalls_; }
    std::uint64_t compositionCommits() const { return compositionCommits_; }
    std::optional<RectOutlinePaint> rectOutlinePaint(HWND window,std::uint64_t id,unsigned part,unsigned viewport=0) const;
    RectOutlineCounters rectOutlineCounters() const;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> memoryAdapter() const { return memoryAdapter_; }
    SceneCounts resourceCounts() const {
        SceneCounts value;
        value.d3dDevices = d3d_ ? 1 : 0;
        value.imageAssets = assets_.size();
        for (const auto& entry : assets_) {
            if (entry.second.swapchain) ++value.swapchains;
            value.atlasPages += entry.second.atlas.size();
            value.decodedBytes += entry.second.image->decodedBytes();
        }
        if (particles_.asset.image) {
            const auto shared=assets_.find(particles_.asset.image.get());
            if (shared==assets_.end()) {
                ++value.imageAssets;
                value.decodedBytes+=particles_.asset.image->decodedBytes();
            }
            if (particles_.asset.swapchain && (shared==assets_.end() ||
                shared->second.swapchain.Get()!=particles_.asset.swapchain.Get())) ++value.swapchains;
        }
        return value;
    }
private:
    struct RectAuxKey {
        RectOutlineRecipe recipe;
        std::uint32_t color{};
        std::uint64_t deviceGeneration{};
        std::uint32_t formatTag{DXGI_FORMAT_B8G8R8A8_UNORM},algorithmVersion{1};
        bool operator==(const RectAuxKey&) const = default;
        bool operator<(const RectAuxKey& other) const;
    };
    struct RectAux {
        RectAuxKey key;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> source;
        std::shared_ptr<const RectOutlinePixels> pixels;
        std::uint64_t generation{};
    };
    struct RectFrameKey {
        RectAuxKey aux;
        RectOutlineAxis x,y;
        std::int64_t domainFirstX{},domainFirstY{};
        std::uint64_t width{},height{};
        double sourceGridScale{},logicalWidth{},logicalHeight{},radiusExact{},percent{};
        ImageFilterMode sampler{ImageFilterMode::Smooth};
        std::uint32_t outputMode{1}; // BorderOnly; image+border has a different owner.
        bool operator==(const RectFrameKey&) const = default;
        bool operator<(const RectFrameKey& other) const;
    };
    struct RectFrame {
        RectFrameKey key;
        Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
        Microsoft::WRL::ComPtr<IDCompositionVirtualSurface> virtualSurface;
        std::shared_ptr<RectAux> aux;
        std::shared_ptr<const RectOutlineFullPixels> fullPixels;
        std::uint64_t used{},generation{},detailScope{};
        std::size_t bytes{}; // Logical BGRA bytes; sparse physical allocation is Windows-owned.
    };
    struct Asset {
        std::shared_ptr<const DecodedImage> image;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swapchain;
        std::vector<Microsoft::WRL::ComPtr<IDCompositionSurface>> atlas;
        bool hasBacking() const { return swapchain || !atlas.empty(); }
    };
    struct Visual {
        struct NinePatch {
            Microsoft::WRL::ComPtr<IDCompositionVisual> handle;
            Microsoft::WRL::ComPtr<IDCompositionVisual> clipVisual;
            Microsoft::WRL::ComPtr<IDCompositionVisual> content;
            std::optional<D2D1_MATRIX_3X2_F> matrix;
            std::optional<D2D1_RECT_F> clip;
        };
        Microsoft::WRL::ComPtr<IDCompositionVisual> handle;
        Microsoft::WRL::ComPtr<IDCompositionVisual> viewport;
        std::optional<PixelRect> viewportClip;
        IDCompositionVisual* node() const { return viewport?viewport.Get():handle.Get(); }
        Microsoft::WRL::ComPtr<IDCompositionEffectGroup> opacityEffect;
        bool opacityLoopOwned{}; // Native scalar binding; CPU submission must first revoke it.
        Microsoft::WRL::ComPtr<IDCompositionVisual> content;
        Microsoft::WRL::ComPtr<IDCompositionVisual> imageClip;
        Microsoft::WRL::ComPtr<IDCompositionVisual> raster;
        Microsoft::WRL::ComPtr<IDCompositionSurface> rasterSurface;
        bool rasterized{};
        const DecodedImage* image{};
        const PreparedText* text{};
        const IDCompositionSurface* textSurface{};
        std::size_t frame{static_cast<std::size_t>(-1)};
        unsigned page{static_cast<unsigned>(-1)};
        std::optional<D2D1_MATRIX_3X2_F> matrix;
        std::optional<float> opacity;
        std::optional<D2D1_RECT_F> clip;
        bool softClip{};
        DetailPaintTier detailTier{DetailPaintTier::Scene};
        SortingLayer sortingLayer{SortingLayer::Desktop};
        std::int64_t orderInLayer{};
        std::array<NinePatch,9> ninePatches;
        bool ninePatchVisible{};
        std::optional<ImageFilterMode> nineFilter;
        std::optional<ImageFilterMode> imageFilter;
        std::shared_ptr<RectFrame> rectFrame;
        std::shared_ptr<const RectOutlineRaster> rectRaster;
        std::optional<D2D1_MATRIX_3X2_F> rectContentMatrix;
        std::optional<ImageFilterMode> rectFilter;
    };
    struct Layer {
        using VisualKey=std::tuple<std::uint64_t,unsigned,unsigned>;
        Microsoft::WRL::ComPtr<IDCompositionTarget> target;
        Microsoft::WRL::ComPtr<IDCompositionVisual> root;
        Microsoft::WRL::ComPtr<IDCompositionVisual> sceneRoot;
        std::map<VisualKey,Visual> visuals;
        std::vector<VisualKey> order;
        PixelRect bounds{};
        float scaleX{1},scaleY{1};
        bool invalid{true};
    };
    struct ParticlePoolVisual {
        Microsoft::WRL::ComPtr<IDCompositionVisual> handle;
        Microsoft::WRL::ComPtr<IDCompositionVisual> imageVisual;
        Microsoft::WRL::ComPtr<IDCompositionEffectGroup> opacityEffect;
        Microsoft::WRL::ComPtr<IDCompositionScaleTransform> scale;
        std::array<Microsoft::WRL::ComPtr<IDCompositionAnimation>,4> animations;
    };
    struct ParticlePool {
        Asset asset;
        Microsoft::WRL::ComPtr<IDCompositionVisual> root;
        std::vector<ParticlePoolVisual> visuals;
        HWND window{};
        PixelRect monitorBounds{};
        std::size_t prepared{},capacity{};
        DetailPaintTier detailTier{DetailPaintTier::Scene};
        SortingLayer sortingLayer{SortingLayer::InventoryHighlight};
        std::int64_t orderInLayer{(std::numeric_limits<std::int64_t>::max)()};
        bool attached{},playing{};
    };
    struct ImageFrameKey {
        const DecodedImage* image{};
        std::size_t frame{};
        std::uint32_t color{};
        unsigned radius{};
        float scaleX{},scaleY{};
        ImageFilterMode filterMode{ImageFilterMode::Smooth};
        double cropTop{},cropBottom{},cropLeft{},cropRight{};
        ImageNineSlice nineSlice;
        unsigned outputWidth{},outputHeight{};
        double borderScale{};
        double outlineRadius{};
        ImageColorFill colorFill;
        auto operator<=>(const ImageFrameKey&) const = default;
    };
    struct RetainedPresentationVisual {
        Layer* layer{};
        Visual* visual{};
        std::uint64_t seen{};
    };
    struct ImageFrame {
        // The canonical scaled image and optional ring share a position-free
        // raster. Translation never chooses a different set of source pixels.
        Microsoft::WRL::ComPtr<IDCompositionSurface> surface;
        std::weak_ptr<const DecodedImage> owner;
        unsigned width{},height{};
        float left{},top{},scaleX{1},scaleY{1};
        std::size_t bytes{};
        std::uint64_t used{},detailScope{},detailReuseScope{};
        bool slotHighlight{},releaseOnly{};
    };
    struct OffscreenImageFrame {
        ImageFrame frame;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bitmap;
    };
    struct ShadowFrameKey {
        const DecodedImage* image{};
        std::size_t frame{};
        std::uint32_t color{};
        double opacity{},blur{},angle{},distance{},spread{};
        double cropTop{},cropBottom{},cropLeft{},cropRight{};
        float scaleX{},scaleY{};
        ImageFilterMode filterMode{ImageFilterMode::Smooth};
        ImageNineSlice nineSlice;
        unsigned outputWidth{},outputHeight{};
        double borderScale{};
        ImageShadowType type{ImageShadowType::Original};
        ImageFloorShadowOptions floor;
        bool flipX{},flipY{};
        auto operator<=>(const ShadowFrameKey&) const = default;
    };
    HRESULT imageFrame(const RenderItem& item,float scaleX,float scaleY,unsigned radius,ImageFrame*& result,
        OffscreenImageFrame* offscreen=nullptr);
    HRESULT outlineColor(ID2D1Image* source,ID2D1Image* lower,ID2D1Image* upper,float fraction,
        std::uint32_t rgb,Microsoft::WRL::ComPtr<ID2D1Effect>& color);
    HRESULT prepareRectFrame(const RenderItem& item,const RectOutlineRaster& raster,std::shared_ptr<RectFrame>& frame);
    HRESULT prepareRectAux(const RenderItem& item,const RectOutlineRaster& raster,std::shared_ptr<RectAux>& aux);
    HRESULT bakeRectFrame(RectFrame& frame,const RectOutlineRaster& raster);
    HRESULT drawRectOutline(Visual& visual,const RenderItem& item,PixelRect bounds,double dpi,bool invalid,bool& changed);
    void trimRectFrames();
    HRESULT shadowFrame(const RenderItem& item,float scaleX,float scaleY,ImageFrame*& result,
        OffscreenImageFrame* offscreen=nullptr);
    void useImageFrame(ImageFrame& frame,const RenderItem& item);
    void collectImageFrames(std::span<const RenderLayer> layers,double dpi,bool discardInactive);
    void trimImageFrames();
    // Zero is the common scene scope. Exact backing also used there can stay
    // in the normal bounded cache after a detail scene is replaced.
    std::uint64_t activeDetailRasterScope() const {
        return detailRasterContext_.second?detailRasterScopeSerial_:0;
    }
    std::uint64_t detailRasterScope(const RenderItem& item) const {
        return item.detailSceneOwned?activeDetailRasterScope():0;
    }
    bool keepsRasterScope(std::uint64_t detailScope) const {
        return !detailScope || detailScope==activeDetailRasterScope();
    }
    std::uint64_t detailImageReuseScope(const RenderItem& item) const {
        return stampDetailRasters_ && item.detailSceneOwned && item.part!=slotHoverImagePart &&
            item.image->atlas.empty() && !item.image->animated()?detailReuseSerial_:0;
    }
    void invalidatePresentation();
    void updateOpacityLoopScalar(const OpacityLoopBinding&,float opacity,bool nativeOwned);
    HRESULT rebuildPresentation(std::span<const RenderLayer> layers);
    HRESULT drawLayer(Layer& layer,const RenderLayer& input,const std::map<const DecodedImage*,Asset>& assets,double dpi,bool& dirty);
    HRESULT insertParticleVisual(Layer& layer);
    HRESULT upload(std::shared_ptr<const DecodedImage> image, Asset& asset);
    HRESULT uploadAtlas(std::shared_ptr<const DecodedImage> image, Asset& asset);
    HRESULT counted(DiagnosticEvent event, HRESULT result, std::uint64_t token) {
        if (diagnostics_) diagnostics_->event(event, SUCCEEDED(result), token);
        return result;
    }
    DiagnosticsStore* diagnostics_{};
    Microsoft::WRL::ComPtr<ID3D11Device> d3d_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> memoryAdapter_;
    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2dFactory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2d_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> composition_;
    HWND primaryWindow_{};
    std::map<HWND,Layer> layers_;
    ParticlePool particles_;
    bool compositionDirty_{};
    std::map<const DecodedImage*, Asset> assets_;
    std::map<ImageFrameKey,ImageFrame> imageFrames_;
    std::map<ShadowFrameKey,ImageFrame> shadowFrames_;
    std::map<RectFrameKey,std::weak_ptr<RectFrame>> rectFrames_;
    std::vector<std::weak_ptr<RectFrame>> rectAllFrames_;
    std::vector<std::shared_ptr<RectFrame>> rectIdleFrames_;
    std::vector<std::shared_ptr<RectFrame>> rectRetiredFrames_;
    std::map<RectAuxKey,std::weak_ptr<RectAux>> rectAux_;
    std::vector<std::weak_ptr<RectAux>> rectAllAux_;
    std::array<Microsoft::WRL::ComPtr<ID2D1Bitmap1>,3> rectInputs_;
    Microsoft::WRL::ComPtr<IDCompositionSurface> rectAuxSurface_;
    std::uint64_t rectBakes_{},rectUploads_{},rectFullBakes_{},rectSurfaceCreates_{},rectSpanBlits_{},rectGeneration_{};
    std::uint64_t rectDeviceGeneration_{};
    bool rectOutlineReadback_{};
    std::uint64_t imageFrameTick_{};
    std::optional<std::pair<std::uint64_t,std::uint64_t>> sceneRasterContext_;
    DetailRasterContext detailRasterContext_{};
    std::uint64_t detailRasterScopeSerial_{};
    std::optional<DetailRasterReuseContext> detailReuseContext_;
    std::uint64_t detailReuseSerial_{},closedDetailReuseScope_{};
    bool stampDetailRasters_{};
    bool retainInactiveRasters_{};
    TextRenderCache textCache_;
    std::wstring description_;
    std::uint64_t submissions_{};
    std::uint64_t bitmapDrawCalls_{}, compositionCommits_{};
    std::uint64_t presentationEpoch_{1},presentationBatch_{};
    std::uint64_t opacityLoopGeneration_{};
    bool opacityLoopFaulted_{},opacityLoopDetachPending_{};
    static constexpr std::size_t opacityLoopLimit=128;
    std::vector<OpacityLoopBinding> opacityLoops_;
    std::vector<PresentationVisual> presentationVisuals_;
    std::vector<RetainedPresentationVisual> retainedPresentationVisuals_;
    PresentationCounters presentationCounters_;
};

} // namespace hud
