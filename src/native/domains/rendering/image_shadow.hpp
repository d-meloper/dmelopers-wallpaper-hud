#pragma once
#include "shadow_options.hpp"
#include <compare>
#include <optional>
#include <string_view>
#include <variant>

namespace hud {
enum class ImageShadowType : std::uint32_t { Original,Floor };
inline std::optional<ImageShadowType> imageShadowTypeFromName(std::string_view name) {
    if (name=="original") return ImageShadowType::Original;
    if (name=="floor") return ImageShadowType::Floor;
    return {};
}
struct ImageFloorShadowOptions {
    double contactFraction{0.2},thicknessDip{4},alphaThreshold{};
    bool fill{true};
    bool valid() const {
        return std::isfinite(contactFraction) && contactFraction>=0 &&
            std::isfinite(thicknessDip) && thicknessDip>=0 &&
            std::isfinite(alphaThreshold) && alphaThreshold>=0;
    }
    auto operator<=>(const ImageFloorShadowOptions&) const=default;
};
struct ImageShadow : ShadowOptions {
    constexpr ImageShadow() { distance=8; }
    ImageShadowType type{ImageShadowType::Original};
    ImageFloorShadowOptions floor;
    bool valid() const {
        return ShadowOptions::valid() && floor.valid() && (type==ImageShadowType::Original || type==ImageShadowType::Floor);
    }
    bool operator==(const ImageShadow&) const=default;
    bool hasDefaultSettings() const {
        ImageShadow defaults;
        if (*this==defaults) return true;
        // Existing packages can contain the earlier inactive default.
        defaults.distance=2;
        return *this==defaults;
    }
};
inline constexpr ImageShadow objectEditorDefaultImageShadow() {
    ImageShadow value;
    value.enabled=true;
    value.distance=7;
    value.blur=10;
    return value;
}
enum class ImageShadowProperty { Enabled,Color,Opacity,Blur,Angle,Distance,Spread,Type,
    FloorContactFraction,FloorThickness,FloorAlphaThreshold,FloorFill };
using ImageShadowValue=std::variant<bool,std::uint32_t,double,ImageShadowType>;
struct ImageShadowPatch { ImageShadowProperty property; ImageShadowValue value; };
inline ImageShadowValue imageShadowValue(const ImageShadow& shadow,ImageShadowProperty property) {
    switch (property) {
    case ImageShadowProperty::Enabled:return shadow.enabled;
    case ImageShadowProperty::Color:return shadow.color;
    case ImageShadowProperty::Opacity:return shadow.opacity;
    case ImageShadowProperty::Blur:return shadow.blur;
    case ImageShadowProperty::Angle:return shadow.angle;
    case ImageShadowProperty::Distance:return shadow.distance;
    case ImageShadowProperty::Spread:return shadow.spread;
    case ImageShadowProperty::Type:return shadow.type;
    case ImageShadowProperty::FloorContactFraction:return shadow.floor.contactFraction;
    case ImageShadowProperty::FloorThickness:return shadow.floor.thicknessDip;
    case ImageShadowProperty::FloorAlphaThreshold:return shadow.floor.alphaThreshold;
    case ImageShadowProperty::FloorFill:return shadow.floor.fill;
    }
    return false;
}
inline bool applyImageShadowPatch(ImageShadow& shadow,const ImageShadowPatch& patch) {
    auto next=shadow;
    try {
        switch (patch.property) {
        case ImageShadowProperty::Enabled:next.enabled=std::get<bool>(patch.value);break;
        case ImageShadowProperty::Color:next.color=std::get<std::uint32_t>(patch.value);break;
        case ImageShadowProperty::Opacity:next.opacity=std::get<double>(patch.value);break;
        case ImageShadowProperty::Blur:next.blur=std::get<double>(patch.value);break;
        case ImageShadowProperty::Angle:if (!next.setAngle(std::get<double>(patch.value))) return false;break;
        case ImageShadowProperty::Distance:next.distance=std::get<double>(patch.value);break;
        case ImageShadowProperty::Spread:next.spread=std::get<double>(patch.value);break;
        case ImageShadowProperty::Type:next.type=std::get<ImageShadowType>(patch.value);break;
        case ImageShadowProperty::FloorContactFraction:next.floor.contactFraction=std::get<double>(patch.value);break;
        case ImageShadowProperty::FloorThickness:next.floor.thicknessDip=std::get<double>(patch.value);break;
        case ImageShadowProperty::FloorAlphaThreshold:next.floor.alphaThreshold=std::get<double>(patch.value);break;
        case ImageShadowProperty::FloorFill:next.floor.fill=std::get<bool>(patch.value);break;
        default:return false;
        }
    } catch (const std::bad_variant_access&) { return false; }
    if (!next.valid()) return false;
    shadow=next;
    return true;
}
}
