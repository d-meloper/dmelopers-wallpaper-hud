#pragma once

namespace hud {
// Runtime compositor rank within each surface. Tooltip parts share a scene
// overlay, with the caption in front of the shell and canvas handles above it.
enum class DetailPaintTier {
    Scene, SceneTooltip, SceneTooltipCaption, Backdrop, Content,
    ContentTooltip, ContentTooltipCaption, Overlay
};

constexpr DetailPaintTier itemTooltipPaintTier(bool detail,bool caption) noexcept {
    if (detail) return caption?DetailPaintTier::ContentTooltipCaption:DetailPaintTier::ContentTooltip;
    return caption?DetailPaintTier::SceneTooltipCaption:DetailPaintTier::SceneTooltip;
}
}
