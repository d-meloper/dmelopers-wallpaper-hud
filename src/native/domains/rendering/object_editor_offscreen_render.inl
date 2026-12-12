// Included by renderer.cpp inside namespace hud.
namespace {
D2D1_RECT_F previewPaintBounds(const D2D1_MATRIX_3X2_F& matrix,const D2D1_RECT_F& source) {
    const D2D1::Matrix3x2F transform(matrix._11,matrix._12,matrix._21,matrix._22,matrix._31,matrix._32);
    const auto first=transform.TransformPoint(D2D1::Point2F(source.left,source.top));
    D2D1_RECT_F bounds{first.x,first.y,first.x,first.y};
    for (const auto x:{source.left,source.right}) for (const auto y:{source.top,source.bottom}) {
        const auto point=transform.TransformPoint(D2D1::Point2F(x,y));
        bounds.left=std::min(bounds.left,point.x); bounds.right=std::max(bounds.right,point.x);
        bounds.top=std::min(bounds.top,point.y); bounds.bottom=std::max(bounds.bottom,point.y);
    }
    return bounds;
}

struct ImagePreviewPaint {
    ID2D1Bitmap1* bitmap{};
    D2D1_MATRIX_3X2_F matrix{};
    D2D1_RECT_F source{};
    float opacity{};
    ImageFilterMode filterMode{};
    void draw(ID2D1DeviceContext& context,const D2D1::Matrix3x2F& fit) const {
        if (!bitmap || opacity<=0 || source.left>=source.right || source.top>=source.bottom) return;
        const D2D1::Matrix3x2F transform(matrix._11,matrix._12,matrix._21,matrix._22,matrix._31,matrix._32);
        context.SetTransform(transform*fit);
        context.DrawBitmap(bitmap,&source,opacity,filterMode==ImageFilterMode::Smooth?
            D2D1_BITMAP_INTERPOLATION_MODE_LINEAR:D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR,&source);
    }
};

// Restore the live renderer even if the optional preview fails to draw.
struct RestorePreviewContext {
    ID2D1DeviceContext& context;
    ComPtr<ID2D1Image> target;
    D2D1_MATRIX_3X2_F transform{};
    D2D1_TEXT_ANTIALIAS_MODE textAntialias{};
    float x{},y{};
    explicit RestorePreviewContext(ID2D1DeviceContext& value):context(value) {
        context.GetTarget(&target); context.GetTransform(&transform); context.GetDpi(&x,&y);
        textAntialias=context.GetTextAntialiasMode();
    }
    ~RestorePreviewContext() {
        context.SetTarget(target.Get()); context.SetDpi(x,y); context.SetTransform(transform);
        context.SetTextAntialiasMode(textAntialias);
    }
};

HRESULT readPreviewPixels(ID2D1DeviceContext& context,ID2D1Bitmap1& target,unsigned width,unsigned height,
    ImageDetailsPreviewPixels& result) {
    const auto properties=imageDetailsBitmapProperties(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW);
    ComPtr<ID2D1Bitmap1> readback;
    HUD_TRY(context.CreateBitmap(D2D1::SizeU(width,height),nullptr,0,&properties,&readback));
    HUD_TRY(readback->CopyFromBitmap(nullptr,&target,nullptr));
    ImageDetailsPreviewPixels output{width,height,std::vector<std::uint8_t>(std::size_t(width)*height*4)};
    D2D1_MAPPED_RECT mapped{};
    HUD_TRY(readback->Map(D2D1_MAP_OPTIONS_READ,&mapped));
    for (unsigned y=0;y<height;++y)
        std::memcpy(output.premultipliedBgra.data()+std::size_t(y)*width*4,mapped.bits+std::size_t(y)*mapped.pitch,width*4);
    HUD_TRY(readback->Unmap());
    result=std::move(output);
    return S_OK;
}
}

