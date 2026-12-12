#pragma once

#include "scene_object.hpp"
#include "third_party/nlohmann/json.hpp"

namespace hud {
inline nlohmann::json editExposureJson(const EditExposureComponent& value) {
    if (value.selectInSlot) return {{"selectInSlot",true}};
    return nlohmann::json::object();
}

inline EditExposureComponent readEditExposureJson(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=unsigned(value.contains("selectInSlot"))) throw E_INVALIDARG;
    return {value.value("selectInSlot",false)};
}
}
