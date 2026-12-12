#pragma once

#include "native/domains/persistence/probe_state.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/scene/component_contract.hpp"
#include "native/asset_particle_script.hpp"
#include "asset_common_options.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace hud::asset_script {
using Json=nlohmann::json;
inline constexpr const char* workspaceKey="assetScriptWorkspace";
inline constexpr const char* detailScenesKey="detailScenes";
inline constexpr const char* assetParticlesCapability="asset-particles";
inline constexpr const char* ascrtCapability="asset-script-ascrt";
inline constexpr const char* userControlsCapability="asset-script-user-controls";
inline constexpr const char* editExposureCapability="edit-exposure-component";
inline constexpr const char* componentControlsCapability="asset-script-component-controls";
inline constexpr const char* itemNameCapability="asset-script-item-name";
inline constexpr const char* launchTargetCapability="asset-script-launch-target";
inline constexpr const char* sharedImageVisualCapability="image-visual-transform-shared";
inline constexpr const char* commonOptionsCapability=asset_common::capability;
inline constexpr unsigned scriptFormatVersion=4;
inline constexpr unsigned workspaceVersion() { return scriptFormatVersion; }
inline constexpr std::size_t maxScripts=256,maxControls=256;
inline constexpr std::size_t maxComponentControls=64;

