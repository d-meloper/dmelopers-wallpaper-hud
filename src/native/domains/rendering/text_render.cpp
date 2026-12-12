#include "text_render.hpp"
#include "text_runtime.hpp"
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <dxgi.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

namespace hud {
namespace {
using Microsoft::WRL::ComPtr;
constexpr std::size_t unusedBudget=64ull*1024*1024;
constexpr std::size_t surfaceBudget=64ull*1024*1024;
constexpr std::size_t unusedEntryLimit=256;

#define TEXT_TRY(call) do { const HRESULT textHr_=(call); if (FAILED(textHr_)) return textHr_; } while(false)

// Enter with no outstanding caller BeginDraw; each draw is balanced here.
// Restore all state modified here, including on effect/allocation failures.
struct ContextState {
    ID2D1DeviceContext* context;
    ComPtr<ID2D1Image> target;
    D2D1_MATRIX_3X2_F transform{};
    D2D1_TEXT_ANTIALIAS_MODE textAntialias{};
    D2D1_PRIMITIVE_BLEND primitiveBlend{};
    float dpiX{},dpiY{};
    explicit ContextState(ID2D1DeviceContext* value):context(value) {
        context->GetTarget(&target); context->GetTransform(&transform); context->GetDpi(&dpiX,&dpiY);
        textAntialias=context->GetTextAntialiasMode(); primitiveBlend=context->GetPrimitiveBlend();
    }
    ~ContextState() {
        context->SetTarget(target.Get()); context->SetTransform(transform); context->SetDpi(dpiX,dpiY);
        context->SetTextAntialiasMode(textAntialias); context->SetPrimitiveBlend(primitiveBlend);
    }
};
struct Drawing {
    ID2D1DeviceContext* context;
    bool finished{};
    explicit Drawing(ID2D1DeviceContext* value):context(value) { context->BeginDraw(); }
    ~Drawing() { if (!finished) context->EndDraw(); }
    HRESULT end() { finished=true; return context->EndDraw(); }
};
struct SurfaceDrawing {
    IDCompositionSurface* surface;
    bool finished{};
    ~SurfaceDrawing() { if (!finished) surface->EndDraw(); }
    HRESULT end() { finished=true; return surface->EndDraw(); }
};
struct PixelBounds {
    double left{},top{},right{},bottom{};
    UINT32 width{},height{};
    std::size_t bytes{};
};
HRESULT dimensions(PixelBounds& value,UINT32 maximum) {
    const auto width=value.right-value.left,height=value.bottom-value.top;
    if (!std::isfinite(width) || !std::isfinite(height) || width<1 || height<1 ||
        width>maximum || height>maximum) return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    const auto bytes=width*height*4;
    if (!std::isfinite(bytes) || bytes>static_cast<double>(surfaceBudget)) return E_OUTOFMEMORY;
    value.width=static_cast<UINT32>(width); value.height=static_cast<UINT32>(height);
    value.bytes=static_cast<std::size_t>(bytes); return S_OK;
}
struct RasterGeometry {
    PixelBounds base,result;
    unsigned outlineRadius{},spreadRadius{};
    float shadowX{},shadowY{},shadowSigma{};
};
HRESULT rasterGeometry(const PreparedText& text,double scale,UINT32 maximum,RasterGeometry& value) {
    if (!text.layout || !std::isfinite(scale) || scale<=0 ||
        !std::isfinite(text.width) || !std::isfinite(text.height) || text.width<=0 || text.height<=0)
        return E_INVALIDARG;
    const auto& options=text.value;
    const bool fixed=options.sizeMode==TextSizeMode::Fixed;
    const auto overhangLeft=fixed?0:text.overhangLeft,overhangTop=fixed?0:text.overhangTop;
    const auto overhangRight=fixed?0:text.overhangRight,overhangBottom=fixed?0:text.overhangBottom;
    if (!std::isfinite(overhangLeft) || !std::isfinite(overhangTop) || !std::isfinite(overhangRight) ||
        !std::isfinite(overhangBottom) || overhangLeft<0 || overhangTop<0 || overhangRight<0 || overhangBottom<0)
        return E_INVALIDARG;
    // One physical pixel protects antialiased glyphs and fractional origins.
    value.base={std::floor(-overhangLeft*scale)-1,std::floor(-overhangTop*scale)-1,
        std::ceil((text.width+overhangRight)*scale)+1,std::ceil((text.height+overhangBottom)*scale)+1};
    TEXT_TRY(dimensions(value.base,maximum));
    const auto outline=options.outline.enabled && options.outline.opacity>0?
        std::ceil(options.outline.width*scale):0;
    const auto spread=options.shadow.enabled && options.shadow.opacity>0?
        std::ceil(options.shadow.spread*scale):0;
    if (!std::isfinite(outline) || !std::isfinite(spread) || outline>maximum || spread>maximum)
        return D2DERR_EXCEEDS_MAX_BITMAP_SIZE;
    value.outlineRadius=static_cast<unsigned>(outline); value.spreadRadius=static_cast<unsigned>(spread);
    const auto& base=value.base;
    value.result={base.left-outline,base.top-outline,base.right+outline,base.bottom+outline};
    if (options.shadow.enabled && options.shadow.opacity>0) {
        const auto angle=options.shadow.angleRadians();
        const auto dx=options.shadow.distance*std::cos(angle)*scale;
        const auto dy=options.shadow.distance*std::sin(angle)*scale;
        const auto blur=std::ceil(options.shadow.blur*scale);
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(blur)) return E_INVALIDARG;
        value.shadowX=static_cast<float>(dx); value.shadowY=static_cast<float>(dy);
        value.shadowSigma=static_cast<float>(options.shadow.blur*scale/3);
        const auto expansion=outline+spread+blur;
        value.result.left=std::min(value.result.left,std::floor(base.left-expansion+dx));
        value.result.top=std::min(value.result.top,std::floor(base.top-expansion+dy));
        value.result.right=std::max(value.result.right,std::ceil(base.right+expansion+dx));
        value.result.bottom=std::max(value.result.bottom,std::ceil(base.bottom+expansion+dy));
    }
    return dimensions(value.result,maximum);
}
HRESULT fitRasterGeometry(const PreparedText& text,double& scale,UINT32 maximum,RasterGeometry& value) {
    if (!text.value.valid()) return E_INVALIDARG;
    const auto requested=rasterGeometry(text,scale,maximum,value);
    if (requested!=D2DERR_EXCEEDS_MAX_BITMAP_SIZE && requested!=E_OUTOFMEMORY) return requested;

    // Only the dimension checks above can report a size/budget failure here.
    // Fit the complete padded bounds, including rounded outline and shadow
    // extents, before allocating anything. Keep the original layout in DIPs.
    double lower=0,upper=std::min(scale,maximum/std::max({1.0,text.width,text.height}));
    for (unsigned step=0;step<24;++step) {
        const auto candidate=lower+(upper-lower)*0.5;
        RasterGeometry geometry;
        const auto result=rasterGeometry(text,candidate,maximum,geometry);
        if (result==D2DERR_EXCEEDS_MAX_BITMAP_SIZE || result==E_OUTOFMEMORY) upper=candidate;
        else if (FAILED(result)) return result;
        else { lower=candidate; value=geometry; }
    }
    if (lower<=0) return requested;
    scale=lower;
    return S_OK;
}
D2D1_VECTOR_4F rgba(std::uint32_t color,double opacity) {
    return D2D1::Vector4F(static_cast<float>((color>>16)&255)/255,
        static_cast<float>((color>>8)&255)/255,static_cast<float>(color&255)/255,static_cast<float>(opacity));
}
HRESULT dilate(ID2D1DeviceContext* context,ID2D1Image* source,unsigned radius,ComPtr<ID2D1Image>& output) {
    ComPtr<ID2D1Image> image=source;
    while (radius) {
        const auto step=std::min(radius,49u); radius-=step;
        ComPtr<ID2D1Effect> effect;
        TEXT_TRY(context->CreateEffect(CLSID_D2D1Morphology,&effect)); effect->SetInput(0,image.Get());
        TEXT_TRY(effect->SetValue(D2D1_MORPHOLOGY_PROP_MODE,D2D1_MORPHOLOGY_MODE_DILATE));
        TEXT_TRY(effect->SetValue(D2D1_MORPHOLOGY_PROP_WIDTH,step*2+1));
        TEXT_TRY(effect->SetValue(D2D1_MORPHOLOGY_PROP_HEIGHT,step*2+1));
        effect->GetOutput(&image);
    }
    output=std::move(image); return S_OK;
}
HRESULT alphaColor(ID2D1DeviceContext* context,ID2D1Image* source,std::uint32_t color,
    double opacity,float sigma,ComPtr<ID2D1Effect>& output) {
    ComPtr<ID2D1Effect> effect;
    TEXT_TRY(context->CreateEffect(CLSID_D2D1Shadow,&effect)); effect->SetInput(0,source);
    TEXT_TRY(effect->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,sigma));
    TEXT_TRY(effect->SetValue(D2D1_SHADOW_PROP_COLOR,rgba(color,opacity)));
    TEXT_TRY(effect->SetValue(D2D1_SHADOW_PROP_OPTIMIZATION,D2D1_SHADOW_OPTIMIZATION_BALANCED));
    output=std::move(effect); return S_OK;
}
struct EffectImage {
    ComPtr<ID2D1Image> image;
    D2D1_RECT_F bounds{};
    HRESULT prepare(ID2D1DeviceContext* context,ID2D1Effect* effect) {
        if (!effect) return S_OK;
        effect->GetOutput(&image);
        return context->GetImageLocalBounds(image.Get(),&bounds);
    }
    void draw(ID2D1DeviceContext* context,float x,float y) const {
        if (!image) return;
        // DrawImage maps the source rectangle's top-left to targetOffset.
        // Account for the negative local origin introduced by dilate/blur.
        context->DrawImage(image.Get(),D2D1::Point2F(x+bounds.left,y+bounds.top),bounds);
    }
};
HRESULT render(ID2D1DeviceContext* context,IDCompositionDevice* composition,const PreparedText& text,
    double scale,TextRaster& output) {
    RasterGeometry placement;
    TEXT_TRY(fitRasterGeometry(text,scale,context->GetMaximumBitmapSize(),placement));
    ContextState state(context);
    context->SetDpi(96,96); context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    context->SetTextAntialiasMode(text.value.smooth?D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE:D2D1_TEXT_ANTIALIAS_MODE_ALIASED);
    ComPtr<ID2D1Bitmap1> base;
    const auto baseProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    TEXT_TRY(context->CreateBitmap(D2D1::SizeU(placement.base.width,placement.base.height),nullptr,0,&baseProperties,&base));
    ComPtr<ID2D1SolidColorBrush> brush;
    const auto color=rgba(text.value.color,1);
    TEXT_TRY(context->CreateSolidColorBrush(D2D1::ColorF(color.x,color.y,color.z,color.w),&brush));
    context->SetTarget(base.Get());
    context->SetTransform(D2D1::Matrix3x2F::Scale(static_cast<float>(scale),static_cast<float>(scale))*
        D2D1::Matrix3x2F::Translation(static_cast<float>(-placement.base.left),static_cast<float>(-placement.base.top)));
    {
        Drawing drawing(context); context->Clear(D2D1::ColorF(0,0,0,0));
        const bool clip=text.value.sizeMode==TextSizeMode::Fixed;
        if (clip) context->PushAxisAlignedClip(D2D1::RectF(0,0,static_cast<float>(text.width),static_cast<float>(text.height)),
            D2D1_ANTIALIAS_MODE_ALIASED);
        context->DrawTextLayout(D2D1::Point2F(),text.layout.Get(),brush.Get(),D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
        if (clip) context->PopAxisAlignedClip();
        TEXT_TRY(drawing.end());
    }
    context->SetTarget(nullptr);
    ComPtr<ID2D1Image> silhouette;
    TEXT_TRY(dilate(context,base.Get(),placement.outlineRadius,silhouette));
    ComPtr<ID2D1Effect> outline,shadow;
    if (placement.outlineRadius) {
        ComPtr<ID2D1Effect> ring;
        TEXT_TRY(context->CreateEffect(CLSID_D2D1ArithmeticComposite,&ring));
        ring->SetInput(0,silhouette.Get()); ring->SetInput(1,base.Get());
        TEXT_TRY(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_COEFFICIENTS,D2D1::Vector4F(0,1,-1,0)));
        TEXT_TRY(ring->SetValue(D2D1_ARITHMETICCOMPOSITE_PROP_CLAMP_OUTPUT,TRUE));
        ComPtr<ID2D1Image> ringImage; ring->GetOutput(&ringImage);
        TEXT_TRY(alphaColor(context,ringImage.Get(),text.value.outline.color,text.value.outline.opacity,0,outline));
    }
    if (text.value.shadow.enabled && text.value.shadow.opacity>0) {
        ComPtr<ID2D1Image> expanded;
        TEXT_TRY(dilate(context,silhouette.Get(),placement.spreadRadius,expanded));
        TEXT_TRY(alphaColor(context,expanded.Get(),text.value.shadow.color,text.value.shadow.opacity,placement.shadowSigma,shadow));
    }
    EffectImage outlineImage,shadowImage;
    TEXT_TRY(outlineImage.prepare(context,outline.Get()));
    TEXT_TRY(shadowImage.prepare(context,shadow.Get()));
    TextRaster next;
    next.scale=scale;
    next.left=placement.result.left/scale; next.top=placement.result.top/scale;
    next.width=placement.result.width/scale; next.height=placement.result.height/scale;
    next.bytes=placement.result.bytes;
    TEXT_TRY(composition->CreateSurface(placement.result.width,placement.result.height,
        DXGI_FORMAT_B8G8R8A8_UNORM,DXGI_ALPHA_MODE_PREMULTIPLIED,&next.surface));
    ComPtr<IDXGISurface> surface; POINT offset{};
    TEXT_TRY(next.surface->BeginDraw(nullptr,IID_PPV_ARGS(&surface),&offset));
    SurfaceDrawing surfaceDrawing{next.surface.Get()};
    ComPtr<ID2D1Bitmap1> target;
    const auto targetProperties=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
    TEXT_TRY(context->CreateBitmapFromDxgiSurface(surface.Get(),&targetProperties,&target));
    context->SetTarget(target.Get());
    context->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(offset.x),static_cast<float>(offset.y)));
    {
        Drawing drawing(context);
        context->PushAxisAlignedClip(D2D1::RectF(0,0,static_cast<float>(placement.result.width),static_cast<float>(placement.result.height)),
            D2D1_ANTIALIAS_MODE_ALIASED);
        context->Clear(D2D1::ColorF(0,0,0,0));
        const auto x=static_cast<float>(placement.base.left-placement.result.left);
        const auto y=static_cast<float>(placement.base.top-placement.result.top);
        shadowImage.draw(context,x+placement.shadowX,y+placement.shadowY);
        outlineImage.draw(context,x,y);
        if (text.value.opacity>0) context->DrawBitmap(base.Get(),D2D1::RectF(x,y,x+placement.base.width,y+placement.base.height),
            static_cast<float>(text.value.opacity),D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        context->PopAxisAlignedClip();
        TEXT_TRY(drawing.end());
    }
    context->SetTarget(nullptr);
    TEXT_TRY(surfaceDrawing.end());
    output=std::move(next); return S_OK;
}
#undef TEXT_TRY
}

