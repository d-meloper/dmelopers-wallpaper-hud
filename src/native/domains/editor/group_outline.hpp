#pragma once
#include "native/domains/rendering/renderer.hpp"
#include "native/domains/scene/slot_group_scene.hpp"
#include "native/domains/scene/object_group_geometry.hpp"
#include "native/domains/rendering/rect_outline_raster.hpp"

namespace hud {
// Group and Rectangle/Text feedback outlines share one renderer-only source.
// The renderer owns preparation, the single final raster and native resources.
inline std::vector<RenderItem> rectangularMaskOutlineItems(const SceneObject& object,
    const Object& world,const Screen& screen,const OutlineStyle& style,
    const BoundsRect& bounds,std::optional<double> stablePixelsPerLocalUnit={}) {
    if (!world.active || !style.valid()) return {};
    const auto viewport=screen.forMonitor(world.monitorId);
    const auto displayScale=world.scale*viewport.layoutFactor();
    const auto stableScale=stablePixelsPerLocalUnit.value_or(displayScale);
    const auto unit=viewport.renderFactor();
    const auto origin=viewport.toPixels({world.x,world.y});
    if (!std::isfinite(displayScale) || displayScale<=0 || !std::isfinite(stableScale) ||
        stableScale<=0 || !std::isfinite(unit) || unit<=0 ||
        !std::isfinite(bounds.left) || !std::isfinite(bounds.top) ||
        !std::isfinite(bounds.right) || !std::isfinite(bounds.bottom) ||
        bounds.right<=bounds.left || bounds.bottom<=bounds.top) return {};
    const auto dilation=relativeOutlineDilation(style.width,
        (bounds.right-bounds.left)*stableScale,(bounds.bottom-bounds.top)*stableScale);
    if (!dilation) return {};
    const auto ratio=displayScale/stableScale;
    // Include source-cell phase and the LINEAR footprint in the admission.
    // Scale this margin with the presentation, just like the prepared border.
    const auto padding=(std::ceil(dilation->radiusExact)+rectOutlineGuard)*ratio;
    const auto left=origin.x+bounds.left*displayScale;
    const auto top=origin.y-bounds.bottom*displayScale;
    const auto right=origin.x+bounds.right*displayScale;
    const auto bottom=origin.y-bounds.top*displayScale;
    if (!std::isfinite(ratio) || ratio<=0 || !std::isfinite(padding) ||
        !std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
        !std::isfinite(bottom) || right<=left || bottom<=top) return {};
    // A body outside the viewport may still have visible outside ink. Use the
    // expanded, rotated box only for the visible HWND, retaining body geometry
    // and the original pivot for the common raster-to-presentation mapping.
    auto placement=rotatedPixelGeometry(left-padding,top-padding,right+padding,
        bottom+padding,viewport,world.rotation,origin);
    if (!placement) return {};
    placement->left=(left-placement->window.left)/unit;
    placement->top=(top-placement->window.top)/unit;
    placement->right=(right-placement->window.left)/unit;
    placement->bottom=(bottom-placement->window.top)/unit;
    RenderItem item;
    item.id=object.id;item.geometry=*placement;item.loadOrder=object.object.loadOrder;
    item.outline=style;item.part=1;item.sortingLayer=world.sortingLayer;
    item.filterMode=ImageFilterMode::Smooth;
    item.rectMask=RectMaskDescriptor{bounds,stableScale};
    std::vector<RenderItem> result;result.push_back(std::move(item));return result;
}
inline std::vector<RenderItem> rectangularOutlineItems(const SceneObject& object,const Object& world,
    const Screen& screen,const OutlineStyle& style,const BoundsRect& bounds,
    std::optional<double> stablePixelsPerLocalUnit={}) {
    return rectangularMaskOutlineItems(object,world,screen,style,bounds,stablePixelsPerLocalUnit);
}
inline std::vector<RenderItem> slotGroupOutlineItems(const SceneObject& object,const Object& world,
    const Screen& screen,const OutlineStyle& style,std::optional<bool> enabled={},
    std::optional<double> stablePixelsPerLocalUnit={}) {
    const auto group=object.slotGroup();
    const bool outlineEnabled=enabled.value_or(object.basic.outline && object.basic.outline->enabled &&
        object.componentEnabled(ComponentType::Outline));
    if (!group || !object.componentEnabled(ComponentType::ObjectGroup) ||
        !group->templateId || group->cells.empty() || !outlineEnabled) return {};
    const auto bounds=objectGroupCellBounds(*group);
    return bounds?rectangularOutlineItems(object,world,screen,style,*bounds,stablePixelsPerLocalUnit):std::vector<RenderItem>{};
}
}
