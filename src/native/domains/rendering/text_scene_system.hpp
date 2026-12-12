#pragma once
#include "text_system.hpp"
#include "text_runtime.hpp"
#include "renderer.hpp"
#include "core/bounds.hpp"
#include <cmath>
#include <memory>
#include <new>
#include <optional>

namespace hud {
// Prepare before accepting an edit or installing a scene. Runtime text state
// never enters the saved component and is not rebuilt in the frame loop.
inline HRESULT TextSystem::prepareObjectText(SceneObject& object,std::wstring& error,bool recoverMissing,bool resizePivot) {
    error.clear();
    if (!object.basic.text) {
        object.preparedText.reset(); object.textWidth=1; object.textHeight=24; return S_OK;
    }
    const auto applySize=[&](const PreparedText& prepared) {
        const bool automatic=object.basic.text->sizeMode==TextSizeMode::Automatic;
        const auto width=automatic?wholeAutomaticObjectSize(prepared.width):wholeObjectSize(prepared.width);
        const auto height=automatic?wholeAutomaticObjectSize(prepared.height):wholeObjectSize(prepared.height);
        if (resizePivot && automatic &&
            !adjustCentreForResize(object.object,object.object.width,object.object.height,width,height)) {
            error=L"텍스트 크기에 맞춰 기준점을 적용할 수 없습니다."; return E_INVALIDARG;
        }
        object.textWidth=prepared.width; object.textHeight=prepared.height;
        setObjectSize(object,width,height,false);
        normalizeObjectTransform(object.object);
        return S_OK;
    };
    if (object.preparedText && object.preparedText->value==*object.basic.text)
        return applySize(*object.preparedText);
    if (object.preparedText && object.basic.text->valid()) {
        const auto& previous=object.preparedText->value;
        const auto& next=*object.basic.text;
        const bool sameLayout=previous.content==next.content && previous.font==next.font &&
            previous.fontSize==next.fontSize && previous.weight==next.weight && previous.italic==next.italic &&
            previous.underline==next.underline && previous.strikeout==next.strikeout &&
            previous.characterSpacing==next.characterSpacing && previous.lineSpacing==next.lineSpacing &&
            previous.sizeMode==next.sizeMode && previous.width==next.width && previous.height==next.height &&
            previous.wrap==next.wrap && previous.horizontal==next.horizontal && previous.vertical==next.vertical &&
            previous.overflow==next.overflow;
        if (sameLayout) {
            try {
                auto prepared=std::make_shared<PreparedText>(*object.preparedText);
                prepared->value=next;
                if (const auto code=applySize(*prepared);FAILED(code)) return code;
                object.preparedText=std::move(prepared);return S_OK;
            } catch (const std::bad_alloc&) { error=L"텍스트를 준비할 메모리가 부족합니다."; return E_OUTOFMEMORY; }
        }
    }
    std::shared_ptr<const PreparedText> prepared;
    auto code=prepareText(*object.basic.text,prepared,error,object.preparedText.get());
    if (FAILED(code) && recoverMissing && object.basic.text->valid() && !object.basic.text->font.path.empty() &&
        code!=E_OUTOFMEMORY && code!=HRESULT_FROM_WIN32(ERROR_CANCELLED) &&
        !verifyTextFont(object.basic.text->font.path,object.basic.text->font.hash)) {
        auto fallback=*object.basic.text; fallback.font=TextFont{};
        std::shared_ptr<const PreparedText> replacement;
        std::wstring fallbackError;
        code=prepareText(fallback,replacement,fallbackError);
        if (SUCCEEDED(code)) {
            try {
                auto recovered=std::make_shared<PreparedText>(*replacement);
                recovered->value=*object.basic.text; // Preserve the exact saved reference for repair.
                recovered->warning=L"폰트 리소스를 읽을 수 없어 Segoe UI로 표시합니다. 원래 폰트 설정은 유지됩니다.";
                prepared=std::move(recovered); error.clear();
            } catch (const std::bad_alloc&) { error=L"텍스트를 준비할 메모리가 부족합니다."; return E_OUTOFMEMORY; }
        } else error=std::move(fallbackError);
    }
    if (FAILED(code)) return code;
    if (const auto applied=applySize(*prepared);FAILED(applied)) return applied;
    object.preparedText=std::move(prepared);return S_OK;
}

// Numeric bounds are Y-up around the logical text box centre. Mirror the
// renderer's pixel rounding so large blur/spread radii cannot be clipped by
// a presentation window even when the local text origin is fractional.
inline std::optional<BoundsRect> TextSystem::textPaintBounds(const SceneObject& object,double rasterScale,bool includeShadow) {
    if (!object.basic.text || !object.componentEnabled(ComponentType::Text) ||
        !object.preparedText || !std::isfinite(rasterScale) || rasterScale<=0) return {};
    const auto& prepared=*object.preparedText;
    const auto& text=prepared.value;
    const auto width=prepared.width,height=prepared.height;
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) return {};
    const bool fixed=text.sizeMode==TextSizeMode::Fixed;
    const auto left=fixed?0:prepared.overhangLeft,top=fixed?0:prepared.overhangTop;
    const auto right=fixed?0:prepared.overhangRight,bottom=fixed?0:prepared.overhangBottom;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom) ||
        left<0 || top<0 || right<0 || bottom<0) return {};
    const BoundsRect base{std::floor(-left*rasterScale)-1,std::floor(-top*rasterScale)-1,
        std::ceil((width+right)*rasterScale)+1,std::ceil((height+bottom)*rasterScale)+1};
    const auto outline=text.outline.enabled && text.outline.opacity>0?std::ceil(text.outline.width*rasterScale):0;
    BoundsRect pixels{base.left-outline,base.top-outline,base.right+outline,base.bottom+outline};
    if (includeShadow && text.shadow.enabled && text.shadow.opacity>0) {
        const auto angle=text.shadow.angleRadians();
        const auto dx=text.shadow.distance*std::cos(angle)*rasterScale;
        const auto dy=text.shadow.distance*std::sin(angle)*rasterScale;
        const auto expansion=outline+std::ceil(text.shadow.spread*rasterScale)+std::ceil(text.shadow.blur*rasterScale);
        pixels.left=std::min(pixels.left,std::floor(base.left-expansion+dx));
        pixels.top=std::min(pixels.top,std::floor(base.top-expansion+dy));
        pixels.right=std::max(pixels.right,std::ceil(base.right+expansion+dx));
        pixels.bottom=std::max(pixels.bottom,std::ceil(base.bottom+expansion+dy));
    }
    const BoundsRect result{pixels.left/rasterScale-width/2,height/2-pixels.bottom/rasterScale,
        pixels.right/rasterScale-width/2,height/2-pixels.top/rasterScale};
    if (!std::isfinite(result.left) || !std::isfinite(result.top) || !std::isfinite(result.right) ||
        !std::isfinite(result.bottom) || result.width()<=0 || result.height()<=0) return {};
    return result;
}

