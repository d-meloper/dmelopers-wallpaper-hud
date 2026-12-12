#pragma once

#include "asset_common_options.hpp"
#include "asset_script_state.hpp"
#include <string_view>

namespace hud::asset_common {
// Internal native fields, not public userControls or arbitrary JSON pointers.
inline const char* fieldKind(std::string_view field) {
    if (field=="outline.color" || field=="hoverFeedback.outlineColor") return "color";
    if (field=="outline.width" || field=="hoverFeedback.outlineWidth") return "number";
    throw E_INVALIDARG;
}
inline bool ownsField(std::string_view field) {
    return field=="outline.color" || field=="outline.width" ||
        field=="hoverFeedback.outlineColor" || field=="hoverFeedback.outlineWidth";
}
inline Json checkedValue(std::string_view kind,const Json& input,bool edited=true) {
    if (kind=="color") {
        if ((!input.is_number_unsigned() && !input.is_number_integer()) ||
            (input.is_number_integer() && !input.is_number_unsigned() && input.get<std::int64_t>()<0) ||
            input.get<std::uint64_t>()>0xffffff) throw E_INVALIDARG;
        return input.get<std::uint32_t>();
    }
    if (kind=="number" && input.is_number()) {
        const auto width=input.get<double>();
        if (edited?validOutlineWidthInput(width):OutlineStyle{0xffffff,width}.valid()) return width;
    }
    throw E_INVALIDARG;
}
inline void setField(SavedObject& object,std::string_view field,const Json& input) {
    const auto value=checkedValue(fieldKind(field),input,false);
    if (field=="outline.color" || field=="outline.width") {
        if (!object.basic.outline) throw E_INVALIDARG;
        auto& outline=*object.basic.outline;
        if (field=="outline.color") outline.options.value.color=value.get<std::uint32_t>();
        else outline.options.value.width=value.get<double>();
        outline.options.explicitOptions=true;outline.resolved=outline.options.value;
    } else {
        if (!object.basic.hoverFeedback) throw E_INVALIDARG;
        if (field=="hoverFeedback.outlineColor") object.basic.hoverFeedback->outlineStyle.color=value.get<std::uint32_t>();
        else object.basic.hoverFeedback->outlineStyle.width=value.get<double>();
        if (!object.basic.hoverFeedback->valid()) throw E_INVALIDARG;
    }
}
inline Json declarations(const Json& scripts) {
    return assetOptions(scripts);
}
inline void validateEditedDefaults(const Json& declarations) {
    for (const auto& option:declarations)
        (void)checkedValue(option.at("kind").get<std::string>(),option.at("defaultValue"));
}
inline Json bakeInstanceOptions(Json scripts,const Json& instance) {
    const auto overrides=instance.value("commonOptionOverrides",Json::object());
    const auto exclusions=instance.value("commonOptionExclusions",Json::object());
    if (!overrides.is_object() || !exclusions.is_object()) throw E_INVALIDARG;
    std::set<std::string> ids;
    for (auto& script:scripts) if (script.contains("commonOptions")) for (auto& option:script.at("commonOptions")) {
        const auto id=option.at("id").get<std::string>();ids.insert(id);
        if (overrides.contains(id)) option["defaultValue"]=checkedValue(option.at("kind").get<std::string>(),overrides.at(id),false);
        if (!exclusions.contains(id)) continue;
        if (!option.contains("excludedTargets")) option["excludedTargets"]=Json::array();
        for (const auto& target:exclusions.at(id)) {
            const auto key=targetKey(target);
            if (std::none_of(option.at("targets").begin(),option.at("targets").end(),
                [&](const Json& member){return targetKey(member)==key;})) throw E_INVALIDARG;
            if (std::none_of(option.at("excludedTargets").begin(),option.at("excludedTargets").end(),
                [&](const Json& member){return targetKey(member)==key;})) option["excludedTargets"].push_back(target);
        }
    }
    for (const auto& entry:overrides.items()) if (!ids.contains(entry.key())) throw E_INVALIDARG;
    for (const auto& entry:exclusions.items()) if (!ids.contains(entry.key())) throw E_INVALIDARG;
    return scripts;
}
inline void applyDefaults(ProbeState& scene,const Json& scripts) {
    std::map<ObjectId,SavedObject*> objects;
    std::set<ObjectId> ids;
    for (auto& object:scene.objects) {objects.emplace(object.id,&object);ids.insert(object.id);}
    validateScripts(scripts,ids);
    for (const auto& script:scripts) for (const auto& option:options(script)) {
        const auto value=checkedValue(option.at("kind").get<std::string>(),option.at("defaultValue"),false);
        for (const auto& target:option.at("targets")) {
            const auto [id,field]=targetKey(target);
            if (option.at("kind")!=fieldKind(field)) throw E_INVALIDARG;
            // Validate even excluded consumers; an exclusion cannot grant a
            // package permission to name an unsupported field or component.
            auto candidate=*objects.at(id);setField(candidate,field,value);
            if (!excludes(option,target)) *objects.at(id)=std::move(candidate);
        }
    }
}
inline void validateTargets(const ProbeState& scene) {
    const auto workspace=asset_script::readWorkspace(scene);
    if (workspace.is_null()) return;
    std::map<ObjectId,const SavedObject*> objects;
    for (const auto& object:scene.objects) objects.emplace(object.id,&object);
    for (const auto& script:workspace.at("scripts")) for (const auto& option:options(script))
        for (const auto& target:option.at("targets")) {
            const auto [id,field]=targetKey(target);
            if (option.at("kind")!=fieldKind(field) || !objects.contains(id)) throw E_INVALIDARG;
            auto candidate=*objects.at(id);setField(candidate,field,option.at("defaultValue"));
        }
}
inline bool containsTarget(const Json& values,const Json& target) {
    if (!values.is_array()) throw E_INVALIDARG;
    const auto key=targetKey(target);
    return std::any_of(values.begin(),values.end(),[&](const Json& entry){return targetKey(entry)==key;});
}
inline void excludeInstanceField(Json& optionState,const Json& definition,ObjectId runtime,std::string_view field) {
    const auto& baseline=definition.at("baseline");
    if (!baseline.contains("commonOptions")) return;
    const auto& mapping=definition.at("elements");
    for (const auto& option:baseline.at("commonOptions")) for (const auto& target:option.at("targets")) {
        const auto [stable,key]=targetKey(target);
        const auto id=std::to_string(stable);
        if (key!=field || !mapping.contains(id) || mapping.at(id).get<ObjectId>()!=runtime) continue;
        auto& excluded=optionState["commonOptionExclusions"][option.at("id").get<std::string>()];
        if (excluded.is_null()) excluded=Json::array();
        if (!containsTarget(excluded,target)) excluded.push_back(target);
    }
}
inline void excludeFields(ProbeState& scene,const std::vector<TargetKey>& fields) {
    if (fields.empty() || scene.libraryMetadata.empty()) return;
    auto workspace=asset_script::readWorkspace(scene);
    if (!workspace.is_null()) {
        for (auto& script:workspace.at("scripts")) if (script.contains("commonOptions"))
            for (auto& option:script.at("commonOptions")) for (const auto& target:option.at("targets")) {
                const auto key=targetKey(target);
                if (std::find(fields.begin(),fields.end(),key)==fields.end()) continue;
                if (!option.contains("excludedTargets")) option["excludedTargets"]=Json::array();
                if (!containsTarget(option.at("excludedTargets"),target)) option["excludedTargets"].push_back(target);
            }
        asset_script::writeWorkspace(scene,workspace);
        return;
    }
    auto metadata=Json::parse(scene.libraryMetadata);
    if (!metadata.is_object() || !metadata.contains("instances") || !metadata.at("instances").is_array()) throw E_INVALIDARG;
    for (auto& instance:metadata.at("instances"))
        for (const auto& [id,field]:fields) excludeInstanceField(instance,instance,id,field);
    scene.libraryMetadata=metadata.dump();
}
inline void cloneTargets(ProbeState& scene,const std::map<ObjectId,ObjectId>& mapping) {
    auto workspace=asset_script::readWorkspace(scene);
    if (workspace.is_null()) return;
    for (auto& script:workspace.at("scripts")) if (script.contains("commonOptions"))
        for (auto& option:script.at("commonOptions")) {
            const auto targets=option.at("targets");
            for (const auto& target:targets) {
                const auto [id,field]=targetKey(target);
                if (!mapping.contains(id)) continue;
                Json copy={{"objectId",mapping.at(id)},{"field",field}};
                const auto excluded=excludes(option,target);
                option["targets"].push_back(copy);
                if (excluded) option["excludedTargets"].push_back(std::move(copy));
            }
        }
    asset_script::writeWorkspace(scene,workspace);
}
inline void applyInstance(ProbeState& scene,const Json& definition) {
    const auto& baseline=definition.at("baseline");
    if (!baseline.contains("commonOptions")) return;
    const auto overrides=definition.value("commonOptionOverrides",Json::object());
    const auto excluded=definition.value("commonOptionExclusions",Json::object());
    if (!overrides.is_object() || !excluded.is_object()) throw E_INVALIDARG;
    std::map<ObjectId,SavedObject*> objects;
    for (auto& object:scene.objects) objects.emplace(object.id,&object);
    for (const auto& option:baseline.at("commonOptions")) {
        const auto id=option.at("id").get<std::string>();
        const auto value=checkedValue(option.at("kind").get<std::string>(),overrides.value(id,option.at("defaultValue")),false);
        for (const auto& target:option.at("targets")) {
            const auto [stable,field]=targetKey(target);
            if (option.at("kind")!=fieldKind(field)) throw E_INVALIDARG;
            const auto key=std::to_string(stable);
            if (!definition.at("elements").contains(key)) continue; // A retained stable tombstone.
            const auto runtime=definition.at("elements").at(key).get<ObjectId>();
            if (!objects.contains(runtime)) throw E_INVALIDARG;
            auto candidate=*objects.at(runtime);setField(candidate,field,value);
            if (!excludes(option,target) && (!excluded.contains(id) || !containsTarget(excluded.at(id),target)))
                *objects.at(runtime)=std::move(candidate);
        }
    }
}
} // namespace hud::asset_common
