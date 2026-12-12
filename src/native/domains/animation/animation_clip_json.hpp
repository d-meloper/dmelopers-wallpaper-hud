#pragma once
#include "native/domains/scene/scene_object.hpp"
#include "third_party/nlohmann/json.hpp"
#include <initializer_list>
#include <limits>
#include <string>

namespace hud {
namespace animation_json_detail {
using Json=nlohmann::json;
inline void keys(const Json& value,std::initializer_list<std::string_view> allowed) {
    if (!value.is_object()) throw E_INVALIDARG;
    for (const auto& [key,field]:value.items())
        if (std::find(allowed.begin(),allowed.end(),std::string_view(key))==allowed.end()) throw E_INVALIDARG;
}
inline unsigned integer(const Json& value) {
    if ((!value.is_number_unsigned() && !value.is_number_integer()) ||
        (value.is_number_integer() && !value.is_number_unsigned() && value.get<std::int64_t>()<0)) throw E_INVALIDARG;
    const auto number=value.get<std::uint64_t>();
    if (number>std::numeric_limits<unsigned>::max()) throw E_INVALIDARG;
    return static_cast<unsigned>(number);
}
inline double number(const Json& value) {
    if (!value.is_number()) throw E_INVALIDARG;
    const auto number=value.get<double>();
    if (!std::isfinite(number)) throw E_INVALIDARG;
    return number;
}
inline bool boolean(const Json& value) {
    if (!value.is_boolean()) throw E_INVALIDARG;
    return value.get<bool>();
}
inline TransitionProfile profile(const Json& value) {
    keys(value,{"ease","delayMs","durationMs"});
    TransitionProfile result{static_cast<Ease>(integer(value.at("ease"))),
        number(value.at("delayMs")),number(value.at("durationMs"))};
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
}

inline nlohmann::json animationClipJson(const AnimationClip& clip) {
    if (!clip.valid()) throw E_INVALIDARG;
    nlohmann::json value{{"enabled",clip.enabled},{"pivotX",clip.pivotX},{"pivotY",clip.pivotY},
        {"repeat",clip.repeat==AnimationRepeat::Restart?"restart":"alternate"},{"effects",nlohmann::json::array()}};
    for (const auto& effect:clip.effects) {
        nlohmann::json entry{{"kind",animationEffectKey(effect.kind)},{"enabled",effect.enabled},
            {"from",effect.from},{"to",effect.to},
            {"transition",{{"ease",static_cast<unsigned>(effect.transition.ease)},
                {"delayMs",effect.transition.delayMs},{"durationMs",effect.transition.durationMs}}}};
        if (effect.kind==AnimationEffectKind::Move) {
            entry["fromY"]=effect.fromY;entry["toY"]=effect.toY;
        }
        value["effects"].push_back(std::move(entry));
    }
    return value;
}
inline AnimationClip jsonAnimationClip(const nlohmann::json& value) {
    using namespace animation_json_detail;
    keys(value,{"enabled","pivotX","pivotY","repeat","effects"});
    AnimationClip clip;
    if (value.contains("enabled")) clip.enabled=boolean(value.at("enabled"));
    if (value.contains("pivotX")) clip.pivotX=integer(value.at("pivotX"));
    if (value.contains("pivotY")) clip.pivotY=integer(value.at("pivotY"));
    if (value.contains("repeat")) {
        if (!value.at("repeat").is_string()) throw E_INVALIDARG;
        const auto repeat=value.at("repeat").get<std::string>();
        if (repeat=="restart") clip.repeat=AnimationRepeat::Restart;
        else if (repeat=="alternate") clip.repeat=AnimationRepeat::Alternate;
        else throw E_INVALIDARG;
    }
    const auto& effects=value.at("effects");
    if (!effects.is_array() || effects.size()>4) throw E_INVALIDARG;
    for (const auto& entry:effects) {
        keys(entry,{"kind","enabled","from","to","fromY","toY","transition"});
        if (!entry.at("kind").is_string()) throw E_INVALIDARG;
        const auto kind=parseAnimationEffect(entry.at("kind").get<std::string>());
        if (!kind) throw E_INVALIDARG;
        AnimationEffect effect;
        effect.kind=*kind;
        if (entry.contains("enabled")) effect.enabled=boolean(entry.at("enabled"));
        effect.from=number(entry.at("from"));effect.to=number(entry.at("to"));
        if (entry.contains("fromY")) effect.fromY=number(entry.at("fromY"));
        if (entry.contains("toY")) effect.toY=number(entry.at("toY"));
        effect.transition=profile(entry.at("transition"));
        clip.effects.push_back(std::move(effect));
    }
    if (!clip.valid()) throw E_INVALIDARG;
    return clip;
}
inline nlohmann::json animationClipsJson(const std::map<AnimationTrigger,AnimationClip>& clips) {
    nlohmann::json result=nlohmann::json::object();
    if (clips.size()>static_cast<unsigned>(AnimationTrigger::Count)) throw E_INVALIDARG;
    for (const auto& [trigger,clip]:clips) {
        const auto key=animationTriggerKey(trigger);
        if (key.empty()) throw E_INVALIDARG;
        result[std::string(key)]=animationClipJson(clip);
    }
    return result;
}
inline std::map<AnimationTrigger,AnimationClip> jsonAnimationClips(const nlohmann::json& value) {
    if (!value.is_object() || value.size()>static_cast<unsigned>(AnimationTrigger::Count)) throw E_INVALIDARG;
    std::map<AnimationTrigger,AnimationClip> clips;
    for (const auto& [key,clip]:value.items()) {
        const auto trigger=parseAnimationTrigger(key);
        if (!trigger) throw E_INVALIDARG;
        clips.emplace(*trigger,jsonAnimationClip(clip));
    }
    return clips;
}
}
