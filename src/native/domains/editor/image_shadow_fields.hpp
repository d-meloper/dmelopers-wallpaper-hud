#pragma once
#include "native/domains/rendering/image_shadow.hpp"
#include "native/domains/persistence/state_core.hpp"
#include <array>
#include <limits>

namespace hud {
struct ImageShadowField {
    std::string_view name;
    ImageShadowProperty property;
};
inline constexpr auto imageShadowFields=std::to_array<ImageShadowField>({
    {"image.shadow.enabled",ImageShadowProperty::Enabled},
    {"image.shadow.type",ImageShadowProperty::Type},
    {"image.shadow.color",ImageShadowProperty::Color},
    {"image.shadow.opacity",ImageShadowProperty::Opacity},
    {"image.shadow.blur",ImageShadowProperty::Blur},
    {"image.shadow.angle",ImageShadowProperty::Angle},
    {"image.shadow.distance",ImageShadowProperty::Distance},
    {"image.shadow.spread",ImageShadowProperty::Spread},
    {"image.shadow.floor.contactFraction",ImageShadowProperty::FloorContactFraction},
    {"image.shadow.floor.thicknessDip",ImageShadowProperty::FloorThickness},
    {"image.shadow.floor.alphaThreshold",ImageShadowProperty::FloorAlphaThreshold},
    {"image.shadow.floor.fill",ImageShadowProperty::FloorFill}
});

inline ImageShadowPatch parseImageShadowPatch(ImageShadowProperty property,const nlohmann::json& value) {
    switch (property) {
    case ImageShadowProperty::Enabled:
    case ImageShadowProperty::FloorFill:
        if (!value.is_boolean()) throw E_INVALIDARG;
        return {property,value.get<bool>()};
    case ImageShadowProperty::Type:
        if (value.is_string())
            if (const auto type=imageShadowTypeFromName(value.get_ref<const std::string&>())) return {property,*type};
        throw E_INVALIDARG;
    case ImageShadowProperty::Color: {
        const auto rgb=stateUnsigned(value);
        if (rgb>(std::numeric_limits<std::uint32_t>::max)()) throw E_INVALIDARG;
        return {property,static_cast<std::uint32_t>(rgb)};
    }
    default:
        if (value.is_number()) {
            const auto number=value.get<double>();
            if (std::isfinite(number)) return {property,number};
        }
        throw E_INVALIDARG;
    }
}
}
