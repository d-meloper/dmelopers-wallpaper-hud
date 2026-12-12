#pragma once
#include "batch_component_edit.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/animation/animation_clip_json.hpp"
#include "image_shadow_fields.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

namespace hud {
namespace batch_command {
using nlohmann::json;

struct PropertyEntry { std::string_view name; ProjectProperty value; };
// This is the CLI registration surface for existing typed project fields. New
// component fields join this table and the typed BatchFieldPatch parser below.
inline constexpr auto properties=std::to_array<PropertyEntry>({
    {"object.name",ProjectProperty::Name},
    {"item.name",ProjectProperty::ItemName},
    {"item.tooltip.enabled",ProjectProperty::ItemTooltipEnabled},
    {"item.tooltip.displayObjectId",ProjectProperty::ItemTooltipDisplayId},
    {"item.tooltip.textObjectId",ProjectProperty::ItemTooltipTextId},
    {"item.tooltip.offsetX",ProjectProperty::ItemTooltipOffsetX},{"item.tooltip.offsetY",ProjectProperty::ItemTooltipOffsetY},
    {"item.tooltip.margin",ProjectProperty::ItemTooltipMargin},
    {"hoverFeedback.scaleEnabled",ProjectProperty::HoverFeedbackScaleEnabled},{"hoverFeedback.scale",ProjectProperty::HoverFeedbackScale},
    {"hoverFeedback.enter.ease",ProjectProperty::HoverFeedbackEnterEase},
    {"hoverFeedback.enter.delayMs",ProjectProperty::HoverFeedbackEnterDelay},{"hoverFeedback.enter.durationMs",ProjectProperty::HoverFeedbackEnterDuration},
    {"hoverFeedback.exit.ease",ProjectProperty::HoverFeedbackExitEase},
    {"hoverFeedback.exit.delayMs",ProjectProperty::HoverFeedbackExitDelay},{"hoverFeedback.exit.durationMs",ProjectProperty::HoverFeedbackExitDuration},
    {"hoverFeedback.pivotX",ProjectProperty::HoverFeedbackPivotX},{"hoverFeedback.pivotY",ProjectProperty::HoverFeedbackPivotY},
    {"hoverFeedback.outlineEnabled",ProjectProperty::HoverFeedbackOutlineEnabled},
    {"hoverFeedback.outlineColor",ProjectProperty::HoverFeedbackOutlineColor},
    {"hoverFeedback.outlineWidth",ProjectProperty::HoverFeedbackOutlineWidth},
    {"hoverFeedback.pressEnabled",ProjectProperty::HoverFeedbackPressEnabled},
    {"hoverFeedback.pressScale",ProjectProperty::HoverFeedbackPressScale},
    {"hoverFeedback.press.ease",ProjectProperty::HoverFeedbackPressEase},
    {"hoverFeedback.press.delayMs",ProjectProperty::HoverFeedbackPressDelay},
    {"hoverFeedback.press.durationMs",ProjectProperty::HoverFeedbackPressDuration},
    {"hoverFeedback.clickEnabled",ProjectProperty::HoverFeedbackClickEnabled},
    {"hoverFeedback.clickScale",ProjectProperty::HoverFeedbackClickScale},
    {"hoverFeedback.clickExpand.ease",ProjectProperty::HoverFeedbackClickExpandEase},
    {"hoverFeedback.clickExpand.delayMs",ProjectProperty::HoverFeedbackClickExpandDelay},
    {"hoverFeedback.clickExpand.durationMs",ProjectProperty::HoverFeedbackClickExpandDuration},
    {"hoverFeedback.clickReturn.ease",ProjectProperty::HoverFeedbackClickReturnEase},
    {"hoverFeedback.clickReturn.delayMs",ProjectProperty::HoverFeedbackClickReturnDelay},
    {"hoverFeedback.clickReturn.durationMs",ProjectProperty::HoverFeedbackClickReturnDuration},
    {"object.width",ProjectProperty::Width},{"object.height",ProjectProperty::Height},
    {"object.dynamic",ProjectProperty::Dynamic},
    {"object.leftClickAllowed",ProjectProperty::LeftClickAllowed},{"object.dragAllowed",ProjectProperty::DragAllowed},
    {"object.rightClickAllowed",ProjectProperty::RightClickAllowed},
    {"object.transparentClickThrough",ProjectProperty::TransparentClickThrough},
    {"object.blockEditInput",ProjectProperty::BlockEditInput},
    {"object.hover",ProjectProperty::Hover},{"object.parents",ProjectProperty::Parents},
    {"object.children",ProjectProperty::Children},{"object.active",ProjectProperty::Active},
    {"object.updateMs",ProjectProperty::UpdateMs},
    {"object.dragEnabled",ProjectProperty::DragEnabled},{"object.dragSnapAlways",ProjectProperty::DragSnapAlways},
    {"object.x",ProjectProperty::X},
    {"object.y",ProjectProperty::Y},{"object.scale",ProjectProperty::Scale},
    {"object.rotation",ProjectProperty::Rotation},{"object.pivotX",ProjectProperty::PivotX},
    {"object.pivotY",ProjectProperty::PivotY},{"object.position",ProjectProperty::Position},
    {"object.behindDesktopIcons",ProjectProperty::BehindDesktopIcons},
    {"object.sortingLayer",ProjectProperty::Sorting},{"object.orderInLayer",ProjectProperty::Order},
    {"object.outlineEnabled",ProjectProperty::Outline},
    {"animation.show.ease",ProjectProperty::AnimationShowEase},
    {"animation.show.delayMs",ProjectProperty::AnimationShowDelay},
    {"animation.show.durationMs",ProjectProperty::AnimationShowDuration},
    {"animation.showStartScale",ProjectProperty::AnimationShowStartScale},
    {"animation.value.ease",ProjectProperty::AnimationValueEase},
    {"animation.value.delayMs",ProjectProperty::AnimationValueDelay},
    {"animation.value.durationMs",ProjectProperty::AnimationValueDuration},
    {"animation.release.ease",ProjectProperty::AnimationReleaseEase},
    {"animation.release.delayMs",ProjectProperty::AnimationReleaseDelay},
    {"animation.release.durationMs",ProjectProperty::AnimationReleaseDuration},
    {"animation.releaseEndScale",ProjectProperty::AnimationReleaseEndScale},
    {"rectangle.width",ProjectProperty::RectangleWidth},{"rectangle.height",ProjectProperty::RectangleHeight},
    {"rectangle.color",ProjectProperty::Color},{"rectangle.opacity",ProjectProperty::Opacity},
    {"rectangle.fillViewport",ProjectProperty::FillViewport},
    {"clickAction.type",ProjectProperty::ClickType},{"clickAction.path",ProjectProperty::ClickPath},
    {"clickAction.confirmBeforeRun",ProjectProperty::ClickConfirm},
    {"image.path",ProjectProperty::ImagePath},{"image.playback",ProjectProperty::Playback},
    {"image.pixelGrid",ProjectProperty::ImagePixelGrid},
    {"image.flipX",ProjectProperty::ImageFlipX},{"image.flipY",ProjectProperty::ImageFlipY},
    {"image.cropTop",ProjectProperty::ImageCropTop},{"image.cropBottom",ProjectProperty::ImageCropBottom},
    {"image.cropLeft",ProjectProperty::ImageCropLeft},{"image.cropRight",ProjectProperty::ImageCropRight},
    {"image.offsetX",ProjectProperty::ImageOffsetX},{"image.offsetY",ProjectProperty::ImageOffsetY},
    {"image.scale",ProjectProperty::ImageScale},
    {"objectGroup.countX",ProjectProperty::CountX},{"objectGroup.countY",ProjectProperty::CountY},
    {"objectGroup.spaceX",ProjectProperty::SpaceX},{"objectGroup.spaceY",ProjectProperty::SpaceY},
    {"objectGroup.templateId",ProjectProperty::GroupTemplate},
    {"objectGroup.hoverLayout.radius",ProjectProperty::GroupHoverRadius},
    {"objectGroup.hoverLayout.extraSpacing",ProjectProperty::GroupHoverExtraSpacing},
    {"hoverSend.targetIds",ProjectProperty::HoverTargets},
    {"hoverReceive.kind",ProjectProperty::HoverReceiveKind},
    {"hoverReceive.mode",ProjectProperty::HoverDisplayMode},
    {"outline.color",ProjectProperty::OutlineColor},{"outline.width",ProjectProperty::OutlineWidth},
    {"indicatorBar.source",ProjectProperty::BarSource},
    {"indicatorBar.valueMode",ProjectProperty::BarValueMode},
    {"indicatorBar.direction",ProjectProperty::BarDirection},
    {"indicatorBar.drive",ProjectProperty::BarDrive},
    {"indicatorBar.manualPercent",ProjectProperty::BarManualPercent}
});

struct SliceEntry { std::string_view name; ImageNineSliceProperty value; };
inline constexpr auto nineSlice=std::to_array<SliceEntry>({
    {"image.nineSlice.enabled",ImageNineSliceProperty::Enabled},
    {"image.nineSlice.left",ImageNineSliceProperty::Left},{"image.nineSlice.top",ImageNineSliceProperty::Top},
    {"image.nineSlice.right",ImageNineSliceProperty::Right},{"image.nineSlice.bottom",ImageNineSliceProperty::Bottom},
    {"image.nineSlice.borderDensity",ImageNineSliceProperty::BorderDensity}
});
struct TextEntry { std::string_view name; TextProperty value; };
inline constexpr auto text=std::to_array<TextEntry>({
    {"text.content",TextProperty::Content},{"text.font",TextProperty::Font},
    {"text.fontSize",TextProperty::FontSize},{"text.weight",TextProperty::Weight},
    {"text.italic",TextProperty::Italic},{"text.underline",TextProperty::Underline},
    {"text.strikeout",TextProperty::Strikeout},{"text.smooth",TextProperty::Smooth},
    {"text.characterSpacing",TextProperty::CharacterSpacing},{"text.lineSpacing",TextProperty::LineSpacing},
    {"text.sizeMode",TextProperty::SizeMode},{"text.width",TextProperty::Width},
    {"text.height",TextProperty::Height},{"text.wrap",TextProperty::Wrap},
    {"text.horizontal",TextProperty::Horizontal},{"text.vertical",TextProperty::Vertical},
    {"text.overflow",TextProperty::Overflow},{"text.color",TextProperty::Color},
    {"text.opacity",TextProperty::Opacity},{"text.outline.enabled",TextProperty::OutlineEnabled},
    {"text.outline.width",TextProperty::OutlineWidth},{"text.outline.color",TextProperty::OutlineColor},
    {"text.outline.opacity",TextProperty::OutlineOpacity},{"text.shadow.enabled",TextProperty::ShadowEnabled},
    {"text.shadow.color",TextProperty::ShadowColor},{"text.shadow.opacity",TextProperty::ShadowOpacity},
    {"text.shadow.blur",TextProperty::ShadowBlur},{"text.shadow.angle",TextProperty::ShadowAngle},
    {"text.shadow.distance",TextProperty::ShadowDistance},{"text.shadow.spread",TextProperty::ShadowSpread}
});

inline json fieldNames() {
    json names=json::array();
    for (const auto& entry:properties) names.push_back(std::string(entry.name));
    for (const auto& entry:imageShadowFields) names.push_back(std::string(entry.name));
    for (const auto& entry:nineSlice) names.push_back(std::string(entry.name));
    for (const auto& entry:text) names.push_back(std::string(entry.name));
    names.push_back("image.filterMode");
    return names;
}

inline std::wstring wide(const std::string& input) {
    if (input.size()>static_cast<std::size_t>((std::numeric_limits<int>::max)())) throw E_INVALIDARG;
    const auto length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),nullptr,0);
    if (!length && !input.empty()) throw E_INVALIDARG;
    std::wstring result(length,L'\0');
    if (length && !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,input.data(),static_cast<int>(input.size()),result.data(),length)) throw E_INVALIDARG;
    return result;
}
inline std::wstring inputText(const json& value) {
    if (value.is_string()) return wide(value.get<std::string>());
    if (value.is_boolean() || value.is_number_integer() || value.is_number_unsigned() || value.is_number_float()) return wide(value.dump());
    if (value.is_array()) {
        std::wstring ids;
        for (const auto& id:value) { if (!ids.empty()) ids+=L' '; ids+=std::to_wstring(stateUnsigned(id)); }
        return ids;
    }
    throw E_INVALIDARG;
}
inline double number(const json& value) {
    if (!value.is_number()) throw E_INVALIDARG;
    const auto result=value.get<double>();
    if (!std::isfinite(result)) throw E_INVALIDARG;
    return result;
}
inline std::uint32_t smallUnsigned(const json& value) {
    const auto result=stateUnsigned(value);
    if (result>(std::numeric_limits<std::uint32_t>::max)()) throw E_INVALIDARG;
    return static_cast<std::uint32_t>(result);
}
inline bool boolean(const json& value) {
    if (!value.is_boolean()) throw E_INVALIDARG;
    return value.get<bool>();
}

