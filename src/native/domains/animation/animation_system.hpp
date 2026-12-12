#pragma once

#include "native/domains/scene/scene_object.hpp"
#include <algorithm>
#include <chrono>

namespace hud {

// Shared animation math. Callers own their clocks, transition state, and
// presentation lifetimes; elapsed and duration use the same time unit.
struct AnimationSystem final {
    static constexpr double backOvershoot=1.70158;
    static double progress(double elapsed,double duration) {
        return duration>0?std::clamp(elapsed/duration,0.0,1.0):1.0;
    }
    static double smoothstep(double t) {
        t=std::clamp(t,0.0,1.0);
        return t*t*(3.0-2.0*t);
    }
    static double eased(Ease ease,double t) {
        t=std::clamp(t,0.0,1.0);
        switch (ease) {
        case Ease::In: return t*t*t;
        case Ease::Out: { const auto v=1-t; return 1-v*v*v; }
        case Ease::InOut: { const auto v=1-t; return t<0.5?4*t*t*t:1-4*v*v*v; }
        case Ease::Smoothstep: return smoothstep(t);
        case Ease::InBack: return (backOvershoot+1)*t*t*t-backOvershoot*t*t;
        case Ease::OutBack: {
            if (t==0) return 0;
            const auto v=t-1;
            return 1+(backOvershoot+1)*v*v*v+backOvershoot*v*v;
        }
        default: return t;
        }
    }
    static double easedDerivative(Ease ease,double t) {
        t=std::clamp(t,0.0,1.0);
        switch (ease) {
        case Ease::In:return 3*t*t;
        case Ease::Out:return 3*(1-t)*(1-t);
        case Ease::InOut:return t<0.5?12*t*t:12*(1-t)*(1-t);
        case Ease::Smoothstep:return 6*t*(1-t);
        case Ease::InBack:return 3*(backOvershoot+1)*t*t-2*backOvershoot*t;
        case Ease::OutBack: {
            const auto v=t-1;
            return 3*(backOvershoot+1)*v*v+2*backOvershoot*v;
        }
        default:return 1;
        }
    }
    static double interpolate(double from,double to,double easedProgress) {
        return from+(to-from)*easedProgress;
    }
};

// One scalar transition is enough for presentation opacity, a bar fraction,
// and future values. The owner keeps the state; repeated targets do not move
// the deadline, while a changed target starts from the value visible now.
class ScalarTransition {
public:
    using Clock=std::chrono::steady_clock;
    double value() const { return value_; }
    double target() const { return target_; }
    bool running() const { return running_; }
    bool paused() const { return paused_; }
    void shiftDisplayPause(Clock::time_point pausedAt,Clock::time_point resumedAt) {
        if (running_) started_+=resumedAt-(std::max)(pausedAt,started_);
    }
    void snap(double value) {
        from_=target_=value_=value;
        running_=continuous_=paused_=false;tangent_=0;sampledProgress_=0;
    }
    // Hold the last presented sample and its velocity without advancing time.
    // A following retarget can reconnect from this exact visible state.
    void pause() {
        if (paused_) return;
        const auto speed=velocity();
        running_=false;paused_=true;tangent_=speed;
    }
    double moveTo(double target,TransitionProfile profile,Clock::time_point now) {
        advance(now);
        if (target_==target && profile_==profile && !paused_) return value_;
        paused_=false;
        profile_=profile;
        from_=value_;
        target_=target;
        started_=now;
        continuous_=false;tangent_=0;sampledProgress_=profile.delayMs>0?-1:0;
        running_=from_!=target_ && profile_.animated();
        if (!running_) value_=target_;
        return value_;
    }
    // A row retargets all channels at one time. A shared tangent limit keeps
    // the row's centre constraint intact and the Bezier hull inside old/new
    // bounds; ordinary opacity/value transitions retain moveTo's semantics.
    double continuityLimit(double target,TransitionProfile profile,Clock::time_point now) {
        advance(now);
        if ((!running_ && !paused_) || !profile.animated() || profile.delayMs>0 || profile.durationMs<=0) return 1;
        const auto speed=velocity();
        if (speed==0) return 1;
        const auto low=std::min({from_,value_,target_,target}),high=std::max({from_,value_,target_,target});
        const auto room=speed>0?high-value_:value_-low;
        return std::clamp(3*room/(std::abs(speed)*profile.durationMs),0.0,1.0);
    }
    double moveToContinuous(double target,TransitionProfile profile,Clock::time_point now,double velocityScale,bool reconnect) {
        advance(now);
        const auto speed=velocity()*velocityScale;
        paused_=false;
        profile_=profile;from_=value_;target_=target;started_=now;
        continuous_=reconnect && profile.delayMs==0 && profile.durationMs>0;
        tangent_=continuous_?speed*profile.durationMs:0;
        sampledProgress_=profile.delayMs>0?-1:0;
        running_=profile_.animated() && (from_!=target_ || tangent_!=0);
        if (!running_) value_=target_;
        return value_;
    }
    double controlPoint() const {
        if (paused_) return value_;
        if (!running_) return target_;
        if (continuous_) return from_+tangent_/3;
        switch (profile_.ease) {
        case Ease::Out:return target_;
        // Back curves have one control value outside the endpoint interval.
        // Include it in native coverage so the overshoot is not clipped.
        case Ease::InBack:return AnimationSystem::interpolate(from_,target_,-AnimationSystem::backOvershoot/3);
        case Ease::OutBack:return AnimationSystem::interpolate(from_,target_,1+AnimationSystem::backOvershoot/3);
        case Ease::In:case Ease::InOut:case Ease::Smoothstep:return from_;
        default:return AnimationSystem::interpolate(from_,target_,1.0/3);
        }
    }
    double advance(Clock::time_point now) {
        if (!running_) return value_;
        const auto elapsed=std::chrono::duration<double,std::milli>(now-started_).count();
        if (elapsed<profile_.delayMs) { sampledProgress_=-1;value_=from_; return value_; }
        const auto progress=AnimationSystem::progress(elapsed-profile_.delayMs,profile_.durationMs);
        sampledProgress_=progress;
        if (continuous_) {
            const auto remainder=1-progress;
            value_=from_+(target_-from_)*AnimationSystem::smoothstep(progress)+tangent_*progress*remainder*remainder;
        } else value_=AnimationSystem::interpolate(from_,target_,AnimationSystem::eased(profile_.ease,progress));
        if (elapsed>=profile_.delayMs+profile_.durationMs) { value_=target_; running_=false; }
        return value_;
    }
private:
    double velocity() const {
        if (paused_) return tangent_;
        if (!running_ || sampledProgress_<0 || profile_.durationMs<=0) return 0;
        const auto t=sampledProgress_;
        const auto derivative=continuous_?(target_-from_)*6*t*(1-t)+tangent_*(1-t)*(1-3*t):
            (target_-from_)*AnimationSystem::easedDerivative(profile_.ease,t);
        return derivative/profile_.durationMs;
    }
    TransitionProfile profile_;
    Clock::time_point started_{};
    double from_{},target_{},value_{},tangent_{},sampledProgress_{};
    bool running_{},continuous_{},paused_{};
};

} // namespace hud
