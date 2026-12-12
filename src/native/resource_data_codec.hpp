#pragma once
#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <limits>
#include <string_view>

namespace hud::resource_data {
using Json=nlohmann::json;

inline std::uint32_t unsignedValue(const Json& value) {
    if (!value.is_number_integer() || (value.is_number_integer() && !value.is_number_unsigned() && value.get<std::int64_t>()<0)) throw E_INVALIDARG;
    const auto number=value.get<std::uint64_t>();
    if (number>(std::numeric_limits<std::uint32_t>::max)()) throw E_INVALIDARG;
    return static_cast<std::uint32_t>(number);
}
inline Json shadow(const ImageShadow& value) {
    Json result={{"enabled",value.enabled},{"color",value.color},{"opacity",value.opacity},
        {"blur",value.blur},{"angle",value.angle},{"distance",value.distance},{"spread",value.spread}};
    if (value.type==ImageShadowType::Floor) result["type"]="floor";
    if (value.floor!=ImageFloorShadowOptions{}) result["floor"]={
        {"contactFraction",value.floor.contactFraction},{"thicknessDip",value.floor.thicknessDip},
        {"alphaThreshold",value.floor.alphaThreshold},{"fill",value.floor.fill}};
    return result;
}
inline ImageShadow readShadow(const Json& value) {
    if (!value.is_object() || value.size()!=7+value.contains("type")+value.contains("floor")) throw E_INVALIDARG;
    ImageShadow result;result.enabled=value.at("enabled").get<bool>();result.color=unsignedValue(value.at("color"));
    result.opacity=value.at("opacity").get<double>();result.blur=value.at("blur").get<double>();
    result.angle=value.at("angle").get<double>();result.distance=value.at("distance").get<double>();result.spread=value.at("spread").get<double>();
    if (value.contains("type")) {
        const auto type=imageShadowTypeFromName(value.at("type").get<std::string>());if (!type) throw E_INVALIDARG;result.type=*type;
    }
    if (value.contains("floor")) {
        const auto& floor=value.at("floor");if (!floor.is_object() || floor.size()!=4) throw E_INVALIDARG;
        result.floor={floor.at("contactFraction").get<double>(),floor.at("thicknessDip").get<double>(),
            floor.at("alphaThreshold").get<double>(),floor.at("fill").get<bool>()};
    }
    if (!result.valid()) throw E_INVALIDARG;return result;
}
inline Json colorFill(const ImageColorFill& value) {
    return {{"enabled",value.enabled},{"color",value.color},{"strength",value.strength}};
}
inline ImageColorFill readColorFill(const Json& value) {
    if (!value.is_object() || value.size()!=3) throw E_INVALIDARG;
    const ImageColorFill result{value.at("enabled").get<bool>(),unsignedValue(value.at("color")),
        unsignedValue(value.at("strength"))};
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline Json nineSlice(const ImageNineSlice& value) {
    Json result={{"enabled",value.enabled},{"left",value.left},{"top",value.top},{"right",value.right},{"bottom",value.bottom}};
    if (value.borderDensity!=1.0) result["borderDensity"]=value.borderDensity;
    if (value.borderMode==ImageNineSliceBorderMode::FitShorterAxis) result["borderMode"]="fit-shorter-axis";
    return result;
}
inline ImageNineSliceBorderMode readNineSliceBorderMode(const Json& mode) {
    if (mode=="fit-shorter-axis") return ImageNineSliceBorderMode::FitShorterAxis;
    if (mode=="fixed") return ImageNineSliceBorderMode::Fixed;
    throw E_INVALIDARG;
}
inline ImageNineSlice readNineSlice(const Json& value) {
    if (!value.is_object() || value.size()!=5u+unsigned(value.contains("borderDensity"))+
        unsigned(value.contains("borderMode"))) throw E_INVALIDARG;
    ImageNineSlice result{value.at("enabled").get<bool>(),unsignedValue(value.at("left")),unsignedValue(value.at("top")),
        unsignedValue(value.at("right")),unsignedValue(value.at("bottom"))};
    if (value.contains("borderDensity")) result.borderDensity=value.at("borderDensity").get<double>();
    if (const auto mode=value.find("borderMode");mode!=value.end()) result.borderMode=readNineSliceBorderMode(*mode);
    if (!validImageNineSliceDensity(result)) throw E_INVALIDARG;return result;
}
inline Json imageSettings(const SavedImage& value) {
    Json saved={{"animationSpeed",value.animationSpeed?Json(*value.animationSpeed):Json(nullptr)},
        {"crop",{{"top",value.cropTop},{"bottom",value.cropBottom},{"left",value.cropLeft},{"right",value.cropRight}}},
        {"pixelGrid",value.pixelGrid},{"shadow",shadow(value.shadow)},
        {"filterMode",value.filterMode==ImageFilterMode::Nearest?"nearest":"smooth"},{"nineSlice",nineSlice(value.nineSlice)}};
    if (value.flipX) saved["flipX"]=true;
    if (value.flipY) saved["flipY"]=true;
    if (value.colorFill!=ImageColorFill{}) saved["colorFill"]=colorFill(value.colorFill);
    return saved;
}
inline Json fullImageSettings(const SavedImage& value) {
    auto saved=imageSettings(value);
    saved["flipX"]=value.flipX;saved["flipY"]=value.flipY;
    saved["colorFill"]=colorFill(value.colorFill);
    saved["shadow"]["type"]=value.shadow.type==ImageShadowType::Floor?"floor":"original";
    saved["shadow"]["floor"]={{"contactFraction",value.shadow.floor.contactFraction},{"thicknessDip",value.shadow.floor.thicknessDip},
        {"alphaThreshold",value.shadow.floor.alphaThreshold},{"fill",value.shadow.floor.fill}};
    saved["nineSlice"]["borderDensity"]=value.nineSlice.borderDensity;
    if (!saved["nineSlice"].contains("borderMode")) saved["nineSlice"]["borderMode"]="fixed";
    return saved;
}
// Partial overlays retain explicit null values (animationSpeed); JSON merge
// patch's null-as-deletion semantics do not describe an edit here.
inline void overlay(Json& target,const Json& patch) {
    if (!patch.is_object()) throw E_INVALIDARG;
    for (const auto& item:patch.items()) {
        if (!target.contains(item.key())) throw E_INVALIDARG;
        if (item.value().is_object() && target.at(item.key()).is_object()) overlay(target[item.key()],item.value());
        else target[item.key()]=item.value();
    }
}
inline void applyImageSettings(SavedImage& value,const Json& patch) {
    auto saved=fullImageSettings(value);overlay(saved,patch);auto next=value;
    next.animationSpeed=saved.at("animationSpeed").is_null()?std::optional<double>{}:std::optional<double>{saved.at("animationSpeed").get<double>()};
    const auto& crop=saved.at("crop");if (!crop.is_object() || crop.size()!=4) throw E_INVALIDARG;
    next.cropTop=crop.at("top").get<double>();next.cropBottom=crop.at("bottom").get<double>();
    next.cropLeft=crop.at("left").get<double>();next.cropRight=crop.at("right").get<double>();
    next.flipX=saved.at("flipX").get<bool>();next.flipY=saved.at("flipY").get<bool>();
    next.pixelGrid=unsignedValue(saved.at("pixelGrid"));next.shadow=readShadow(saved.at("shadow"));
    next.colorFill=readColorFill(saved.at("colorFill"));
    const auto filter=saved.at("filterMode").get<std::string>();if (filter!="nearest" && filter!="smooth") throw E_INVALIDARG;
    next.filterMode=filter=="nearest"?ImageFilterMode::Nearest:ImageFilterMode::Smooth;next.nineSlice=readNineSlice(saved.at("nineSlice"));
    if (!validImageCrop(next.cropTop,next.cropBottom,next.cropLeft,next.cropRight) ||
        (next.animationSpeed && !Playback::validSpeed(*next.animationSpeed)) ||
        (next.pixelGrid!=0 && next.pixelGrid!=16 && next.pixelGrid!=64)) throw E_INVALIDARG;
    value=std::move(next);
}
inline Json visual(const ImageVisualTransform& value) {
    if (!value.valid()) throw E_INVALIDARG;return {{"offsetX",value.offsetX},{"offsetY",value.offsetY},{"scale",value.scale}};
}
inline ImageVisualTransform readVisual(const Json& value) {
    if (!value.is_object() || value.size()!=3) throw E_INVALIDARG;
    ImageVisualTransform result{value.at("offsetX").get<double>(),value.at("offsetY").get<double>(),value.at("scale").get<double>()};
    if (!result.valid()) throw E_INVALIDARG;return result;
}
inline Json object(const SavedObject& value) {
    return {{"image",value.basic.image?imageSettings(*value.basic.image):Json(nullptr)}};
}
inline void applyObject(SavedObject& value,const Json& patch) {
    if (!patch.is_object() || patch.size()>1 || (!patch.empty() && !patch.contains("image"))) throw E_INVALIDARG;
    if (!patch.contains("image")) return;
    if (patch.at("image").is_null()) {value.basic.image.reset();return;}
    if (!value.basic.image) value.basic.image.emplace();
    applyImageSettings(*value.basic.image,patch.at("image"));
}
inline Json scriptObject(const Json& declared) {
    const auto& basic=declared.at("components").at("basic");
    if (!basic.contains("image")) return {{"image",nullptr}};
    auto settings=basic.at("image");
    for (const auto* field:{"path","width","height","offsetX","offsetY","scale"}) settings.erase(field);
    SavedImage value;applyImageSettings(value,settings);return {{"image",imageSettings(value)}};
}
inline void applyScriptObject(Json& declared,const Json& patch) {
    if (!patch.is_object() || patch.size()>1 || (!patch.empty() && !patch.contains("image"))) throw E_INVALIDARG;
    if (!patch.contains("image")) return;
    auto& basic=declared.at("components").at("basic");
    if (patch.at("image").is_null()) {basic.erase("image");return;}
    if (!basic.contains("image")) throw E_INVALIDARG; // Component/file creation belongs to the native edit owner.
    SavedImage validated;applyImageSettings(validated,scriptObject(declared).at("image"));
    applyImageSettings(validated,patch.at("image"));
    const auto normalized=imageSettings(validated);
    for (const auto& item:normalized.items()) basic["image"][item.key()]=item.value();
}
} // namespace hud::resource_data
