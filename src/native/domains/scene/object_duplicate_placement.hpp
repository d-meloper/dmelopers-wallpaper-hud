#pragma once

#include "core/object.hpp"

namespace hud {

inline void offsetDuplicateRoot(Object& pose,const Object* parent) {
    // Scene Y grows upward. Convert the screen direction to the parent's local axes.
    constexpr Point offset{16,-16};
    const auto local=parent?unrotateScenePoint(offset,parent->rotation):offset;
    const auto scale=parent?parent->scale:1.0;
    pose.x+=local.x/scale;
    pose.y+=local.y/scale;
}

}