HRESULT RenderingSystem::renderImageDetailsPreview(const RenderItem& image,const RenderItem* shadow,double dpi,
    ImageDetailsPreviewPixels& result) try {
    if (!context_ || !image.image || !image.image->width || !image.image->height || !primaryImagePart(image.part) ||
        !std::isfinite(dpi) || dpi<=0 || (shadow && (!shadow->image || !shadowImagePart(shadow->part) ||
            shadow->id!=image.id || shadow->part!=image.part+imageShadowPart)))
        return E_INVALIDARG;
    RestorePreviewContext restore{*context_.Get()};

    const auto& g=image.geometry;
    const auto bounds=g.window;
    const auto scenePixels=imagePixelPlacement(image,dpi);
    if (!std::isfinite(scenePixels.scaleX) || !std::isfinite(scenePixels.scaleY) ||
        scenePixels.scaleX<=0 || scenePixels.scaleY<=0) return E_INVALIDARG;

    auto sourceItem=image;
    auto pixels=scenePixels;
    // Use the scene's density for ordinary sizes. Oversized rasters are
    // reduced together with their effect scale before painting the same pose.
    pixels.rasterX=scenePixels.rasterized?scenePixels.rasterX:(image.nineSlice.enabled?scenePixels.scaleX:1.0f);
    pixels.rasterY=scenePixels.rasterized?scenePixels.rasterY:(image.nineSlice.enabled?scenePixels.scaleY:1.0f);
    const auto outlineRadius=imageOutlineRadius(image,pixels.rasterX,pixels.rasterY);
    const auto maxSide=std::max(image.image->width*double(pixels.rasterX),image.image->height*double(pixels.rasterY));
    const auto reduction=std::min(1.0,(double(imageDetailsRasterLimit)-8)/(maxSide+2*outlineRadius));
    pixels.rasterX=float(pixels.rasterX*reduction); pixels.rasterY=float(pixels.rasterY*reduction);
    if (!(pixels.rasterX>0 && pixels.rasterY>0)) return E_INVALIDARG;
    pixels.rasterized=true;
    pixels.radius=static_cast<unsigned>(std::ceil(imageOutlineRadius(image,pixels.rasterX,pixels.rasterY)));
    pixels.padding=pixels.radius+2;
    pixels.presentationX=scenePixels.scaleX/pixels.rasterX; pixels.presentationY=scenePixels.scaleY/pixels.rasterY;
    sourceItem.shadowRasterScale*=reduction;

    OffscreenImageFrame primary;
    ImageFrame* imageRaster{};
    HUD_TRY(imageFrame(sourceItem,pixels.rasterX,pixels.rasterY,pixels.radius,imageRaster,&primary));
    const auto matrix=itemMatrix(imagePixelMatrix(image,pixels,bounds),g,bounds);
    const ImagePreviewPaint imagePaint{primary.bitmap.Get(),matrix,
        imageCropRect(image,pixels,imageRaster->width,imageRaster->height),image.opacity,image.filterMode};
    const auto nominal=previewPaintBounds(matrix,D2D1::RectF(float(pixels.padding),float(pixels.padding),
        float(pixels.padding)+image.image->width*pixels.rasterX,float(pixels.padding)+image.image->height*pixels.rasterY));
    const auto visible=previewPaintBounds(matrix,imagePaint.source);
    const auto centerX=(nominal.left+nominal.right)/2,centerY=(nominal.top+nominal.bottom)/2;
    const auto radiusX=std::max(centerX-std::min(nominal.left,visible.left),std::max(nominal.right,visible.right)-centerX);
    const auto radiusY=std::max(centerY-std::min(nominal.top,visible.top),std::max(nominal.bottom,visible.bottom)-centerY);
    constexpr unsigned width=384,height=224;
    constexpr float inset=10;
    if (!std::isfinite(radiusX) || !std::isfinite(radiusY) || radiusX<=0 || radiusY<=0) return E_INVALIDARG;
    const auto scale=std::min({4.0f,(width/2.0f-inset)/radiusX,(height/2.0f-inset)/radiusY});
    const auto fit=D2D1::Matrix3x2F::Scale(scale,scale)*
        D2D1::Matrix3x2F::Translation(width/2.0f-centerX*scale,height/2.0f-centerY*scale);

    // The shadow shares the image fit and can extend past the preview target.
    OffscreenImageFrame shadowFrameTarget;
    ImagePreviewPaint shadowPaint;
    if (shadow && shadow->opacity>0) {
        const auto placement=imagePixelPlacement(*shadow,dpi);
        ImageFrame* raster{};
        HUD_TRY(shadowFrame(*shadow,placement.rasterX,placement.rasterY,raster,&shadowFrameTarget));
        shadowPaint={shadowFrameTarget.bitmap.Get(),
            shadowItemMatrix(*shadow,placement,bounds,raster->scaleX,raster->scaleY,raster->left,raster->top),
            D2D1::RectF(0,0,float(raster->width),float(raster->height)),shadow->opacity,shadow->filterMode};
    }
    ComPtr<ID2D1Bitmap1> target;
    HUD_TRY(bakeOffscreenImageFrame(*context_.Get(),width,height,target,[&] {
        shadowPaint.draw(*context_.Get(),fit);
        imagePaint.draw(*context_.Get(),fit);
    }));

    return readPreviewPixels(*context_.Get(),*target.Get(),width,height,result);
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }

