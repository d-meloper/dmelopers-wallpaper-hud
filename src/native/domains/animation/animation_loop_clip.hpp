#pragma once
#include "animation_system.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace hud {
// Immutable mathematical pieces, expressed in seconds. Coefficients are in
// constant/linear/quadratic/cubic order and use time local to the piece.
// There are no sampled frames, mutable playback clocks, or native resources here.
struct AnimationLoopCurveSegment {
    double begin{};
    std::array<double,4> coefficients{};
    bool operator==(const AnimationLoopCurveSegment&) const = default;
};

struct AnimationLoopClip {
    static constexpr unsigned compilerVersion=1;
    static constexpr std::size_t maxSegments=8;
    AnimationEffect effect;
    AnimationRepeat repeat{AnimationRepeat::Restart};
    double periodMs{},cycleMs{};
    std::vector<AnimationLoopCurveSegment> segments;

    double sample(double phaseMs) const noexcept {
        if (!std::isfinite(phaseMs) || !std::isfinite(cycleMs) || cycleMs<=0) return 1;
        auto time=std::fmod(phaseMs,cycleMs);
        if (time<0) time+=cycleMs;
        if (repeat==AnimationRepeat::Alternate && time>periodMs) time=cycleMs-time;
        const auto& style=effect.transition;
        const auto progress=time<style.delayMs?0.0:
            AnimationSystem::progress(time-style.delayMs,style.durationMs);
        return std::clamp(AnimationSystem::interpolate(effect.from,effect.to,
            AnimationSystem::eased(style.ease,progress)),0.0,1.0);
    }
};

// A short per-binding rotation of the mathematical cycle. It is consumed when
// building one native animation and then released; phase never enters a cache.
struct AnimationLoopPlayback {
    double cycleSeconds{};
    std::vector<AnimationLoopCurveSegment> segments;
};

namespace animation_loop_clip_detail {
using Coefficients=std::array<double,4>;
inline bool nativeCoefficients(const Coefficients& coefficients) noexcept {
    for (const auto value:coefficients) {
        if (!std::isfinite(value) || std::abs(value)>(std::numeric_limits<float>::max)()) return false;
        // A native float which erases a nonzero coefficient changes the curve.
        if (value!=0 && static_cast<float>(value)==0) return false;
    }
    return true;
}
inline Coefficients shifted(const Coefficients& c,double offset) noexcept {
    return {((c[3]*offset+c[2])*offset+c[1])*offset+c[0],
        (3*c[3]*offset+2*c[2])*offset+c[1],c[2]+3*c[3]*offset,c[3]};
}
inline bool append(std::vector<AnimationLoopCurveSegment>& pieces,double begin,Coefficients coefficients) {
    if (!std::isfinite(begin) || begin<0 || !nativeCoefficients(coefficients) ||
        pieces.size()>=AnimationLoopClip::maxSegments || (!pieces.empty() && begin<=pieces.back().begin)) return false;
    pieces.push_back({begin,coefficients});return true;
}
inline bool validPieces(std::span<const AnimationLoopCurveSegment> pieces,double cycleSeconds) noexcept {
    if (!std::isfinite(cycleSeconds) || cycleSeconds<=0 || pieces.empty() ||
        pieces.size()>AnimationLoopClip::maxSegments || pieces.front().begin!=0) return false;
    double previous=-1;
    for (const auto& piece:pieces) {
        if (!std::isfinite(piece.begin) || piece.begin<=previous || piece.begin>=cycleSeconds ||
            !nativeCoefficients(piece.coefficients)) return false;
        previous=piece.begin;
    }
    return true;
}
}