inline BatchFieldPatch fieldPatch(const json& entry) {
    if (!entry.is_object() || entry.size()!=2 || !entry.contains("field") || !entry.contains("value") || !entry.at("field").is_string()) throw E_INVALIDARG;
    const auto name=entry.at("field").get<std::string>();
    const auto& value=entry.at("value");
    for (const auto& registered:properties) if (registered.name==name) {
        if (value.is_array() && registered.value!=ProjectProperty::Parents && registered.value!=ProjectProperty::Children &&
            registered.value!=ProjectProperty::HoverTargets) throw E_INVALIDARG;
        std::wstring error;
        const auto parsed=parseProjectProperty(registered.value,inputText(value),error);
        if (!parsed) throw E_INVALIDARG;
        return BatchPatchField{*parsed};
    }
    for (const auto& registered:imageShadowFields) if (registered.name==name)
        return BatchPatchImageShadow{parseImageShadowPatch(registered.property,value)};
    for (const auto& registered:nineSlice) if (registered.name==name) {
        ImageNineSliceValue typed;
        switch (registered.value) {
        case ImageNineSliceProperty::Enabled:typed=boolean(value);break;
        case ImageNineSliceProperty::BorderDensity:typed=number(value);break;
        default:typed=smallUnsigned(value);break;
        }
        return BatchPatchImageNineSlice{{registered.value,std::move(typed)}};
    }
    for (const auto& registered:text) if (registered.name==name) {
        TextValue typed;
        switch (registered.value) {
        case TextProperty::Content:
            if (!value.is_string()) throw E_INVALIDARG;
            typed=inputText(value);break;
        case TextProperty::Font: {
            if (!value.is_object() || !value.contains("family") || !value.at("family").is_string()) throw E_INVALIDARG;
            for (auto field=value.begin();field!=value.end();++field)
                if (field.key()!="family" && field.key()!="path" && field.key()!="hash" && field.key()!="faceIndex") throw E_INVALIDARG;
            TextFont font; font.family=wide(value.at("family").get<std::string>());
            if (value.contains("path")) font.path=wide(value.at("path").get<std::string>());
            if (value.contains("hash")) font.hash=value.at("hash").get<std::string>();
            if (value.contains("faceIndex")) font.faceIndex=smallUnsigned(value.at("faceIndex"));
            const auto validHash=font.hash.size()==64 &&
                std::all_of(font.hash.begin(),font.hash.end(),[](char c) {
                    return (c>='0' && c<='9') || (c>='a' && c<='f');
                });
            if (font.path.empty()?!font.hash.empty():!validHash) throw E_INVALIDARG;
            typed=std::move(font);break;
        }
        case TextProperty::Italic:case TextProperty::Underline:case TextProperty::Strikeout:
        case TextProperty::Smooth:case TextProperty::Wrap:case TextProperty::OutlineEnabled:
        case TextProperty::ShadowEnabled:typed=boolean(value);break;
        case TextProperty::Weight:case TextProperty::SizeMode:case TextProperty::Horizontal:
        case TextProperty::Vertical:case TextProperty::Overflow:case TextProperty::Color:
        case TextProperty::OutlineColor:case TextProperty::ShadowColor:typed=smallUnsigned(value);break;
        default:typed=number(value);break;
        }
        return BatchPatchText{{registered.value,std::move(typed)}};
    }
    if (name=="image.filterMode") {
        if (value=="smooth") return BatchSetImageFilterMode{ImageFilterMode::Smooth};
        if (value=="nearest") return BatchSetImageFilterMode{ImageFilterMode::Nearest};
    }
    throw E_INVALIDARG;
}