inline std::optional<Geometry> TextSystem::textVisualGeometry(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,double baseScale) {
    if (!validTransform(displayWorld)) return {};
    if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) &&
        object.basic.rectangle->fillViewport) return objectGeometry(object,displayWorld,screen);
    const auto viewport=screen.forMonitor(displayWorld.monitorId);
    const auto rasterScale=(baseScale>0?baseScale:displayWorld.scale)*viewport.layoutFactor();
    const auto bounds=textPaintBounds(object,rasterScale); if (!bounds) return {};
    const auto factor=displayWorld.scale*viewport.layoutFactor();
    const auto centre=viewport.toPixels({displayWorld.x,displayWorld.y});
    return rotatedPixelGeometry(centre.x+bounds->left*factor,centre.y-bounds->bottom*factor,
        centre.x+bounds->right*factor,centre.y-bounds->top*factor,viewport,displayWorld.rotation,centre);
}

inline std::optional<RenderItem> TextSystem::textRenderItem(const SceneObject& object,const Object& displayWorld,
    const Screen& screen,float opacity,double baseScale) {
    if (!object.basic.text || !object.componentEnabled(ComponentType::Text) ||
        !object.preparedText || !std::isfinite(opacity) || opacity<=0) return {};
    if (!textHasVisiblePaint(*object.basic.text)) return {};
    if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) && object.basic.rectangle->fillViewport) {
        const auto placement=objectGeometry(object,displayWorld,screen);if (!placement) return {};
        RenderItem result{object.id,{},*placement};result.loadOrder=displayWorld.loadOrder;result.sortingLayer=displayWorld.sortingLayer;
        result.part=8;result.opacity=opacity;result.text=object.preparedText;
        const auto viewport=screen.forMonitor(displayWorld.monitorId);
        result.textRasterScale=std::max(viewport.pixels.width()/object.preparedText->width,viewport.pixels.height()/object.preparedText->height);
        return result;
    }
    const auto visual=textVisualGeometry(object,displayWorld,screen,baseScale); if (!visual) return {};
    const auto viewport=screen.forMonitor(displayWorld.monitorId);
    const auto factor=displayWorld.scale*viewport.layoutFactor();
    const auto centre=viewport.toPixels({displayWorld.x,displayWorld.y});
    const auto halfWidth=object.preparedText->width*factor/2;
    const auto halfHeight=object.preparedText->height*factor/2;
    const auto unit=viewport.renderFactor();
    // Destination remains the logical box; the window may include an offscreen
    // box's visible shadow and is never used to resize or recenter its glyphs.
    Geometry placement{visual->window,
        (centre.x-halfWidth-visual->window.left)/unit,(centre.y-halfHeight-visual->window.top)/unit,
        (centre.x+halfWidth-visual->window.left)/unit,(centre.y+halfHeight-visual->window.top)/unit};
    placement.rotation=visual->rotation;placement.pivotPixels=visual->pivotPixels;
    RenderItem result{object.id,{},placement};
    result.loadOrder=displayWorld.loadOrder; result.sortingLayer=displayWorld.sortingLayer;
    result.part=8; result.opacity=opacity; result.text=object.preparedText; // Parts 6/7 belong to snap guides of this same object ID.
    result.textRasterScale=(baseScale>0?baseScale:displayWorld.scale)*viewport.layoutFactor();
    return result;
}
}