// Only a single varying opacity channel is admitted. Other enabled channels,
// Back easing/clamping, constants, or unrepresentable native coefficients stay
// on the existing CPU backend. Display/FPS/scene eligibility belongs to the
// Presentation owner and must also succeed before a native binding is published.
inline std::shared_ptr<const AnimationLoopClip> prepareOpacityLoopClip(const AnimationClip& clip) {
    using namespace animation_loop_clip_detail;
    if (!clip.valid() || !clip.enabled) return {};
    const AnimationEffect* opacity{};
    for (const auto& effect:clip.effects) if (effect.enabled) {
        if (effect.kind!=AnimationEffectKind::Opacity || opacity) return {};
        opacity=&effect;
    }
    if (!opacity || opacity->from==opacity->to || !opacity->transition.animated() ||
        opacity->transition.durationMs<=0) return {};
    const auto& style=opacity->transition;
    if (style.ease==Ease::InBack || style.ease==Ease::OutBack) return {};
    const auto period=style.delayMs+style.durationMs;
    const auto cycle=clip.repeat==AnimationRepeat::Alternate?period*2:period;
    if (!std::isfinite(period) || period<=0 || !std::isfinite(cycle) || cycle<=0) return {};
    const auto delay=style.delayMs/1000.0,duration=style.durationMs/1000.0;
    const auto periodSeconds=period/1000.0,cycleSeconds=cycle/1000.0;
    if (!(duration>0 && periodSeconds>delay) || !std::isfinite(cycleSeconds) || cycleSeconds<=0) return {};
    auto result=std::make_shared<AnimationLoopClip>();
    result->effect=*opacity;result->repeat=clip.repeat;result->periodMs=period;result->cycleMs=cycle;
    auto& pieces=result->segments;pieces.reserve(AnimationLoopClip::maxSegments);
    if (delay>0 && !append(pieces,0,{opacity->from,0,0,0})) return {};
    const auto change=opacity->to-opacity->from;
    const auto inverse=1/duration,inverse2=inverse*inverse,inverse3=inverse2*inverse;
    Coefficients first{opacity->from,0,0,0};
    switch (style.ease) {
    case Ease::Linear:first[1]=change*inverse;break;
    case Ease::In:first[3]=change*inverse3;break;
    case Ease::Out:first[1]=3*change*inverse;first[2]=-3*change*inverse2;first[3]=change*inverse3;break;
    case Ease::InOut:first[3]=4*change*inverse3;break;
    case Ease::Smoothstep:first[2]=3*change*inverse2;first[3]=-2*change*inverse3;break;
    default:return {};
    }
    if (!append(pieces,delay,first)) return {};
    if (style.ease==Ease::InOut && !append(pieces,delay+duration/2,
        {opacity->from+change/2,3*change*inverse,-6*change*inverse2,4*change*inverse3})) return {};
    if (clip.repeat==AnimationRepeat::Alternate) {
        const auto forward=pieces.size();
        for (auto at=forward;at>0;--at) {
            const auto& original=pieces[at-1];
            const auto end=at==forward?periodSeconds:pieces[at].begin;
            const auto length=end-original.begin;
            auto reverse=shifted(original.coefficients,length);
            reverse[1]=-reverse[1];reverse[3]=-reverse[3];
            if (!append(pieces,cycleSeconds-end,reverse)) return {};
        }
    }
    if (!validPieces(pieces,cycleSeconds)) return {};
    return result;
}

inline std::optional<AnimationLoopPlayback> prepareOpacityLoopPlayback(const AnimationLoopClip& clip,double phaseMs) {
    using namespace animation_loop_clip_detail;
    const auto cycle=clip.cycleMs/1000.0;
    if (!std::isfinite(phaseMs) || !validPieces(clip.segments,cycle)) return {};
    auto phase=std::fmod(phaseMs,clip.cycleMs)/1000.0;
    if (phase<0) phase+=cycle;
    AnimationLoopPlayback result;result.cycleSeconds=cycle;
    result.segments.reserve(AnimationLoopClip::maxSegments);
    const auto range=[&](double begin,double end,double origin) {
        for (std::size_t i=0;i<clip.segments.size();++i) {
            const auto& source=clip.segments[i];
            const auto next=i+1<clip.segments.size()?clip.segments[i+1].begin:cycle;
            const auto from=std::max(begin,source.begin),to=std::min(end,next);
            if (to<=from) continue;
            if (!append(result.segments,origin+(from-begin),shifted(source.coefficients,from-source.begin))) return false;
        }
        return true;
    };
    if (!range(phase,cycle,0) || (phase>0 && !range(0,phase,cycle-phase)) ||
        !validPieces(result.segments,cycle)) return {};
    return result;
}
}
