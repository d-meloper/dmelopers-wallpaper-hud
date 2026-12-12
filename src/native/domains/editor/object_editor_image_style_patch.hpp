#pragma once
#include "third_party/nlohmann/json.hpp"
#include <algorithm>

namespace hud {
inline std::string objectEditorImageStyleOwner(const nlohmann::json& command) {
    return nlohmann::json::array({command.at("clientId"),command.at("controlId"),
        command.at("imageStyleToken"),command.at("interactionId")}).dump();
}

inline nlohmann::json objectEditorImageStyleFieldDelta(const nlohmann::json& command,
    const nlohmann::json& value,bool mixed=false) {
    nlohmann::json delta={{"session",command.at("session")},{"targetVersion",command.at("targetVersion")},
        {"imageStyleToken",command.at("imageStyleToken")},{"field",command.at("field")},{"value",value},{"mixed",mixed}};
    if (command.contains("target")) delta["target"]=command.at("target");
    return delta;
}

inline void mergeObjectEditorImageStyleField(nlohmann::json& model,const nlohmann::json& delta) {
    const auto editor=model.find("objectEditor");
    if (editor==model.end() || !editor->is_object() ||
        editor->at("session")!=delta.at("session") || editor->at("targetVersion")!=delta.at("targetVersion")) return;
    const auto target=delta.value("target",std::string{});
    for (auto& row:editor->at("rows")) {
        const auto token=row.find("imageStyleToken");
        if (token==row.end() || *token!=delta.at("imageStyleToken") || row.value("target",std::string{})!=target) continue;
        const auto update=[&](nlohmann::json& field) {
            if (field.at("field")!=delta.at("field")) return false;
            field["value"]=delta.at("value");field["mixed"]=delta.at("mixed");
            return true;
        };
        if (update(row)) return;
        if (auto fields=row.find("imageStyleRows");fields!=row.end() && std::ranges::any_of(*fields,update)) return;
    }
}
}