inline ProjectBatchComponentEdit parseUnchecked(const json& command) {
    if (!command.is_object() || !command.contains("operation") || !command.at("operation").is_string()) throw E_INVALIDARG;
    const auto operation=command.at("operation").get<std::string>();
    if (operation=="setAnimationClip" || operation=="applyAnimationPreset") {
        if (!command.contains("trigger") || !command.at("trigger").is_string() || command.contains("patches") ||
            command.contains("sourceId") || command.contains("containerId") || command.contains("component") ||
            command.contains("includeCommonSize") || command.contains("requireCompleteSiblingScope")) throw E_INVALIDARG;
        const auto trigger=parseAnimationTrigger(command.at("trigger").get<std::string>());
        if (!trigger) throw E_INVALIDARG;
        if (operation=="setAnimationClip") {
            if (!command.contains("clip") || command.contains("presetId")) throw E_INVALIDARG;
            return {BatchSetAnimationClip{*trigger,jsonAnimationClip(command.at("clip"))}};
        }
        if (!command.contains("presetId") || !command.at("presetId").is_string() || command.contains("clip")) throw E_INVALIDARG;
        const auto id=command.at("presetId").get<std::string>();
        if (id!="none" && !findAnimationPreset(*trigger,id)) throw E_INVALIDARG;
        return {BatchApplyAnimationPreset{*trigger,id}};
    }
    if (operation=="patchFields") {
        if (command.contains("component") || command.contains("sourceId") || command.contains("containerId") ||
            command.contains("includeCommonSize") || command.contains("requireCompleteSiblingScope")) throw E_INVALIDARG;
        if (!command.contains("patches") || !command.at("patches").is_array() || command.at("patches").empty() ||
            command.at("patches").size()>stateLimits::objects) throw E_INVALIDARG;
        BatchPatchFields patches;
        for (const auto& entry:command.at("patches")) patches.patches.push_back(fieldPatch(entry));
        return {std::move(patches)};
    }
    if (operation=="copyFromSource") {
        if (command.contains("patches") || command.value("component",std::string{})!="image" || !command.contains("sourceId")) throw E_INVALIDARG;
        BatchCopyComponent copy; copy.component=BatchComponentKind::Image;
        copy.sourceId=stateUnsigned(command.at("sourceId"));
        if (!copy.sourceId) throw E_INVALIDARG;
        if (command.contains("containerId")) copy.containerId=stateUnsigned(command.at("containerId"));
        if (command.contains("includeCommonSize")) copy.includeCommonSize=boolean(command.at("includeCommonSize"));
        if (command.contains("requireCompleteSiblingScope")) copy.requireCompleteSiblingScope=boolean(command.at("requireCompleteSiblingScope"));
        return {copy};
    }
    throw E_INVALIDARG;
}
inline ProjectBatchComponentEdit parse(const json& command) {
    try { return parseUnchecked(command); }
    catch (const json::exception&) { throw E_INVALIDARG; }
}
}
}
