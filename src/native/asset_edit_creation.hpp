#pragma once

#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/domains/editor/resize_geometry.hpp"

namespace hud::asset_edit {

struct StudioCreationScope {
    std::string assetId,instanceId,scriptId;
    unsigned revision{};
};

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
inline const nlohmann::json& studioCreationInstance(const nlohmann::json& metadata,std::string_view assetId) {
    const auto& instances=metadata.at("instances");
    if (!instances.is_array() || instances.size()!=1 ||
        instances.front().at("assetId").get_ref<const std::string&>()!=assetId ||
        instances.front().at("revision")!=40u || instances.front().at("devRevision")!="r1.dev.40")
        throw E_ACCESSDENIED;
    return instances.front();
}

inline std::optional<StudioCreationScope> studioCreationScope(const ProbeState& before,std::string_view requestedScript) {
    const auto workspace=asset_script::readWorkspace(before);
    if (workspace.is_null()) return {};
    asset_script::validateWorkspace(before,workspace);
    const auto assetId=workspace.at("assetId").get<std::string>();
    const auto metadata=nlohmann::json::parse(before.libraryMetadata);
    const auto& instance=studioCreationInstance(metadata,assetId);
    auto script=std::string(requestedScript);
    if (script.empty()) {
        const auto& scripts=workspace.at("scripts");
        const auto preferred=std::find_if(scripts.begin(),scripts.end(),[](const auto& candidate) {
            return candidate.at("id")=="main";
        });
        if (preferred!=scripts.end()) script="main";
        else {
            const nlohmann::json* first=nullptr;
            for (const auto& candidate:scripts) if (!candidate.contains("componentControls") &&
                (!first || candidate.at("order").get<unsigned>()<first->at("order").get<unsigned>())) first=&candidate;
            if (first) script=first->at("id").get<std::string>();
        }
    }
    const auto* owner=asset_script::descriptor(workspace,script);
    if (!owner || owner->contains("componentControls")) throw E_ACCESSDENIED;
    return StudioCreationScope{assetId,instance.at("id").get<std::string>(),std::move(script),40};
}

inline void recordStudioDraftOrigins(ProbeState& reconciled,const ProbeState& before,
    const std::set<ObjectId>& copiedDrafts={}) {
    const auto workspace=asset_script::readWorkspace(reconciled);
    if (workspace.is_null()) return;
    asset_script::validateWorkspace(reconciled,workspace);
    const auto assetId=workspace.at("assetId").get<std::string>();
    const auto metadata=nlohmann::json::parse(reconciled.libraryMetadata);
    const auto& instance=studioCreationInstance(metadata,assetId);
    const auto instanceId=instance.at("id").get<std::string>();
    std::set<ObjectId> previouslyExposed;
    for (const auto& object:before.objects) if (directEditExposure(object)) previouslyExposed.insert(object.id);
    std::map<ObjectId,std::string> declaredOrigins;
    for (const auto& script:workspace.at("scripts")) if (script.contains("editMode")) {
        for (const auto& row:script.at("editMode").value("publicObjects",nlohmann::json::array()))
            if (!declaredOrigins.emplace(stateUnsigned(row.at("objectId")),row.at("prefabId").get<std::string>()).second)
                throw E_INVALIDARG;
    }
    std::map<ObjectId,ObjectId> stableByRuntime;
    for (const auto& [stable,runtime]:instance.at("elements").items())
        if (!stableByRuntime.emplace(stateUnsigned(runtime),stateUnsigned(nlohmann::json(stable))).second) throw E_INVALIDARG;
    auto edits=edit_mode::readSceneEdits(reconciled.libraryMetadata);
    bool changed=false;
    for (const auto& object:reconciled.objects) {
        if (previouslyExposed.contains(object.id) || !directEditExposure(object) ||
            (edits.objects.contains(object.id) && !copiedDrafts.contains(object.id))) continue;
        if (asset_script::objectOwner(workspace,object.id).empty() || !stableByRuntime.contains(object.id)) throw E_ACCESSDENIED;
        const auto stable=stableByRuntime.at(object.id);
        const auto published=declaredOrigins.find(object.id);
        const auto prefabId=published!=declaredOrigins.end()?published->second:"object-"+std::to_string(stable);
        const edit_mode::ObjectOrigin origin{instanceId,{assetId,40,prefabId}};
        if (!edit_mode::validOrigin(origin)) throw E_ACCESSDENIED;
        edits.objects.insert_or_assign(object.id,origin);
        changed=true;
    }
    if (changed) edit_mode::writeSceneEdits(reconciled,edits);
}
#endif

struct SlotItemInsertion {
    edit_mode::PreparedNode node;
    edit_mode::Placement placement;
};

inline std::optional<SlotItemInsertion> prepareVerifiedSlotItem(const ProbeState& scene,
    const edit_mode::SceneScope& scope,const UserEditBindingPlan& plan,ObjectId contentSlotId,bool english) {
    if (scene.sceneId!=scope.sceneId || scene.sceneId!=plan.sceneId || !scope.exposed.contains(contentSlotId)) return {};
    const auto owner=scope.owners.find(contentSlotId),approved=plan.editModeOwners.find(contentSlotId);
    if (owner==scope.owners.end() || approved==plan.editModeOwners.end() || owner->second!=approved->second) return {};
    const auto policy=plan.editModePolicies.find(owner->second);
    if (policy==plan.editModePolicies.end() || !policy->second || policy->second->slotItemPrefabId.empty()) return {};
    const auto& instance=*policy->second;
    const auto slot=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& object) {return object.id==contentSlotId;});
    if (slot==scene.objects.end() || !slot->custom.slot || !slot->componentEnabled(ComponentType::Slot) || !directEditExposure(*slot))
        return {};
    for (const auto& edge:scene.links) if (edge.parent==contentSlotId) {
        const auto child=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& object) {return object.id==edge.child;});
        if (child!=scene.objects.end() && child->custom.item) return {};
    }
    edit_mode::Placement placement{owner->second,contentSlotId,{},slot->transform.position,slot->transform.sortingLayer,
        slot->transform.behindDesktopIcons,slot->transform.monitorId,instance.creationScript};
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
    const auto workspace=asset_script::readWorkspace(scene);
    if (!workspace.is_null()) {
        const auto script=asset_script::objectOwner(workspace,contentSlotId);
        if (script.empty()) return {};
        placement.creationScript=script;
    }
