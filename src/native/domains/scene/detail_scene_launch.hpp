#pragma once

#include "detail_scene_name.hpp"
#include "native/launch.hpp"
#include "native/text_codec.hpp"

#include <utility>

namespace hud::detail_scene {
inline bool isLaunchValue(const nlohmann::json& value) {
    const auto type=value.find("type");
    return type!=value.end() && *type=="detailScene";
}

inline std::wstring readLaunchName(const nlohmann::json& value) {
    if (!isLaunchValue(value) || value.size()!=2) throw E_INVALIDARG;
    auto name=textWide(value.at("name").get_ref<const std::string&>());
    if (!validName(name)) throw E_INVALIDARG;
    return name;
}

inline nlohmann::json launchValue(const std::wstring& name) {
    if (!validName(name)) throw E_INVALIDARG;
    return {{"type","detailScene"},{"name",textUtf8(name)}};
}

inline LaunchAction makeLaunch(std::wstring name) {
    if (!validName(name)) throw E_INVALIDARG;
    return {std::move(name),false,LaunchType::DetailScene,{}};
}
}