inline bool safeId(const std::string& value) {
    return !value.empty() && value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
    });
}
inline std::wstring wide(const std::string& value) {
    if (value.empty() || value.size()>32768) throw E_INVALIDARG;
    const auto count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),nullptr,0);
    if (!count) throw E_INVALIDARG;
    std::wstring result(static_cast<std::size_t>(count),L'\0');
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),result.data(),count)) throw E_INVALIDARG;
    return result;
}
// Paths are portable Unicode names, with Windows aliases rejected rather than
// silently normalized. Precomposition also catches differently encoded aliases.
inline bool isAscrtPath(const std::string& path) {
    return path.size()>=6 && path.compare(path.size()-6,6,".ascrt")==0;
}
inline std::wstring pathKey(const std::string& path) {
    if (path.rfind("scripts/",0)!=0 || path.size()>2048 || path.find('\\')!=path.npos || path.find('\0')!=path.npos) throw E_INVALIDARG;
    auto name=wide(path);
    if (name.size()>512 || !name.ends_with(L".ascrt")) throw E_INVALIDARG;
    std::size_t offset=0;
    while (offset<name.size()) {
        const auto end=name.find(L'/',offset);
        const auto part=name.substr(offset,end==name.npos?name.npos:end-offset);
        if (part.empty() || part.size()>255 || part==L"." || part==L".." || part.back()==L'.' || part.back()==L' ' ||
            part.find_first_of(L"<>:\"|?*")!=part.npos || std::any_of(part.begin(),part.end(),[](wchar_t c){return c<32;})) throw E_INVALIDARG;
        auto stem=part.substr(0,part.find(L'.'));
        std::transform(stem.begin(),stem.end(),stem.begin(),[](wchar_t c){return static_cast<wchar_t>(towupper(c));});
        if (stem==L"CON" || stem==L"PRN" || stem==L"AUX" || stem==L"NUL" ||
            (stem.size()==4 && (stem.rfind(L"COM",0)==0 || stem.rfind(L"LPT",0)==0) &&
                ((stem.back()>=L'1' && stem.back()<=L'9') || stem.back()==L'\u00b9' || stem.back()==L'\u00b2' || stem.back()==L'\u00b3'))) throw E_INVALIDARG;
        if (end==name.npos) break;
        offset=end+1;if (offset==name.size()) throw E_INVALIDARG;
    }
    const auto count=FoldStringW(MAP_PRECOMPOSED,name.data(),static_cast<int>(name.size()),nullptr,0);
    if (!count) throw E_INVALIDARG;
    std::wstring folded(static_cast<std::size_t>(count),L'\0');
    if (!FoldStringW(MAP_PRECOMPOSED,name.data(),static_cast<int>(name.size()),folded.data(),count)) throw E_INVALIDARG;
    const auto upperCount=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,folded.data(),static_cast<int>(folded.size()),nullptr,0,nullptr,nullptr,0);
    if (!upperCount) throw E_INVALIDARG;
    std::wstring upper(static_cast<std::size_t>(upperCount),L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,folded.data(),static_cast<int>(folded.size()),upper.data(),upperCount,nullptr,nullptr,0)) throw E_INVALIDARG;
    return upper;
}
inline std::set<std::uint64_t> ids(const Json& values) {
    if (!values.is_array()) throw E_INVALIDARG;
    std::set<std::uint64_t> result;
    for (const auto& value:values) {
        if ((!value.is_number_unsigned() && !value.is_number_integer()) || (!value.is_number_unsigned() && value.is_number_integer() && value.get<std::int64_t>()<0)) throw E_INVALIDARG;
        const auto id=value.get<std::uint64_t>();
        if (id>=UINT64_MAX-1 || !result.insert(id).second) throw E_INVALIDARG;
    }
    return result;
}
inline const Json& componentControls(const Json& script) {
    static const Json empty=Json::array();
    return script.contains("componentControls")?script.at("componentControls"):empty;
}
inline const Json& imageVisuals(const Json& script) {
    static const Json empty=Json::array();
    return script.contains("imageVisuals")?script.at("imageVisuals"):empty;
}
inline bool validManagedImageVisualKey(const std::string& key) {
    return key.size()==64 && std::all_of(key.begin(),key.end(),[](unsigned char c){
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    });
}
inline const Json& assetComponentControls(const Json& scripts) {
    static const Json empty=Json::array();
    if (scripts.is_array()) for (const auto& script:scripts)
        if (script.value("id",std::string{})=="component") return componentControls(script);
    return empty;
}
inline bool componentAllowsField(std::string_view component,std::string_view field) {
    return (component=="image" && field.starts_with("image.")) ||
        (component=="text" && field.starts_with("text.")) ||
        (component=="rectangle" && field.starts_with("rectangle.")) ||
        (component=="outline" && field.starts_with("outline.")) ||
        (component=="hover-feedback" && field.starts_with("hoverFeedback.")) ||
        (component=="click-action" && field.starts_with("click.")) ||
        (component=="edit-exposure" && field=="click.target") ||
        (component=="item" && (field=="item.name" || field.starts_with("item.tooltip.") || field.starts_with("image.") || field=="click.target")) ||
        (component=="slot-presentation" && field.starts_with("slotPresentation.")) ||
        (component=="indicator-bar" && field.starts_with("indicatorBar.")) ||
        (component=="clock-text" && field.starts_with("clockText."));
}
inline void validateComponentControls(const Json& controls) {
    if (!controls.is_array() || controls.size()>maxComponentControls) throw E_INVALIDARG;
    std::set<std::string> ids,fields;
    for (const auto& control:controls) {
        if (!control.is_object() || !control.contains("component") || !control.at("component").is_string() ||
            !control.contains("id") || !control.at("id").is_string() ||
            !control.contains("field") || !control.at("field").is_string() ||
            !control.contains("kind") || !control.at("kind").is_string() ||
            !control.contains("label") || !control.at("label").is_string()) throw E_INVALIDARG;
        for (const auto& entry:control.items()) if (entry.key()!="id" && entry.key()!="component" &&
            entry.key()!="field" && entry.key()!="kind" && entry.key()!="label" &&
            entry.key()!="group" && entry.key()!="order" && entry.key()!="min" &&
            entry.key()!="max" && entry.key()!="step" && entry.key()!="options") throw E_INVALIDARG;
        const auto id=control.at("id").get<std::string>();
        const auto component=control.at("component").get<std::string>();
        const auto field=control.at("field").get<std::string>();
        if (!safeId(id) || id.size()>100 || !ids.insert(id).second ||
            !fields.insert(component+"/"+field).second || field.empty() || field.size()>128) throw E_INVALIDARG;
        const auto descriptor=std::find_if(componentDescriptors.begin(),componentDescriptors.end(),[&](const auto& entry){return component==entry.commandKey;});
        if (descriptor==componentDescriptors.end()) throw E_INVALIDARG;
        const auto label=control.at("label").get<std::string>();
        const auto group=control.value("group",std::string{});
        if (label.empty() || label.size()>256 || group.size()>256 ||
            (control.contains("order") && !control.at("order").is_number_integer())) throw E_INVALIDARG;
        (void)wide(label);if (!group.empty()) (void)wide(group);
        for (const auto* key:{"min","max","step"}) if (control.contains(key) &&
            (!control.at(key).is_number() || !std::isfinite(control.at(key).get<double>()))) throw E_INVALIDARG;
        if (control.contains("step") && control.at("step").get<double>()<=0) throw E_INVALIDARG;
        if (control.contains("min") && control.contains("max") &&
            control.at("min").get<double>()>control.at("max").get<double>()) throw E_INVALIDARG;
    }
}
inline void validateDescriptors(const Json& scripts,const std::set<ObjectId>& objects) {
    if (!scripts.is_array() || scripts.empty() || scripts.size()>maxScripts) throw E_INVALIDARG;
    std::set<std::string> scriptIds,controlIds;
    std::set<std::wstring> paths;
    std::set<ObjectId> objectOwners;std::set<unsigned> orders;
    std::size_t controlCount=0;
    for (const auto& script:scripts) {
        if (!script.is_object() || !safeId(script.at("id").get<std::string>()) || !scriptIds.insert(script.at("id").get<std::string>()).second ||
            !paths.insert(pathKey(script.at("path").get<std::string>())).second || !script.at("order").is_number_unsigned() ||
            !orders.insert(script.at("order").get<unsigned>()).second) throw E_INVALIDARG;
        if (script.contains("variableIds") || script.contains("editExposures")) throw E_INVALIDARG;
        const auto owned=ids(script.at("objectIds"));
        if (const auto contents=script.find(detailScenesKey);contents!=script.end()) {
            const auto entries=ids(*contents);
            if (entries.empty() || !std::ranges::includes(owned,entries)) throw E_INVALIDARG;
        }
        if (!imageVisuals(script).is_array() || imageVisuals(script).size()>stateLimits::objects) throw E_INVALIDARG;
        if (script.contains("componentControls")) {
            if (script.at("id")!="component" || pathKey(script.at("path").get<std::string>())!=pathKey("scripts/component.ascrt") ||
                !owned.empty() || !script.at("userControls").empty() ||
                !asset_common::options(script).empty()) throw E_INVALIDARG;
            validateComponentControls(componentControls(script));
        }
        for (const auto id:owned) if (!objects.contains(id) || !objectOwners.insert(id).second) throw E_INVALIDARG;
        const auto& controls=script.at("userControls");
        if (!controls.is_array() || (controlCount+=controls.size())>maxControls) throw E_INVALIDARG;
        if (script.contains("studioOptions")) throw E_INVALIDARG;
        for (const auto& control:controls) {
            if (!control.is_object() || !controlIds.insert(control.at("id").get<std::string>()).second) throw E_INVALIDARG;
            const auto& target=control.at("target");
            if (target.contains("objectId") && !owned.contains(target.at("objectId").get<ObjectId>())) throw E_INVALIDARG;
            if (!target.is_object() || target.size()!=1 || !target.contains("objectId")) throw E_INVALIDARG;
        }
    }
    if (objects!=objectOwners) throw E_INVALIDARG;
    asset_common::validateScripts(scripts,objects);
    for (const auto& script:scripts) {
        const auto menu=script.find("editMode");
        if (menu==script.end()) continue;
        if (const auto targets=menu->find("itemTooltipTargets");targets!=menu->end())
            for (const auto& pair:*targets)
                for (const auto* key:{"displayObjectId","textObjectId"})
                    if (!objects.contains(stateUnsigned(pair.at(key)))) throw E_INVALIDARG;
        if (menu->contains("specialActions")) for (const auto& action:edit_mode::detail::parseSpecialActions(menu->at("specialActions"))) {
            if (!objects.contains(action.targetObjectId) ||
                !std::ranges::all_of(action.menuObjects,[&](ObjectId id){return objects.contains(id);}))
                throw E_INVALIDARG;
        }
    }
}
inline Json readWorkspaceFromJson(const Json& metadata) {
    auto workspace=metadata.value(workspaceKey,Json(nullptr));
    if (!workspace.is_null()) {
        if (!workspace.is_object()) throw E_INVALIDARG;
        const auto version=workspace.value("version",0);
        if (version!=scriptFormatVersion) throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    return workspace;
}
inline Json readWorkspace(const ProbeState& scene) {
    if (scene.libraryMetadata.empty()) return nullptr;
    return readWorkspaceFromJson(Json::parse(scene.libraryMetadata));
}
inline void writeWorkspace(ProbeState& scene,const Json& workspace) {
    auto metadata=scene.libraryMetadata.empty()?Json{{"version",2},{"instances",Json::array()}}:Json::parse(scene.libraryMetadata);
    if (workspace.is_null()) metadata.erase(workspaceKey);else metadata[workspaceKey]=workspace;
    scene.libraryMetadata=metadata.dump();
}
inline void validateWorkspace(const ProbeState& scene,const Json& workspace) {
    if (!workspace.is_object() || workspace.value("version",0)!=scriptFormatVersion ||
        !safeId(workspace.at("assetId").get<std::string>())) throw E_INVALIDARG;
    std::set<ObjectId> objects;
    const auto registry=detail_scene::readRegistry(scene);
    for (const auto& object:scene.objects)
        if (object.id!=registry.root && object.id!=registry.backdrop && !objects.insert(object.id).second) throw E_INVALIDARG;
    validateDescriptors(workspace.at("scripts"),objects);
    std::set<std::string> scripts;
    for (const auto& script:workspace.at("scripts")) scripts.insert(script.at("id").get<std::string>());
    for (const auto& playlist:scene.audio.playlists) if (!scripts.contains(playlist.scriptId)) throw E_INVALIDARG;
    for (const auto& event:scene.audio.events) if (!objects.contains(event.objectId)) throw E_INVALIDARG;
    for (const auto& definition:scene.particleDefinitions)
        if (!scripts.contains(definition.scriptId)) throw E_INVALIDARG;
    for (const auto& binding:scene.eventBindings) if (!objects.contains(binding.objectId)) throw E_INVALIDARG;
}
inline void projectDetailSceneDeclarations(Json& scripts,const detail_scene::Registry& registry) {
    for (auto& script:scripts) {
        script.erase(detailScenesKey);
        const auto owned=ids(script.at("objectIds"));
        for (const auto content:registry.contents)
            if (owned.contains(content)) script[detailScenesKey].push_back(content);
    }
}
inline Json remapDescriptors(Json scripts,const std::map<ObjectId,ObjectId>& objects) {
    for (auto& script:scripts) {
        for (auto& id:script.at("objectIds")) id=objects.at(id.get<ObjectId>());
        if (script.contains(detailScenesKey))
            for (auto& id:script.at(detailScenesKey)) id=objects.at(id.get<ObjectId>());
        if (script.contains("commonOptions")) script["commonOptions"]=asset_common::remap(script.at("commonOptions"),objects);
        for (auto& control:script.at("userControls")) {
            auto& target=control.at("target");
            if (target.contains("objectId")) target["objectId"]=objects.at(target.at("objectId").get<ObjectId>());
        }
        if (script.contains("editMode")) {
            auto& declaration=script.at("editMode");
            auto& anchors=declaration.at("anchors");
            anchors.erase(std::remove_if(anchors.begin(),anchors.end(),
                [&](const Json& anchor){return !objects.contains(stateUnsigned(anchor));}),anchors.end());
            for (auto& anchor:anchors) anchor=objects.at(stateUnsigned(anchor));
            if (declaration.contains("publicObjects")) {
                auto& exposed=declaration.at("publicObjects");
                exposed.erase(std::remove_if(exposed.begin(),exposed.end(),
                    [&](const Json& entry){return !objects.contains(stateUnsigned(entry.at("objectId")));}),exposed.end());
                for (auto& entry:exposed) entry["objectId"]=objects.at(stateUnsigned(entry.at("objectId")));
            }
            if (const auto targets=declaration.find("itemTooltipTargets");targets!=declaration.end()) {
                for (auto pair=targets->begin();pair!=targets->end();) {
                    const auto display=objects.find(stateUnsigned(pair->at("displayObjectId")));
                    const auto text=objects.find(stateUnsigned(pair->at("textObjectId")));
                    if (display==objects.end() || text==objects.end()) pair=targets->erase(pair);
                    else {
                        (*pair)["displayObjectId"]=display->second;
                        (*pair)["textObjectId"]=text->second;
                        ++pair;
                    }
                }
                if (targets->empty()) declaration.erase(targets);
            }
            if (declaration.contains("specialActions")) {
                auto& actions=declaration.at("specialActions");
                auto remapped=Json::array();
                for (auto& action:actions) {
                    const auto target=objects.find(stateUnsigned(action.at("targetObjectId")));
                    if (target==objects.end()) continue;
                    action["targetObjectId"]=target->second;
                    auto& sources=action.at("menuObjects");
                    sources.erase(std::remove_if(sources.begin(),sources.end(),[&](const Json& source) {
                        return !objects.contains(stateUnsigned(source));
                    }),sources.end());
                    for (auto& source:sources) source=objects.at(stateUnsigned(source));
                    if (!sources.empty() || action.at("launchTarget").get<bool>())
                        remapped.push_back(std::move(action));
                }
                actions=std::move(remapped);
            }
        }
    }
    return scripts;
}
inline Json defaultDescriptors(const ProbeState& scene,const Json& controls=Json::array()) {
    Json objects=Json::array();
    const auto registry=detail_scene::readRegistry(scene);
    for (const auto& object:scene.objects)
        if (object.id!=registry.root && object.id!=registry.backdrop) objects.push_back(object.id);
    Json descriptor={{"id","main"},{"path","scripts/main.ascrt"},{"order",0u},{"objectIds",objects},
        {"userControls",controls}};
    auto scripts=Json::array({std::move(descriptor)});
    projectDetailSceneDeclarations(scripts,registry);
    return scripts;
}
} // namespace hud::asset_script