#endif
    const auto source=plan.editModeSources.find(contentSlotId);
    const auto* prefab=source!=plan.editModeSources.end() && source->second.instanceId==owner->second?
        plan.editorPrefabFor(contentSlotId):nullptr;
    auto item=prefab?edit_mode::prepareDefaultSlotItem(instance,*prefab,english):std::nullopt;
    if (!item) item=edit_mode::prepareBlankSlotItem(instance,english);
    if (!item) return {};
    if (item->object.basic.image && !item->object.basic.image->path.empty()) {
        constexpr double initialSlotFill=0.70;
        const auto& slotPose=slot->transform;
        auto& itemPose=item->object.transform;
        const auto size=resize_geometry::scaledSize({slotPose.width,slotPose.height},
            {itemPose.width,itemPose.height},initialSlotFill/itemPose.scale);
        if (!size) throw E_BOUNDS;
        setObjectSizeFields(itemPose,item->object.basic,size->first,size->second,false,false);
    }
    std::optional<edit_mode::ItemTooltipTargets> tooltip;
    if (instance.declaration.desktopItemTooltip || instance.declaration.detailSceneItemTooltip)
        tooltip=edit_mode::prepareItemTooltipForPlacement(item->object,instance,scene,
            edit_mode::scene_detail::SceneIndex(scene).graph,placement.parent);
    auto origin=edit_mode::ObjectOrigin{owner->second,{instance.assetId,instance.revision,std::move(item->prefabId)}};
    return SlotItemInsertion{{std::move(item->object),std::move(origin),std::nullopt,std::nullopt,tooltip},std::move(placement)};
}

} // namespace hud::asset_edit
