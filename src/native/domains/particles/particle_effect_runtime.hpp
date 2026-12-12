#pragma once
#include "native/particle_clip.hpp"
#include <chrono>
#include <cmath>
#include <limits>
#include <optional>

namespace hud {
// The compositor owns movement. The application retains only one finite end
// deadline, so an otherwise idle scene has no particle frame timer.
class ParticleEffectRuntime {
public:
    using Clock=std::chrono::steady_clock;
    bool start(double seconds,Clock::time_point now) noexcept {
        if (active_ || !deadline(seconds,now,end_)) return false;
        active_=true;begin_=now;
        return true;
    }
    bool setBegin(double seconds,Clock::time_point now) noexcept {
        if (!active_) return false;
        if (!deadline(seconds,now,end_)) { cancel();return false; }
        begin_=now;return true;
    }
    double elapsed(Clock::time_point now) const noexcept {
        return std::chrono::duration<double>(pausedAt_.value_or(now)-begin_).count();
    }
    bool paused() const noexcept { return pausedAt_.has_value(); }
    void pause(Clock::time_point now) noexcept { if (active_ && !pausedAt_) pausedAt_=now; }
    void resume(Clock::time_point now) noexcept {
        if (!pausedAt_) return;
        const auto held=now-*pausedAt_;
        begin_+=held;end_+=held;pausedAt_.reset();
    }
    bool expired(Clock::time_point now) const noexcept { return active_ && !pausedAt_ && now>=end_; }
    std::optional<Clock::time_point> nextDeadline() const noexcept {
        return active_ && !pausedAt_?std::optional(end_):std::nullopt;
    }
    void cancel() noexcept { *this={}; }
    bool active() const noexcept { return active_; }
private:
    static bool deadline(double seconds,Clock::time_point now,Clock::time_point& destination) noexcept {
        if (!std::isfinite(seconds) || seconds<=0) return false;
        using Rep=Clock::duration::rep;
        const auto ticks=static_cast<long double>(seconds)*Clock::period::den/Clock::period::num;
        const auto maximum=static_cast<long double>((std::numeric_limits<Rep>::max)());
        const auto available=maximum-static_cast<long double>(now.time_since_epoch().count());
        if (!std::isfinite(ticks) || ticks<1 || ticks>=maximum || ticks>=available) return false;
        destination=now+Clock::duration{static_cast<Rep>(ticks)};
        return true;
    }
    Clock::time_point begin_{},end_{};
    std::optional<Clock::time_point> pausedAt_;
    bool active_{};
};
}
