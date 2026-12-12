#pragma once
#include "detail_scene_paint.hpp"
#include "detail_scene_state.hpp"
#include "native/domains/editor/edit_mode_source.hpp"
#include "hover_call_runtime.hpp"

namespace hud {
template<class AuthoredTargets>
PresentedHoverItem resolveItemTooltipForScene(PresentedHoverItem displayed,const detail_scene::Registry& details,
    const ObjectGraph& graph,std::optional<ObjectId> activeDetail,AuthoredTargets&& authoredTargets) {
    if (!displayed.tooltip) return displayed;
    const auto sceneOf=[&](ObjectId id) { return detail_scene::contentAncestor(details,graph,id); };
    const auto scene=sceneOf(displayed.anchor);
    if (scene!=activeDetail) {
        displayed.tooltip.reset();
        return displayed;
    }
    auto& tooltip=*displayed.tooltip;
    const auto targetsExist=[&] {
        return tooltip.displayObjectId && tooltip.textObjectId &&
            graph.contains(tooltip.displayObjectId) && graph.contains(tooltip.textObjectId);
    };
    const auto targetsInScene=[&] {
        return sceneOf(tooltip.displayObjectId)==scene && sceneOf(tooltip.textObjectId)==scene;
    };
    if (!targetsExist()) {
        displayed.tooltip.reset();
        return displayed;
    }
    if (targetsInScene()) return displayed;
    if (const auto authored=authoredTargets(displayed.anchor,displayed.item)) {
        tooltip.displayObjectId=authored->display;
        tooltip.textObjectId=authored->text;
    }
    if (!targetsExist() || !targetsInScene()) displayed.tooltip.reset();
    return displayed;
}

struct ItemTooltipPaintScope {
    std::size_t first{},end{};
    const Object* anchor{}; // Empty while the already-prepared overlay is suppressed.
    bool detail{};
    ObjectId captionId{};

    bool contains(std::size_t position) const noexcept { return position>=first && position<end; }
    DetailPaintTier tier(bool caption) const noexcept { return itemTooltipPaintTier(detail,caption); }
    bool admits(const HoverCallBinding* binding) const noexcept {
        return anchor && (!binding || !binding->tooltipItem || !binding->itemText || binding->receiver==captionId);
    }
};
}
