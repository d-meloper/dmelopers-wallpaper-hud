#pragma once
#include "object.hpp"

namespace hud {
enum class PointerTarget { Any, LeftClick, RightClick, Drag, Hover, Count };

inline bool objectAcceptsPointer(const Object& object,PointerTarget purpose) {
    const bool any=object.leftClickAllowed || object.rightClickAllowed;
    switch (purpose) {
    case PointerTarget::LeftClick:return object.leftClickAllowed;
    case PointerTarget::RightClick:return object.rightClickAllowed;
    case PointerTarget::Drag:return object.leftClickAllowed && object.dragAllowed;
    case PointerTarget::Hover:return any && object.hoverEnabled;
    case PointerTarget::Any:return any;
    case PointerTarget::Count:return false;
    }
    return false;
}

inline void initializeObjectGroupInput(Object& object) {
    object.leftClickAllowed=false;
    object.dragAllowed=false;
    object.rightClickAllowed=false;
}
}
