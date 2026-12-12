#pragma once

#include "scene_object.hpp"

namespace hud::detail_scene {

inline bool automaticEntranceAllowed() noexcept {
    BOOL enabled=FALSE;
    return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0) && enabled;
}

// Spread starts across early, middle and late windows. Saved IDs keep the
// chosen timing reproducible on reopen.
inline TransitionProfile automaticEntranceProfile(ObjectId scene,ObjectId unit,bool first) noexcept {
    const auto mix=[](std::uint64_t value) noexcept {
        value+=0x9e3779b97f4a7c15ull;
        value=(value^(value>>30))*0xbf58476d1ce4e5b9ull;
        value=(value^(value>>27))*0x94d049bb133111ebull;
        return value^(value>>31);
    };
    const auto seed=mix(scene)^unit;
    const auto delay=mix(seed);
    const auto roll=delay%100;
    const auto offset=delay>>16;
    const auto delayWeight=roll<30?30+offset%101:
        roll<65?145+offset%131:290+offset%161;
    constexpr double maxDelayMs=250.0;
    constexpr double maxDelayWeight=450.0;
    const auto delayMs=delayWeight*(maxDelayMs/maxDelayWeight);
    const auto duration=mix(seed^0xd1b54a32d192ed03ull);
    const auto durationMs=210+(duration%91+(duration>>32)%91)/2.0;
    return {Ease::Out,first?0.0:delayMs,durationMs};
}

inline bool blocksAutomaticEntrance(const SceneObject& object) noexcept {
    if (object.basic.rectangle && object.componentEnabled(ComponentType::Rectangle) &&
        object.basic.rectangle->fillViewport) return true;
    const auto& animation=object.basic.animation;
    return animation && (!object.componentEnabled(ComponentType::Animation) ||
        animation->clip(AnimationTrigger::Show) || animation->show.animated());
}

}
