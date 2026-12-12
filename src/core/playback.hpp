#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>

namespace hud {

// The project FPS controls sampling, not animation duration. All playback uses
// elapsed time, so changing FPS or missing a presentation never slows the clock.
struct PlaybackSettings {
    static constexpr unsigned minimumFps=15;
    static constexpr unsigned defaultFps=60;
    static constexpr unsigned maximumFps=144;

    unsigned framesPerSecond{defaultFps};
    static constexpr bool valid(std::uint64_t fps) { return fps>=minimumFps && fps<=maximumFps; }
    static constexpr std::optional<unsigned> normalizeSavedFps(std::uint64_t fps) {
        if (fps<1 || fps>240) return std::nullopt; // Previously valid stored values only.
        return std::clamp(static_cast<unsigned>(fps),minimumFps,maximumFps);
    }
    double intervalMs() const { return 1000.0 / framesPerSecond; }
};

struct Playback {
    double speed{1.0};
    double positionMs{};
    std::uint64_t completedLoops{};
    bool finished{};

    static bool validSpeed(double value) {
        return std::isfinite(value) && value >= 0 && value <= 100;
    }
    void restart() { positionMs = 0; completedLoops = 0; finished = false; }
    void advance(double elapsedMs, double durationMs, unsigned loopCount) {
        if (finished || speed == 0 || durationMs <= 0 ||
            !std::isfinite(elapsedMs) || elapsedMs <= 0) return;
        const double next = positionMs + elapsedMs * speed;
        if (loopCount && (completedLoops >= loopCount || next / durationMs >= loopCount - completedLoops)) {
            positionMs = durationMs;
            completedLoops = loopCount;
            finished = true;
        } else {
            positionMs = std::fmod(next, durationMs);
            // Infinite loops need no growing lifetime counter.
            if (loopCount) completedLoops += static_cast<std::uint64_t>(std::floor(next / durationMs));
        }
    }
    std::size_t frame(std::span<const double> frameEndsMs) const {
        if (frameEndsMs.empty()) return 0;
        const auto found = std::upper_bound(frameEndsMs.begin(), frameEndsMs.end(), positionMs);
        return std::min(static_cast<std::size_t>(found - frameEndsMs.begin()), frameEndsMs.size() - 1);
    }
};

} // namespace hud
