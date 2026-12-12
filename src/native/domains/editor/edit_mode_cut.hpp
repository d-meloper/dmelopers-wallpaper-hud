#pragma once

#include "edit_mode_scene.hpp"
#include "object_group_cut_session.hpp"
#include "native/domains/scene/slot_item_order.hpp"

namespace hud::edit_mode {

struct CutObjects {
    std::set<ObjectId> roots;
    ObjectId anchor{};
    std::set<ObjectId> exposedAtCapture;
};

inline bool cutContains(const ObjectGraph& graph,const CutObjects& cut,ObjectId id) {
    for (auto object=std::optional(id);object;object=graph.parent(*object))
        if (cut.roots.contains(*object)) return true;
    return false;
}

namespace cut_detail {

inline std::set<ObjectId> requireSource(const ProbeState& before,const SceneScope& scope,
    const scene_detail::SceneIndex& scene,const detail_scene::Registry& details,const CutObjects& cut,
    std::string_view instance) {
    using namespace scene_detail;
    requireScope(before,scope);
    if (instance.empty() || !cut.roots.contains(cut.anchor) || duplicateSceneRoots(scene.graph,cut.roots)!=cut.roots)
        throw E_ACCESSDENIED;
    const auto groups=readSceneGroups(before.libraryMetadata);
    if (duplicateSceneRoots(scene.graph,outerEditSelection(groups,EditGroupIndex(groups),cut.roots))!=cut.roots)
        throw E_ACCESSDENIED;
    const auto world=cut.roots.size()>1?groupWorld(scene):TransformMap{};
    const auto boundary=cut.roots.size()>1?std::optional(groupBoundary(scene,world,&scope,cut.anchor)):std::nullopt;
    std::set<ObjectId> affected;
    for (const auto id:cut.roots) {
        requireExposed(scene,scope,id);
        if (ownerFor(scope,id)!=instance || (boundary && groupBoundary(scene,world,&scope,id)!=*boundary))
            throw E_ACCESSDENIED;
        if (const auto parent=scene.graph.parent(id);parent &&
            (!placementParentAdmitted(before,scope,*parent,instance) ||
            !allowsDuplicateSibling(*scene.objects.at(id),*scene.objects.at(*parent)))) throw E_ACCESSDENIED;
        affected.merge(SlotManager::sceneSubtree(scene.graph,id));
    }
    for (const auto id:affected) {
        const auto& object=*scene.objects.at(id);
        if (!scope.members.contains(id) || ownerFor(scope,id)!=instance || details.isStructural(id) ||
            (object.custom.objectGroup && object.custom.objectGroup->fixedCells)) throw E_ACCESSDENIED;
        if (!cut.roots.contains(id)) requireAffectedChild(scene,scope,affected,id);
    }
    return affected;
}

inline void bindMovedItemTooltips(ProbeState& candidate,const SceneScope& scope,
    const ObjectGraph& previous,const ObjectGraph& next,const detail_scene::Registry& details,
    const std::set<ObjectId>& moved,const Placement& placement,const InstancePolicy& policy) {
    if (!policy.declaration.desktopItemTooltip && !policy.declaration.detailSceneItemTooltip) return;
    std::map<ObjectId,ItemTooltipTargets> authored;
    for (auto& object:candidate.objects) {
        if (!moved.contains(object.id) || !object.custom.item || !object.componentEnabled(ComponentType::Item) ||
            detail_scene::contentAncestor(details,previous,object.id)==detail_scene::contentAncestor(details,next,object.id)) continue;
        auto& settings=object.custom.item->tooltip;
        const auto old=itemTooltipForPlacement(policy,details,previous,previous.parent(object.id));
        if (!settings && old) continue;
        if (settings && (settings->displayObjectId || settings->textObjectId)) {
            if (!old || settings->displayObjectId!=old->display || settings->textObjectId!=old->text) continue;
        }
        const auto targets=itemTooltipForPlacement(policy,details,next,next.parent(object.id));
        if (!targets) {
            const auto& declared=detail_scene::contentAncestor(details,next,object.id)?
                policy.declaration.detailSceneItemTooltip:policy.declaration.desktopItemTooltip;
            if (declared) throw E_ACCESSDENIED;
            if (settings) { settings->displayObjectId=0; settings->textObjectId=0; }
            continue;
        }
        if (scene_detail::ownerFor(scope,targets->display)!=placement.instanceId ||
            scene_detail::ownerFor(scope,targets->text)!=placement.instanceId) throw E_ACCESSDENIED;
        if (!settings) settings=ItemTooltipOptions{true};
        authored.emplace(object.id,*targets);
    }
    bindAuthoredItemTooltips(candidate,authored);
    for (const auto& object:candidate.objects) {
        if (const auto target=authored.find(object.id);target!=authored.end()) {
            const auto& settings=*object.custom.item->tooltip;
            if (settings.displayObjectId!=target->second.display || settings.textObjectId!=target->second.text)
                throw E_ACCESSDENIED;
        }
    }
}

} // namespace cut_detail

inline CutObjects captureCutObjects(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& selected,
    ObjectId primary,std::string_view instance) {
    using namespace scene_detail;
    const SceneIndex scene(before);
    const auto find=[&](ObjectId id) {return scene.find(id);};
    const auto groups=readSceneGroups(before.libraryMetadata);
    auto targets=normalizeCommandTargets(scene.graph,scope,selected,find);
    targets=outerEditSelection(groups,EditGroupIndex(groups),targets);
    const auto commandPrimary=commandTarget(scene.graph,scope,primary,find);
    if (!targets.contains(commandPrimary)) throw E_ACCESSDENIED;
    CutObjects cut{duplicateSceneRoots(scene.graph,targets),commandPrimary};
    while (!cut.roots.contains(cut.anchor)) {
        const auto ancestor=scene.graph.parent(cut.anchor);
        if (!ancestor) throw E_ACCESSDENIED;
        cut.anchor=*ancestor;
    }
    const auto affected=cut_detail::requireSource(before,scope,scene,detail_scene::readRegistry(before),cut,instance);
    std::ranges::set_intersection(affected,scope.exposed,std::inserter(cut.exposedAtCapture,cut.exposedAtCapture.end()));
    return cut;
}

inline SceneChange placeCutObjects(const ProbeState& before,const SceneScope& scope,const CutObjects& cut,
    const Placement& placement,const InstancePolicy& policy,SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify,
    const PublicObjectGroupSession* groupSession=nullptr) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        const SceneIndex source(before);
        const auto details=detail_scene::readRegistry(before);
        // The current exposure projection belongs to the destination surface.
        // Revalidate the captured source against current ownership/membership
        // and its live component flags without widening that destination scope.
        auto sourceScope=scope;
        sourceScope.exposed.insert(cut.exposedAtCapture.begin(),cut.exposedAtCapture.end());
        auto moved=cut_detail::requireSource(before,sourceScope,source,details,cut,placement.instanceId);
        const auto world=groupWorld(source);
        const auto* parent=placement.parent?source.find(*placement.parent):nullptr;
        if (placement.parent && (!parent || moved.contains(*placement.parent) ||
            (details.isStructural(*placement.parent) && !details.isContent(*placement.parent)) ||
            !placementParentAdmitted(before,scope,*placement.parent,placement.instanceId) ||
            (parent->custom.objectGroup && (parent->custom.objectGroup->publicPrefab || parent->custom.objectGroup->fixedCells))))
            throw E_ACCESSDENIED;