struct TextRenderCache::Impl {
    struct Key {
        const PreparedText* text{};
        std::uint64_t scale{};
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        std::size_t operator()(const Key& key) const {
            const auto a=std::hash<const void*>{}(key.text),b=std::hash<std::uint64_t>{}(key.scale);
            return a^(b+0x9e3779b9u+(a<<6)+(a>>2));
        }
    };
    struct Raster {
        TextRaster value;
        std::uint64_t used{},last{};
    };
    struct Entry {
        std::weak_ptr<const PreparedText> owner;
        std::shared_ptr<Raster> raster;
        std::uint64_t detailScope{};
    };
    std::unordered_map<Key,Entry,KeyHash> entries;
    std::vector<std::shared_ptr<Raster>> rasters;
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<IDCompositionDevice> composition;
    std::uint64_t tick{1},serial{},rendered{};

    void collect(std::uint64_t activeDetailScope,bool discardInactive=false) {
        std::erase_if(entries,[&](const auto& pair) {
            const auto& entry=pair.second;
            return entry.owner.expired() || (entry.detailScope && entry.detailScope!=activeDetailScope) ||
                (discardInactive && entry.raster->used!=tick);
        });
        // The vector is the one owner independent of the pointer lookup aliases.
        // This scan and the ordinary cache-hit path allocate nothing.
        std::erase_if(rasters,[](const auto& raster){return raster.use_count()==1;});
        std::size_t bytes{},count{};
        for (const auto& raster:rasters) if (raster->used!=tick) {
            bytes+=raster->value.bytes; ++count;
        }
        while (bytes>unusedBudget || count>unusedEntryLimit) {
            Raster* oldest{};
            for (const auto& raster:rasters) if (raster->used!=tick && (!oldest || raster->last<oldest->last)) oldest=raster.get();
            if (!oldest) break;
            bytes-=oldest->value.bytes; --count;
            std::erase_if(entries,[&](const auto& pair){return pair.second.raster.get()==oldest;});
            std::erase_if(rasters,[&](const auto& raster){return raster.get()==oldest;});
        }
    }
};
TextRenderCache::TextRenderCache():impl_(std::make_unique<Impl>()) {}
TextRenderCache::~TextRenderCache()=default;
TextRenderCache::TextRenderCache(TextRenderCache&&) noexcept=default;
TextRenderCache& TextRenderCache::operator=(TextRenderCache&&) noexcept=default;
void TextRenderCache::beginFrame() {
    if (!impl_) impl_=std::make_unique<Impl>();
    if (++impl_->tick==0) {
        impl_->tick=1;
        for (auto& [key,entry]:impl_->entries) { (void)key; entry.raster->used=0; }
    }
}
HRESULT TextRenderCache::frame(ID2D1DeviceContext* context,IDCompositionDevice* composition,
    const std::shared_ptr<const PreparedText>& text,double rasterScale,TextRaster& output,
    std::uint64_t detailScope) {
    if (!context || !composition || !text || !std::isfinite(rasterScale) || rasterScale<=0) return E_INVALIDARG;
    try {
        if (!impl_) impl_=std::make_unique<Impl>();
        auto& cache=*impl_;
        if (cache.context.Get()!=context || cache.composition.Get()!=composition) {
            cache.entries.clear(); cache.rasters.clear(); cache.context=context; cache.composition=composition;
        }
        const Impl::Key key{text.get(),std::bit_cast<std::uint64_t>(rasterScale)};
        if (const auto found=cache.entries.find(key);found!=cache.entries.end()) {
            auto& entry=found->second;
            if (!entry.owner.expired()) {
                if (entry.detailScope) entry.detailScope=detailScope;
                auto& raster=*entry.raster; raster.used=cache.tick; raster.last=++cache.serial;
                output=raster.value; return S_OK;
            }
            cache.entries.erase(found);
        }
        // The ordinary frame path uses pointer lookup. Compare appearance only
        // when another immutable layout is first introduced, never on a hit.
        std::shared_ptr<Impl::Raster> raster;
        for (const auto& [otherKey,entry]:cache.entries) if (otherKey.scale==key.scale) {
            if (const auto owner=entry.owner.lock();owner && owner->value==text->value &&
                owner->width==text->width && owner->height==text->height && owner->warning==text->warning &&
                owner->boundedAutomatic==text->boundedAutomatic &&
                owner->overhangLeft==text->overhangLeft && owner->overhangTop==text->overhangTop &&
                owner->overhangRight==text->overhangRight && owner->overhangBottom==text->overhangBottom) {
                raster=entry.raster; break;
            }
        }
        const bool created=!raster;
        if (!raster) {
            auto candidate=std::make_shared<Impl::Raster>();
            const auto hr=render(context,composition,*text,rasterScale,candidate->value);
            if (FAILED(hr)) return hr;
            raster=std::move(candidate);
        }
        raster->used=cache.tick; raster->last=++cache.serial;
        cache.entries.emplace(key,Impl::Entry{text,raster,detailScope});
        if (created) {
            try { cache.rasters.push_back(raster); }
            catch (...) { cache.entries.erase(key); throw; }
            ++cache.rendered;
        }
        output=raster->value; return S_OK;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
      catch (...) { return E_FAIL; }
}
void TextRenderCache::endFrame(std::uint64_t activeDetailScope,bool discardInactive) {
    if (impl_) impl_->collect(activeDetailScope,discardInactive);
}
void TextRenderCache::clear() {
    if (!impl_) return;
    impl_->entries.clear(); impl_->rasters.clear(); impl_->context.Reset(); impl_->composition.Reset();
}
std::size_t TextRenderCache::retainedBytes() const {
    if (!impl_) return 0;
    std::size_t bytes{};
    for (const auto& raster:impl_->rasters) bytes+=raster->value.bytes;
    return bytes;
}
std::size_t TextRenderCache::frameCount() const {
    return impl_?impl_->rasters.size():0;
}
std::uint64_t TextRenderCache::rasterizations() const { return impl_?impl_->rendered:0; }
}
