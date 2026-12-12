#pragma once
#include "native/domains/scene/scene_object.hpp"
#include <algorithm>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace hud {
struct AnimationPreset {
    std::string_view id;
    std::wstring_view name;
    AnimationTrigger trigger;
    AnimationClip clip;
};
inline const wchar_t* animationTriggerName(AnimationTrigger trigger) {
    switch (trigger) {
    case AnimationTrigger::Show:return L"켜짐";
    case AnimationTrigger::HoverEnter:return L"호버 진입";
    case AnimationTrigger::HoverLeave:return L"호버 이탈";
    case AnimationTrigger::PointerDown:return L"Down · 누르기";
    case AnimationTrigger::PointerUp:return L"Up · 놓기";
    case AnimationTrigger::Idle:return L"상시 반복";
    case AnimationTrigger::Release:return L"표시 종료";
    default:return L"";
    }
}
inline const wchar_t* animationEffectName(AnimationEffectKind kind) {
    switch (kind) {
    case AnimationEffectKind::Scale:return L"배율";
    case AnimationEffectKind::Move:return L"이동";
    case AnimationEffectKind::Rotate:return L"회전";
    case AnimationEffectKind::Opacity:return L"투명도";
    default:return L"";
    }
}
// Presets are copied templates. Runtime playback never depends on a preset ID.
inline const std::vector<AnimationPreset>& animationPresets() {
    static const auto presets=[] {
        const auto effect=[](AnimationEffectKind kind,double from,double to,double duration,Ease ease,
            double fromY=0,double toY=0) {
            return AnimationEffect{kind,true,from,to,fromY,toY,{ease,0,duration}};
        };
        const auto clip=[](std::initializer_list<AnimationEffect> effects,AnimationRepeat repeat=AnimationRepeat::Alternate) {
            AnimationClip value;value.repeat=repeat;value.effects=effects;return value;
        };
        using K=AnimationEffectKind;using T=AnimationTrigger;
        return std::vector<AnimationPreset>{
            {"fade-in",L"페이드 인",T::Show,clip({effect(K::Opacity,0,1,180,Ease::Out)})},
            {"pop-in",L"팝 인",T::Show,clip({effect(K::Scale,.85,1,200,Ease::OutBack),effect(K::Opacity,0,1,180,Ease::Out)})},
            {"slide-in",L"슬라이드 인",T::Show,clip({effect(K::Move,0,0,200,Ease::Out,12,0),effect(K::Opacity,0,1,200,Ease::Out)})},
            {"fade-out",L"페이드 아웃",T::Release,clip({effect(K::Opacity,1,0,160,Ease::In)})},
            {"shrink-out",L"축소 퇴장",T::Release,clip({effect(K::Scale,1,.85,160,Ease::In),effect(K::Opacity,1,0,160,Ease::In)})},
            {"hover-zoom",L"호버 확대",T::HoverEnter,clip({effect(K::Scale,1,1.12,180,Ease::Out)})},
            {"hover-lift",L"살짝 띄우기",T::HoverEnter,clip({effect(K::Scale,1,1.05,180,Ease::Out),effect(K::Move,0,0,180,Ease::Out,0,-4)})},
            {"hover-restore",L"원위치",T::HoverLeave,clip({effect(K::Scale,1,1,180,Ease::Out),effect(K::Move,0,0,180,Ease::Out),effect(K::Rotate,0,0,180,Ease::Out),effect(K::Opacity,1,1,180,Ease::Out)})},
            {"press",L"누르기",T::PointerDown,clip({effect(K::Scale,1,.94,90,Ease::Out)})},
            {"release",L"놓기",T::PointerUp,clip({effect(K::Scale,.94,1,140,Ease::OutBack)})},
            {"breathe",L"숨쉬기",T::Idle,clip({effect(K::Scale,1,1.04,1200,Ease::InOut)})},
            {"float",L"둥실",T::Idle,clip({effect(K::Move,0,0,1400,Ease::InOut,0,-4)})},
            {"spin",L"회전",T::Idle,clip({effect(K::Rotate,0,360,4000,Ease::Linear)},AnimationRepeat::Restart)}
        };
    }();
    return presets;
}
inline const AnimationPreset* findAnimationPreset(AnimationTrigger trigger,std::string_view id) {
    const auto& presets=animationPresets();
    const auto found=std::find_if(presets.begin(),presets.end(),[&](const auto& preset) {
        return preset.trigger==trigger && preset.id==id;
    });
    return found==presets.end()?nullptr:&*found;
}
inline AnimationClip animationDisabledClip() { AnimationClip clip;clip.enabled=false;return clip; }
}
