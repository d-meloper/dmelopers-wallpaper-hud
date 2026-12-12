#pragma once

#include "native/domains/scene/slot_item_order.hpp"
#include "core/transforms.hpp"
#include "edit_mode_scene.hpp"

namespace hud::edit_mode {
inline SceneChange deleteSlotItem(const ProbeState& before,const SceneScope& scope,ObjectId slotId,ObjectId itemId,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        const SceneIndex scene(before);
        requireExposed(scene,scope,slotId);
        const auto& slot=*scene.objects.at(slotId);
        if (!slot.custom.slot || !slot.componentEnabled(ComponentType::Slot) || scene.graph.parent(itemId)!=slotId)
            throw E_ACCESSDENIED;
        requireAffectedChild(scene,scope,{slotId},itemId);
        const auto& item=*scene.objects.at(itemId);
        if (!scope.members.contains(itemId) || !item.custom.item || !item.componentEnabled(ComponentType::Item) ||
            !slotItemEditExposure(item) ||
            (item.custom.objectGroup && item.custom.objectGroup->fixedCells)) throw E_ACCESSDENIED;

        const auto& owner=ownerFor(scope,slotId);
        const auto children=scene.graph.children(itemId);
        for (const auto child:children)
            if (ownerFor(scope,child)!=owner) throw E_ACCESSDENIED;
        const std::set<ObjectId> removed{itemId};
        for (const auto& object:before.objects)
            if (object.id!=itemId && referencesRemoval(object,removed)) throw E_ACCESSDENIED;
        auto metadata=std::make_optional(readEditableSceneMetadata(before.libraryMetadata));
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto workspace=asset_script::readWorkspaceFromJson(*metadata);
        if (!asset_script::objectDeletionBlockers(workspace,removed).empty()) throw E_ACCESSDENIED;
#endif

        auto surviving=SlotManager::sceneSubtree(scene.graph,slotId);
        surviving.erase(itemId);
        const std::vector<ObjectId> targets(surviving.begin(),surviving.end());
        auto candidate=before;
        std::erase_if(candidate.objects,[&](const SavedObject& object){return object.id==itemId;});
        std::erase_if(candidate.links,[&](const ObjectLink& link){return link.child==itemId;});
        for (auto& link:candidate.links) if (link.parent==itemId) link.parent=slotId;
        const auto reparentedGraph=SceneIndex(candidate).graph;
        const auto display=sceneParentDisplayChanges(candidate.objects,scene.graph,reparentedGraph,
            [](const SavedObject& object) -> const Object& { return object.transform; });
        if (!display) throw E_INVALIDARG;

        TransformMap rebased;
        for (auto& object:candidate.objects) {
            const auto inherited=display->find(object.id);
            if (inherited==display->end()) continue;
            // The Item is already in Slot coordinates. Composing these two
            // local poses avoids cancelling the Slot origin in world space.
            const auto local=composeTransform(item.transform,object.transform);
            auto& pose=object.transform;
            pose.x=wholeObjectUnit(local.x);
            pose.y=wholeObjectUnit(local.y);
            pose.scale=local.scale;
            pose.rotation=wholeObjectUnit(local.rotation);
            applyParentDisplay(pose,inherited->second);
            if (!validTransform(pose)) throw E_INVALIDARG;
            rebased.emplace(object.id,pose);
        }

        candidate.selectedId=slotId;
        if (candidate.selectedHighlight==itemId) candidate.selectedHighlight.reset();
        pruneSceneEdits(candidate,&*metadata);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (!workspace.is_null()) {
            asset_script::reconcileWorkspace(candidate,&before,{},{},removed);
            metadata.reset();
        }
#endif
        auto* parsedMetadata=metadata?&*metadata:nullptr;
        reconcileRemoval(candidate,readSceneEdits(candidate.libraryMetadata,parsedMetadata),removed,parsedMetadata);
        prepareWithMembers(candidate,encoding,std::move(metadata));
        validateGroupStructure(candidate,readSceneGroups(candidate.libraryMetadata));

        const SceneIndex result(candidate);
        if (result.graph.links()!=reparentedGraph.links()) throw E_ACCESSDENIED;
        const auto resolved=resolveTransformPaths(result.graph,targets,[&](ObjectId id,const Object*) {
            return std::optional(result.objects.at(id)->transform);
        });
        if (!resolved) throw E_INVALIDARG;
        // Normalization may resolve managed layouts and Child Size. Reject a
        // candidate that moves or resizes any surviving object in this Slot.
        for (const auto id:targets) {
            const auto base=rebased.find(id);
            const auto& expected=base!=rebased.end()?base->second:scene.objects.at(id)->transform;
            const auto& actual=result.objects.at(id)->transform;
            const auto& pose=resolved->at(id);
            if (actual.x!=expected.x || actual.y!=expected.y || actual.scale!=expected.scale ||
                actual.rotation!=expected.rotation || actual.width!=expected.width || actual.height!=expected.height ||
                !std::isfinite(pose.width*pose.scale) || !std::isfinite(pose.height*pose.scale)) throw E_INVALIDARG;
        }

        std::set<ObjectId> affected{slotId,itemId};
        affected.insert(children.begin(),children.end());
        return {S_OK,std::move(candidate),std::move(affected),slotId,std::set<ObjectId>{slotId}};
    });
}
}