HRESULT RenderingSystem::renderSceneThumbnail(std::span<const RenderItem* const> items,double dpi,
    ImageDetailsPreviewPixels& result) try {
    if (!context_ || items.empty() || !std::isfinite(dpi) || dpi<=0) return E_INVALIDARG;
    auto bounds=items.front()->geometry.window;
    for (const auto* item:items) {
        const auto& box=item->geometry.window;
        bounds={std::min(bounds.left,box.left),std::min(bounds.top,box.top),
            std::max(bounds.right,box.right),std::max(bounds.bottom,box.bottom)};
    }
    const auto pixelWidth=double(bounds.right)-bounds.left,pixelHeight=double(bounds.bottom)-bounds.top;
    if (pixelWidth<=0 || pixelHeight<=0) return E_INVALIDARG;
    constexpr unsigned size=160,inset=5;
    const auto scale=std::min(1.0,double(size-inset*2)/std::max(pixelWidth,pixelHeight));
    const auto width=std::min(size,static_cast<unsigned>(std::ceil(pixelWidth*scale))+inset*2);
    const auto height=std::min(size,static_cast<unsigned>(std::ceil(pixelHeight*scale))+inset*2);
    const auto fit=D2D1::Matrix3x2F::Scale(float(scale),float(scale))*D2D1::Matrix3x2F::Translation(inset,inset);
    const auto factor=dpi/96.0;
    RestorePreviewContext restore{*context_.Get()};
    ComPtr<ID2D1Bitmap1> target;
    const auto properties=imageDetailsBitmapProperties(D2D1_BITMAP_OPTIONS_TARGET);
    HUD_TRY(context_->CreateBitmap(D2D1::SizeU(width,height),nullptr,0,&properties,&target));
    ComPtr<ID2D1SolidColorBrush> brush;
    HUD_TRY(context_->CreateSolidColorBrush(D2D1::ColorF(0,0,0,1),&brush));

    // Keep only a small batch of temporary image rasters. All layers share
    // the one final target, and only that target is read back.
    constexpr std::size_t batchSize=16;
    struct Paint {
        OffscreenImageFrame frame;
        ImagePreviewPaint image;
    };
    std::array<Paint,batchSize> batch;
    const auto color=[](std::uint32_t value,float opacity) {
        return D2D1::ColorF(float((value>>16)&255)/255,float((value>>8)&255)/255,float(value&255)/255,opacity);
    };
    for (std::size_t first=0;first<items.size();first+=batchSize) {
        const auto count=std::min(batchSize,items.size()-first);
        for (std::size_t index=0;index<count;++index) {
            auto& paint=batch[index];
            paint={};
            const auto& item=*items[first+index];
            if (!item.image || !item.image->width || !item.image->height) continue;
            auto pixels=imagePixelPlacement(item,dpi);
            const auto maxSide=std::max(item.image->width*double(pixels.scaleX),item.image->height*double(pixels.scaleY));
            if (!std::isfinite(maxSide) || pixels.scaleX<=0 || pixels.scaleY<=0) continue;
            const auto reduction=std::min(scale,160.0/maxSide);
            pixels.rasterized=true;
            pixels.rasterX=float(pixels.scaleX*reduction);
            pixels.rasterY=float(pixels.scaleY*reduction);
            if (!(pixels.rasterX>0 && pixels.rasterY>0)) continue;
            auto sourceItem=item;
            sourceItem.shadowRasterScale*=reduction;
            ImageFrame* raster{};
            if (shadowImagePart(item.part)) {
                if (FAILED(shadowFrame(sourceItem,pixels.rasterX,pixels.rasterY,raster,&paint.frame))) continue;
                paint.image={paint.frame.bitmap.Get(),shadowItemMatrix(item,pixels,bounds,
                    raster->scaleX,raster->scaleY,raster->left,raster->top),
                    D2D1::RectF(0,0,float(raster->width),float(raster->height)),item.opacity,item.filterMode};
                continue;
            }
            pixels.radius=static_cast<unsigned>(std::ceil(imageOutlineRadius(item,pixels.rasterX,pixels.rasterY)));
            pixels.padding=pixels.radius+2;
            pixels.presentationX=pixels.scaleX/pixels.rasterX;
            pixels.presentationY=pixels.scaleY/pixels.rasterY;
            if (FAILED(imageFrame(sourceItem,pixels.rasterX,pixels.rasterY,pixels.radius,raster,&paint.frame))) continue;
            paint.image={paint.frame.bitmap.Get(),itemMatrix(imagePixelMatrix(item,pixels,bounds),item.geometry,bounds),
                imageCropRect(item,pixels,raster->width,raster->height),item.opacity,item.filterMode};
        }
        context_->SetTarget(target.Get());
        context_->SetDpi(96,96);
        context_->BeginDraw();
        if (!first) context_->Clear(D2D1::ColorF(0,0,0,0));
        for (std::size_t index=0;index<count;++index) {
            const auto& item=*items[first+index];
            if (item.image) { batch[index].image.draw(*context_.Get(),fit); continue; }
            const auto& g=item.geometry;
            const auto x=float(g.window.left-bounds.left+g.left*factor);
            const auto y=float(g.window.top-bounds.top+g.top*factor);
            const auto w=float((g.right-g.left)*factor),h=float((g.bottom-g.top)*factor);
            if (w<=0 || h<=0) continue;
            if (item.text && item.text->layout && item.text->width>0) {
                const auto textScale=float(w/item.text->width);
                const auto matrix=itemMatrix({textScale,0,0,textScale,x,y},g,bounds);
                context_->SetTransform(D2D1::Matrix3x2F(matrix._11,matrix._12,matrix._21,matrix._22,matrix._31,matrix._32)*fit);
                brush->SetColor(color(item.text->value.color,item.opacity));
                context_->SetTextAntialiasMode(item.text->value.smooth?D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE:D2D1_TEXT_ANTIALIAS_MODE_ALIASED);
                const auto options=item.text->value.sizeMode==TextSizeMode::Fixed?
                    D2D1_DRAW_TEXT_OPTIONS(D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT|D2D1_DRAW_TEXT_OPTIONS_CLIP):
                    D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT;
                context_->DrawTextLayout(D2D1::Point2F(),item.text->layout.Get(),brush.Get(),options);
            } else if (item.rectMask && item.outline) {
                const auto matrix=itemMatrix({1,0,0,1,x,y},g,bounds);
                context_->SetTransform(D2D1::Matrix3x2F(matrix._11,matrix._12,matrix._21,matrix._22,matrix._31,matrix._32)*fit);
                const auto radius=float(relativeOutlineWidth(item.outline->width,w,h));
                if (radius>0) {
                    brush->SetColor(color(item.outline->color,item.opacity));
                    context_->DrawRectangle(D2D1::RectF(-radius/2,-radius/2,w+radius/2,h+radius/2),brush.Get(),radius);
                }
            }
        }
        const auto drawn=context_->EndDraw();
        context_->SetTarget(nullptr);
        HUD_TRY(drawn);
    }
    HUD_TRY(readPreviewPixels(*context_.Get(),*target.Get(),width,height,result));
    for (std::size_t index=3;index<result.premultipliedBgra.size();index+=4)
        if (result.premultipliedBgra[index]) return S_OK;
    result={};
    return S_FALSE;
} catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
