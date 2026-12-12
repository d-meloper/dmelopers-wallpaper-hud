#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "third_party/nlohmann/json.hpp"
#include <limits>
#include <initializer_list>

namespace hud {
inline void requireHoverJsonFields(const nlohmann::json& value,std::initializer_list<std::string_view> fields) {
    if (!value.is_object()) throw E_INVALIDARG;
    for (const auto& member:value.items())
        if (std::find(fields.begin(),fields.end(),member.key())==fields.end()) throw E_INVALIDARG;
}
inline unsigned hoverFeedbackUnsigned(const nlohmann::json& value) {
    if (!value.is_number_unsigned() && !(value.is_number_integer() && value.get<std::int64_t>()>=0)) throw E_INVALIDARG;
    const auto number=value.get<std::uint64_t>();
    if (number>std::numeric_limits<unsigned>::max()) throw E_INVALIDARG;
    return static_cast<unsigned>(number);
}
inline nlohmann::json hoverFeedbackJson(const HoverFeedbackComponent& value) {
    const auto profile=[](const TransitionProfile& p) {
        return nlohmann::json{{"ease",static_cast<unsigned>(p.ease)},{"delayMs",p.delayMs},{"durationMs",p.durationMs}};
    };
    nlohmann::json saved{{"scaleEnabled",value.scaleEnabled},{"scale",value.scale},{"enter",profile(value.enter)},
        {"exit",profile(value.exit)},{"pivotX",value.pivotX},{"pivotY",value.pivotY},{"outlineEnabled",value.outlineEnabled},
        {"pressEnabled",value.pressEnabled},{"pressScale",value.pressScale},{"press",profile(value.press)},
        {"clickEnabled",value.clickEnabled},{"clickScale",value.clickScale},
        {"clickExpand",profile(value.clickExpand)},{"clickReturn",profile(value.clickReturn)}};
    if (value.outlineStyle!=OutlineStyle{}) {
        saved["outlineColor"]=value.outlineStyle.color;
        saved["outlineWidth"]=value.outlineStyle.width;
    }
    return saved;
}
inline HoverFeedbackComponent readHoverFeedbackJson(const nlohmann::json& json,
    HoverFeedbackComponent value) {
    requireHoverJsonFields(json,{"scaleEnabled","scale","enter","exit","pivotX","pivotY","outlineEnabled","outlineColor","outlineWidth",
        "pressEnabled","pressScale","press","clickEnabled","clickScale","clickExpand","clickReturn"});
    const auto profile=[](const nlohmann::json& saved,TransitionProfile initial) {
        requireHoverJsonFields(saved,{"ease","delayMs","durationMs"});
        if (saved.contains("ease")) initial.ease=static_cast<Ease>(hoverFeedbackUnsigned(saved.at("ease")));
        initial.delayMs=saved.value("delayMs",initial.delayMs);initial.durationMs=saved.value("durationMs",initial.durationMs);
        if (!initial.valid()) throw E_INVALIDARG;
        return initial;
    };
    value.scaleEnabled=json.value("scaleEnabled",value.scaleEnabled);value.scale=json.value("scale",value.scale);
    value.outlineEnabled=json.value("outlineEnabled",value.outlineEnabled);
    if (json.contains("outlineColor")) value.outlineStyle.color=hoverFeedbackUnsigned(json.at("outlineColor"));
    if (json.contains("outlineWidth")) value.outlineStyle.width=json.at("outlineWidth").get<double>();
    if (json.contains("pivotX")) value.pivotX=hoverFeedbackUnsigned(json.at("pivotX"));
    if (json.contains("pivotY")) value.pivotY=hoverFeedbackUnsigned(json.at("pivotY"));
    if (json.contains("enter")) value.enter=profile(json.at("enter"),value.enter);
    if (json.contains("exit")) value.exit=profile(json.at("exit"),value.exit);
    value.pressEnabled=json.value("pressEnabled",value.pressEnabled);value.pressScale=json.value("pressScale",value.pressScale);
    if (json.contains("press")) value.press=profile(json.at("press"),value.press);
    value.clickEnabled=json.value("clickEnabled",value.clickEnabled);value.clickScale=json.value("clickScale",value.clickScale);
    if (json.contains("clickExpand")) value.clickExpand=profile(json.at("clickExpand"),value.clickExpand);
    if (json.contains("clickReturn")) value.clickReturn=profile(json.at("clickReturn"),value.clickReturn);
    if (!value.valid()) throw E_INVALIDARG;
    return value;
}
inline HoverFeedbackComponent readHoverFeedbackJson(const nlohmann::json& json) {
    for (const auto* field:{"scaleEnabled","scale","enter","exit","pivotX","pivotY","outlineEnabled",
        "pressEnabled","pressScale","press","clickEnabled","clickScale","clickExpand","clickReturn"})
        if (!json.contains(field)) throw E_INVALIDARG;
    for (const auto* field:{"enter","exit","press","clickExpand","clickReturn"}) {
        const auto& profile=json.at(field);
        if (!profile.is_object() || profile.size()!=3) throw E_INVALIDARG;
    }
    return readHoverFeedbackJson(json,HoverFeedbackComponent{});
}
inline nlohmann::json itemTooltipJson(const ItemTooltipOptions& value) {
    return {{"enabled",value.enabled},{"displayObjectId",value.displayObjectId},{"textObjectId",value.textObjectId},
        {"offsetX",value.offsetX},{"offsetY",value.offsetY},{"margin",value.margin}};
}
template<class IdReader> inline ItemTooltipOptions readItemTooltipJson(const nlohmann::json& json,IdReader readId) {
    requireHoverJsonFields(json,{"enabled","displayObjectId","textObjectId","offsetX","offsetY","margin","keepOnScreen"});
    ItemTooltipOptions value;
    value.enabled=json.value("enabled",value.enabled);
    if (json.contains("keepOnScreen")) (void)json.at("keepOnScreen").get<bool>();
    if (json.contains("displayObjectId")) value.displayObjectId=readId(json.at("displayObjectId"));
    if (json.contains("textObjectId")) value.textObjectId=readId(json.at("textObjectId"));
    value.offsetX=json.value("offsetX",value.offsetX);value.offsetY=json.value("offsetY",value.offsetY);value.margin=json.value("margin",value.margin);
    if (!value.valid()) throw E_INVALIDARG;
    return value;
}
}