        for (const auto root:cut.roots) {
            const auto oldParent=source.graph.parent(root);
            if (oldParent && oldParent!=placement.parent) {
                const auto& childSize=source.objects.at(*oldParent)->basic.childSize;
                if (childSize && childSize->childId==root) throw E_ACCESSDENIED;
            }
        }

        auto candidate=before;
        std::erase_if(candidate.links,[&](const ObjectLink& link) {return cut.roots.contains(link.child);});
        if (placement.parent) for (const auto id:cut.roots) candidate.links.push_back({*placement.parent,id});
        const SceneIndex destination(candidate);
        const auto display=sceneParentDisplayChanges(candidate.objects,source.graph,destination.graph,
            [](const SavedObject& object)->const Object& {return object.transform;});
        if (!display) throw E_INVALIDARG;
        const auto& anchor=world.at(cut.anchor);
        const auto* parentWorld=parent?&world.at(parent->id):nullptr;
        auto affected=moved;
        std::optional<ObjectId> slotItem;
        for (auto& object:candidate.objects) {
            if (!cut.roots.contains(object.id)) continue;
            auto& local=object.transform;
            const auto& previous=world.at(object.id);
            Point offset{previous.x-anchor.x,previous.y-anchor.y};
            if (parentWorld) {
                offset=unrotateScenePoint(offset,parentWorld->rotation);
                offset={offset.x/parentWorld->scale,offset.y/parentWorld->scale};
            }
            local.x=placement.localPoint.x+offset.x;
            local.y=placement.localPoint.y+offset.y;
            if (source.graph.parent(object.id)!=placement.parent) {
                const auto rebased=parentWorld?relativeTransform(previous,*parentWorld):previous;
                local.scale=rebased.scale;
                local.rotation=rebased.rotation;
            }
            if (!parent) local.monitorId=placement.monitorId;
            if (const auto change=display->find(object.id);change!=display->end()) applyParentDisplay(local,change->second);
            if (!validTransform(local)) throw E_INVALIDARG;
            if (parent && parent->custom.slot && object.custom.item) {
                if (slotItem) throw E_ACCESSDENIED;
                slotItem=object.id;
            }
        }
        if (slotItem) {
            const auto slot=std::ranges::find(candidate.objects,*placement.parent,&SavedObject::id);
            initializeSlotItemLink(*slot,*destination.objects.at(*slotItem));
            affected.insert(*placement.parent);
        }
        cut_detail::bindMovedItemTooltips(candidate,scope,source.graph,destination.graph,details,moved,placement,policy);
        validateGroupStructure(candidate,readSceneGroups(candidate.libraryMetadata));
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (const auto workspace=asset_script::readWorkspace(candidate);!workspace.is_null())
            asset_script::validateWorkspace(candidate,workspace);
#endif
        candidate.selectedId=cut.anchor;
        affected.merge(finalizeManagedOrders(before,candidate));
        prepareWithMembers(candidate,encoding);
        if (!std::ranges::equal(destination.graph.links(),candidate.links)) throw E_ACCESSDENIED;
        auto stagedGroupSession=groupSession?rebindCutParkedGroupTooltips(*groupSession,candidate,source.graph,
            destination.graph,details,moved,placement.instanceId,[&](ProbeState& scratch,const ObjectGraph& previous,
                const ObjectGraph& next,const std::set<ObjectId>& parked) {
                cut_detail::bindMovedItemTooltips(scratch,scope,previous,next,details,parked,placement,policy);
            }):std::nullopt;
        SceneChange change{S_OK,std::move(candidate),std::move(affected),cut.anchor,cut.roots};
        change.cutPlacement=true;
        change.groupSession=std::move(stagedGroupSession);
        return change;
    });
}

} // namespace hud::edit_mode
