#pragma once
#include "core/angle.hpp"
#include <cmath>
#include <cstdint>
#include <numbers>

namespace hud {
struct ShadowOptions {
    bool enabled{};
    std::uint32_t color{};
    double opacity{0.5},blur{6},angle{45},distance{2},spread{};

    bool valid() const {
        const auto extent=[](double value) { return std::isfinite(value) && value>=0 && value<=4096; };
        return color<=0xffffff && std::isfinite(opacity) && opacity>=0 && opacity<=1 &&
            extent(blur) && extent(distance) && extent(spread) &&
            validAngleInput(angle);
    }
    bool setAngle(double value) {
        if (!validAngleInput(value)) return false;
        if (!sameAngleDirection(angle,value)) angle=value;
        return true;
    }
    double angleRadians() const {
        return (angle==fullTurnDegrees?0:angle)*std::numbers::pi/180;
    }
    bool operator==(const ShadowOptions&) const = default;
};
}
