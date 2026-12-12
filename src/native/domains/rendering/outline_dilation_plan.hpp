#pragma once
#include "core/outline.hpp"
#include <cstdint>
#include <limits>
#include <optional>

namespace hud {
// The stored width remains a percentage. Callers supply the unrotated,
// pre-crop short side in their own raster units, applying scale/DPI once.
struct OutlineDilationPlan {
    double radiusExact{};
    std::uint64_t whole{};
    float fraction{};
    // Padding follows the original double radius, not the rounded float
    // coefficient (which may underflow to zero or round up to one).
    std::uint64_t ceiling() const { return whole+(radiusExact>double(whole)?1:0); }
    bool operator==(const OutlineDilationPlan&) const = default;
};

// Leave room for both support expansion and checked signed sample windows.
// This is an integer-representation limit, not a bitmap/device-size limit.
inline constexpr std::uint64_t maximumOutlineDilationWhole=
    std::uint64_t((std::numeric_limits<std::int64_t>::max)())/8;

inline std::optional<OutlineDilationPlan> makeOutlineDilationPlan(double radius) {
    if (!std::isfinite(radius) || radius<0 ||
        radius>=double(maximumOutlineDilationWhole)) return {};
    const auto whole=static_cast<std::uint64_t>(std::floor(radius));
    // Preserve the image compositor's double subtraction, then float cast.
    // A tiny positive remainder can round to 1.0f; do not renormalize it.
    return OutlineDilationPlan{radius,whole,static_cast<float>(radius-double(whole))};
}

inline std::optional<OutlineDilationPlan> relativeOutlineDilation(
    double percent,double width,double height) {
    if (!std::isfinite(percent) || percent<0 || !std::isfinite(width) ||
        !std::isfinite(height) || width<=0 || height<=0) return {};
    return makeOutlineDilationPlan(relativeOutlineWidth(percent,width,height));
}
}
