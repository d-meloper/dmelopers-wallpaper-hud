#pragma once

#include <cstdint>
#include <compare>
#include <cmath>
#include <variant>

namespace hud {
inline constexpr auto imageNineSliceBorderDensityField="image.nineSlice.borderDensity";

enum class ImageNineSliceBorderMode : std::uint8_t { Fixed, FitShorterAxis };

struct ImageNineSlice {
    bool enabled{};
    std::uint32_t left{},top{},right{},bottom{}; // Source-image pixels.
    double borderDensity{1.0}; // Output border size is divided by this value.
    ImageNineSliceBorderMode borderMode{ImageNineSliceBorderMode::Fixed};

    bool operator==(const ImageNineSlice&) const = default;
    auto operator<=>(const ImageNineSlice&) const = default;
};

// Disabled settings retain their inset values, including after an image change.
// Validate against the decoded source only when nine-slice is enabled.
inline bool validImageNineSliceDensity(const ImageNineSlice& value) {
    return std::isfinite(value.borderDensity) && value.borderDensity>=0.0 && value.borderDensity<=100.0;
}
inline bool validImageNineSliceBorderMode(ImageNineSliceBorderMode value) {
    return value==ImageNineSliceBorderMode::Fixed || value==ImageNineSliceBorderMode::FitShorterAxis;
}
inline bool validImageNineSlice(const ImageNineSlice& value,std::uint32_t sourceWidth,std::uint32_t sourceHeight) {
    return validImageNineSliceDensity(value) && validImageNineSliceBorderMode(value.borderMode) &&
        (!value.enabled || (sourceWidth>0 && sourceHeight>0 &&
        std::uint64_t(value.left)+value.right<sourceWidth &&
        std::uint64_t(value.top)+value.bottom<sourceHeight));
}

enum class ImageNineSliceProperty { Enabled,Left,Top,Right,Bottom,BorderDensity };
using ImageNineSliceValue=std::variant<bool,std::uint32_t,double>;
struct ImageNineSlicePatch { ImageNineSliceProperty property; ImageNineSliceValue value; };

inline bool applyImageNineSlicePatch(ImageNineSlice& value,const ImageNineSlicePatch& patch) {
    auto next=value;
    switch (patch.property) {
    case ImageNineSliceProperty::Enabled:
        if (const auto enabled=std::get_if<bool>(&patch.value)) next.enabled=*enabled;
        else return false;
        break;
    case ImageNineSliceProperty::Left:
    case ImageNineSliceProperty::Top:
    case ImageNineSliceProperty::Right:
    case ImageNineSliceProperty::Bottom: {
        const auto inset=std::get_if<std::uint32_t>(&patch.value);
        if (!inset) return false;
        auto& target=patch.property==ImageNineSliceProperty::Left?next.left:
            patch.property==ImageNineSliceProperty::Top?next.top:
            patch.property==ImageNineSliceProperty::Right?next.right:next.bottom;
        target=*inset;
        break;
    }
    case ImageNineSliceProperty::BorderDensity:
        if (const auto density=std::get_if<double>(&patch.value)) next.borderDensity=*density;
        else return false;
        break;
    default:return false;
    }
    if (!validImageNineSliceDensity(next)) return false;
    value=next;
    return true;
}
}
