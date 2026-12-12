#pragma once
#include <cmath>

namespace hud {

inline constexpr int fullTurnDegrees=360;

inline bool validAngleInput(double angle) {
    return angle>=0 && angle<=fullTurnDegrees;
}

inline double displayAngleDegrees(double angle) {
    if (validAngleInput(angle)) return angle==0?0:angle;
    const auto turn=std::fmod(angle,static_cast<double>(fullTurnDegrees));
    if (turn==0) return 0;
    return turn<0?turn+fullTurnDegrees:turn;
}

inline bool sameAngleDirection(double first,double second) {
    if (first==second) return true;
    const auto canonical=[](double angle) {
        return displayAngleDegrees(angle==fullTurnDegrees?0:angle);
    };
    return canonical(first)==canonical(second);
}

} // namespace hud
