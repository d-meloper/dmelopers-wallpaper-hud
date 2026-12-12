#pragma once
#include <cstdint>

namespace hud {
enum class ImageFilterMode : std::uint32_t { Smooth=0, Nearest=1 };
inline constexpr bool validImageFilterMode(ImageFilterMode value) {
    return value==ImageFilterMode::Smooth || value==ImageFilterMode::Nearest;
}
}
