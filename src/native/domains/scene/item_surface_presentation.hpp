#pragma once
#include "core/transforms.hpp"

namespace hud {
inline void usePaintOrder(Object& pose,const Object& order) {
    pose.position=order.position;
    pose.behindDesktopIcons=order.behindDesktopIcons;
    pose.sortingLayer=order.sortingLayer;
    pose.loadOrder=order.loadOrder;
}

// Carry the source Item's own presentation animation to a linked Slot without
// carrying the source Slot's animation a second time.
inline Object linkedItemSurfaceDisplay(const Object& destinationSlotDisplay,
    const Object& sourceSlotDisplay,const Object& sourceItemDisplay,double surfaceScale) {
    auto display=composeTransform(destinationSlotDisplay,
        relativeTransform(sourceItemDisplay,sourceSlotDisplay));
    display.scale*=surfaceScale;
    usePaintOrder(display,destinationSlotDisplay);
    return display;
}
}
