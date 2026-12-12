#pragma once
#include <cstdint>
#include <cmath>
#include <algorithm>
namespace hud {
// All Outline consumers resolve the stored percentage against the same
// pre-crop, pre-rotation short side, in the caller's coordinate system.
inline double relativeOutlineWidth(double percent,double width,double height) {
    if (!std::isfinite(percent) || !std::isfinite(width) || !std::isfinite(height) ||
        percent<=0 || width<=0 || height<=0) return 0;
    return std::min(width,height)*(percent/100.0);
}
inline bool validOutlineWidthInput(double width) {
    return std::isfinite(width) && width>=0.1 && width<=32;
}
struct OutlineStyle {
    std::uint32_t color{0xffffff}; // RGB; each object resolves its own options.
    double width{2}; // Percent of the unrotated image/group short side.
    // Zero is a stored width with no outline ink.
    bool valid() const { return color<=0xffffff && (width==0 || validOutlineWidthInput(width)); }
    bool operator==(const OutlineStyle&) const = default;
};
}
