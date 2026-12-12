#pragma once

#include "native/domains/assets/asset_common_options_runtime.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "edit_mode_scene_edits.hpp"
#include "edit_mode_prefab_conversion.hpp"
#include "native/domains/scene/object_duplicate_placement.hpp"
#include "object_group_edit.hpp"
#include "native/gallery_scene.hpp"
#include "object_order_edit.hpp"
#include "native/resource_layer_selections.hpp"
#include "scene_object_references.hpp"
#include "user_edit_bindings.hpp"
#include <functional>

namespace hud::edit_mode {

struct SceneScope {
    struct VerifiedCreationInstance { std::string id,assetId; };
    std::string sceneId;
    // Built from the verified live bindings, including declared placement
    // surfaces and other internal objects that may act as parents.
    std::map<ObjectId,std::string> owners;
    std::set<ObjectId> exposed;
    std::set<ObjectId> members;
    std::optional<VerifiedCreationInstance> verifiedCreationInstance;
};

struct PreparedGroupMember {
    std::string prefabId;
    SavedObject object;
    std::optional<ObjectId> hoverReceiver;
    std::optional<PreparedSlotItem> initialItem;
};

struct PreparedNode {
    SavedObject object;
    ObjectOrigin origin;
    std::optional<std::size_t> parent; // An earlier index in this prepared tree.
    std::optional<ImageVisualTransform> imageVisual;
    std::optional<ItemTooltipTargets> authoredTooltip; // Resolved by the destination asset, never by the clipboard.
    nlohmann::json galleryLayer{};
    std::optional<ObjectId> authoredHoverReceiver{}; // Resolved from the destination prefab.
    std::optional<PreparedGroupMember> groupMember{};
    ObjectId sourceObject{};
    bool managedGroupNode{};
};

struct Placement {
    std::string instanceId;
    std::optional<ObjectId> parent;
    Point localPoint;
    ObjectPosition position{ObjectPosition::Desktop};
    SortingLayer sortingLayer{SortingLayer::Desktop};
    bool behindDesktopIcons{};
    std::wstring monitorId;
    std::string creationScript;
};

inline bool setChildPlacementPoint(Placement& placement,const Object& parent) {
    Object pose=parent;
    pose.x=placement.localPoint.x;
    pose.y=placement.localPoint.y;
    const auto local=relativeTransform(pose,parent);
    placement.localPoint={local.x,local.y};
    return std::isfinite(local.x) && std::isfinite(local.y);
}

struct SceneChange {
    HRESULT code{E_FAIL};
    std::optional<ProbeState> candidate;
    std::set<ObjectId> affected;
    std::optional<ObjectId> selected;
    std::optional<std::set<ObjectId>> selection;
    std::string historyInteraction;
    std::function<void(HRESULT)> completion{};
    bool holdObjectEditor{};
    std::function<bool()> stillCurrent{};
    std::function<void(const std::wstring&)> imagePreparationFailed{};
    bool cutPlacement{};
    std::function<HRESULT(SceneChange&,const std::map<std::wstring,std::shared_ptr<const DecodedImage>>&)> finalizePreparedImages{};
    std::optional<PublicObjectGroupSession> groupSession;
};

template<class ObjectLookup>
ObjectId commandTarget(const ObjectGraph& graph,const SceneScope& scope,ObjectId id,const ObjectLookup& findObject) {
    auto owner=graph.parent(id);
    if (!owner || !scope.members.contains(id)) return id;
    auto member=id;
    const auto* parent=findObject(*owner);
    const auto* source=findObject(id);
    if (!parent || !source) return id;
    if (source->custom.item && source->componentEnabled(ComponentType::Item) &&
        slotItemEditExposure(*source) && parent->custom.slot && parent->componentEnabled(ComponentType::Slot)) {
        member=*owner;
        owner=graph.parent(member);
        if (!owner || !scope.members.contains(member)) return id;
        parent=findObject(*owner);
    } else if (!scope.exposed.contains(id)) return id;
    if (!parent || !scope.exposed.contains(*owner) || !directEditExposure(*parent) ||
        !parent->componentEnabled(ComponentType::ObjectGroup)) return id;
    const auto& grid=parent->custom.objectGroup;
    if (!grid || !grid->publicPrefab || grid->fixedCells || grid->templateId==member) return id;
    const auto matchesOwner=[&](ObjectId target) {
        const auto targetOwner=scope.owners.find(target),groupOwner=scope.owners.find(*owner);
        return targetOwner!=scope.owners.end() && groupOwner!=scope.owners.end() &&
            !groupOwner->second.empty() && targetOwner->second==groupOwner->second;
    };
    if (!matchesOwner(id) || !matchesOwner(member)) return id;
    return std::ranges::any_of(grid->cells,[=](const auto& cell) {return cell.second==member;})?*owner:id;
}

template<class ObjectLookup>
std::set<ObjectId> normalizeCommandTargets(const ObjectGraph& graph,const SceneScope& scope,
    const std::set<ObjectId>& ids,const ObjectLookup& findObject) {
    std::set<ObjectId> targets;
    for (const auto id:ids) targets.insert(commandTarget(graph,scope,id,findObject));
    return targets;
}

namespace scene_detail {
struct SceneIndex {
    ObjectGraph graph;
    std::map<ObjectId,const SavedObject*> objects;

    explicit SceneIndex(const ProbeState& scene) {
        for (const auto& object:scene.objects) {
            if (!graph.add(object.id)) throw E_INVALIDARG;
            objects.emplace(object.id,&object);
        }
        if (!graph.assignLinks(scene.links)) throw E_INVALIDARG;
    }

    const SavedObject* find(ObjectId id) const {
        const auto found=objects.find(id);
        return found==objects.end()?nullptr:found->second;
    }
};

inline const std::string& ownerFor(const SceneScope& scope,ObjectId id) {
    const auto found=scope.owners.find(id);
    if (found==scope.owners.end() || found->second.empty()) throw E_ACCESSDENIED;
    return found->second;
}

inline bool placementParentAdmitted(const ProbeState& scene,const SceneScope& scope,ObjectId id,std::string_view instance,
    const Json* metadata=nullptr) {
    const auto owner=scope.owners.find(id);
    if (owner!=scope.owners.end() && owner->second==instance) return true;
    // Detail-scene envelopes have structural ownership. Each attached object
    // still records and verifies its own source asset instance.
    return (metadata?detail_scene::readRegistry(*metadata):detail_scene::readRegistry(scene)).isContent(id);
}

inline void requireScope(std::string_view sceneId,const SceneScope& scope) {
    if (scope.sceneId.empty() || scope.sceneId!=sceneId)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
}

inline void requireScope(const ProbeState& scene,const SceneScope& scope) {
    requireScope(scene.sceneId,scope);
}

inline bool isExposed(const SceneScope& scope,const SavedObject& object) {
    return scope.exposed.contains(object.id) && directEditExposure(object);
}

inline void requireExposed(const SceneIndex& scene,const SceneScope& scope,ObjectId id) {
    const auto found=scene.objects.find(id);
    if (found==scene.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    ownerFor(scope,id);
    if (!isExposed(scope,*found->second)) throw E_ACCESSDENIED;
}

inline void requireAffectedChild(const SceneIndex& scene,const SceneScope& scope,
    const std::set<ObjectId>& affected,ObjectId id) {
    const auto parent=scene.graph.parent(id);
    if (!parent || !affected.contains(*parent) || ownerFor(scope,id)!=ownerFor(scope,*parent)) throw E_ACCESSDENIED;
    const auto& child=*scene.objects.at(id);
    if (directEditExposure(child)) {
        if (!scope.exposed.contains(id)) throw E_ACCESSDENIED;
        return;
    }
    // A public Slot can carry its own verified Item through a structural edit.
    const auto& slot=*scene.objects.at(*parent);
    if (!scope.members.contains(id) || !child.custom.item || !child.componentEnabled(ComponentType::Item) ||
        !slotItemEditExposure(child) || !slot.custom.slot || !slot.componentEnabled(ComponentType::Slot) ||
        !isExposed(scope,slot)) throw E_ACCESSDENIED;
}

struct GroupBoundary {
    std::optional<ObjectId> parent;
    std::wstring monitor;
    unsigned surface{};
    bool operator==(const GroupBoundary&) const=default;
};

template<class ObjectLookup>
GroupBoundary groupBoundary(const ObjectGraph& graph,const ObjectLookup& findObject,const TransformMap& world,
    const SceneScope* scope,ObjectId id) {
    const auto* found=findObject(id);
    if (!found) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    const auto& object=*found;
    if (scope) {
        if (!isExposed(*scope,object)) throw E_ACCESSDENIED;
        (void)ownerFor(*scope,id);
    }
    const auto parent=graph.parent(id);
    if (!directEditExposure(object) || !object.transform.leftClickAllowed ||
        (object.custom.slot && object.custom.slot->cell)) throw E_ACCESSDENIED;
    if (parent) {
        const auto* parentObject=findObject(*parent);
        if (!parentObject) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (const auto& grid=parentObject->custom.objectGroup;grid &&
            (grid->templateId==object.id || std::ranges::any_of(grid->cells,[&](const auto& cell) {
                return cell.second==object.id;
            }))) throw E_ACCESSDENIED;
        if (object.custom.item && object.componentEnabled(ComponentType::Item) &&
            parentObject->custom.slot && parentObject->componentEnabled(ComponentType::Slot)) throw E_ACCESSDENIED;
    }
    const auto& pose=world.at(id);
    return {parent,pose.monitorId,sceneSurface(pose)};
}

inline GroupBoundary groupBoundary(const SceneIndex& scene,const TransformMap& world,const SceneScope* scope,ObjectId id) {
    return groupBoundary(scene.graph,[&](ObjectId object) { return scene.objects.at(object); },world,scope,id);
}

inline TransformMap groupWorld(const SceneIndex& scene) {
    TransformMap local;
    for (const auto& [id,object]:scene.objects) local.emplace(id,object->transform);
    auto world=resolveTransforms(scene.graph,local);
    if (!world) throw E_INVALIDARG;
    return std::move(*world);
}

template<class ObjectLookup>
std::map<EditGroupId,GroupBoundary> groupBoundaries(const ObjectGraph& graph,const ObjectLookup& findObject,
    const TransformMap& world,const SceneScope* scope,const EditGroups& groups,const EditGroupIndex& index) {
    std::map<EditGroupId,GroupBoundary> boundaries;
    for (const auto& id:index.bottomUp()) {
        std::optional<GroupBoundary> boundary;
        for (const auto& member:groups.at(id).members) {
            const auto* object=std::get_if<ObjectId>(&member);
            auto next=object?groupBoundary(graph,findObject,world,scope,*object):boundaries.at(std::get<EditGroupId>(member));
            if (boundary && *boundary!=next) throw E_ACCESSDENIED;
            boundary=std::move(next);
        }
        boundaries.emplace(id,std::move(*boundary));
    }
    return boundaries;
}

template<class ObjectLookup>
void requireCommonGroupBoundary(const ObjectGraph& graph,const SceneScope& scope,
    const std::set<ObjectId>& ids,const ObjectLookup& findObject) {
    const std::vector<ObjectId> targets(ids.begin(),ids.end());
    const auto world=resolveTransformPaths(graph,targets,[&](ObjectId id,const Object*) -> std::optional<Object> {
        if (const auto* object=findObject(id)) return object->transform;
        return std::nullopt;
    });
    if (!world) throw E_INVALIDARG;
    std::optional<GroupBoundary> boundary;
    for (const auto id:ids) {
        auto next=groupBoundary(graph,findObject,*world,&scope,id);
        if (boundary && *boundary!=next) throw E_ACCESSDENIED;
        boundary=std::move(next);
    }
}

struct GroupingSelection {
    std::set<ObjectId> ids;
    std::set<GroupMember> units;
};

template<class ObjectLookup>
GroupingSelection groupableSelection(std::string_view sceneId,const SceneScope& scope,
    const EditGroups& groups,const EditGroupIndex& index,const ObjectGraph& graph,
    const std::set<ObjectId>& selected,const ObjectLookup& findObject) {
    requireScope(sceneId,scope);
    auto ids=normalizeCommandTargets(graph,scope,selected,findObject);
    auto units=selectedEditUnits(groups,index,ids);
    if (units.size()<2 || std::any_of(units.begin(),units.end(),[&](const auto& member){return index.parent(member).has_value();}))
        throw E_ACCESSDENIED;
    requireCommonGroupBoundary(graph,scope,ids,findObject);
    return {std::move(ids),std::move(units)};
}

inline GroupingSelection groupableSelection(const ProbeState& state,const SceneScope& scope,
    const EditGroups& groups,const std::set<ObjectId>& selected) {
    const SceneIndex scene(state);
    return groupableSelection(state.sceneId,scope,groups,EditGroupIndex(groups),scene.graph,selected,
        [&](ObjectId id) {return scene.find(id);});
}

// Prepared nodes originate in the typed public prefab constructor. Reject
// components that could carry private links even if a second caller is added.
inline bool publicPreparedObject(const SavedObject& object,bool groupRoot=false) {
    return directEditExposure(object) && object.disabledComponents.empty() && object.inputPolicyVersion==1 &&
        !object.basic.childSize && !object.basic.hoverSend && !object.basic.hoverReceive && !object.basic.animation &&
        !object.basic.audioPlayback && !object.basic.particlePlayback &&
        (groupRoot?object.custom.objectGroup==ObjectGroupComponent{}:!object.custom.objectGroup) &&
        !object.custom.slotPresentation && !object.custom.indicatorBar && !object.custom.clock &&
        (!object.basic.rectangle || !object.basic.rectangle->fillViewport) &&
        (!object.basic.clickAction || (!isObjectAction(*object.basic.clickAction) &&
            !isObjectActionPath(object.basic.clickAction->path))) &&
        (!object.custom.slot || !object.custom.slot->cell) &&
        (!object.custom.item || !object.custom.item->tooltip ||
            (!object.custom.item->tooltip->displayObjectId && !object.custom.item->tooltip->textObjectId));
}

inline void remapClonedObjectReferences(SavedObject& object,const std::map<ObjectId,ObjectId>& ids) {
    const auto remap=[&](ObjectId& id) {
        if (const auto found=ids.find(id);found!=ids.end()) id=found->second;
    };
    if (object.basic.clickAction) remapObjectAction(*object.basic.clickAction,ids,false);
    if (object.basic.childSize) remap(object.basic.childSize->childId);
    if (object.basic.hoverSend) for (auto& id:object.basic.hoverSend->targetIds) remap(id);
    if (object.custom.objectGroup) remapObjectGroupReferences(*object.custom.objectGroup,ids);
    if (object.custom.slotPresentation) SlotManager::remapSlotPresentationReferences(*object.custom.slotPresentation,ids);
    if (object.custom.slot) remapSlotItemSizeReference(*object.custom.slot,ids);
    if (object.custom.indicatorBar) remapIndicatorBarReferences(*object.custom.indicatorBar,ids);
    if (object.custom.item && object.custom.item->tooltip) remapItemTooltipReferences(*object.custom.item->tooltip,ids);
}

inline bool managedClipboardObject(const PreparedNode& node,const PreparedNode* parent) {
    const auto& object=node.object;
    if (!node.sourceObject || node.sourceObject!=object.id || node.groupMember || node.authoredHoverReceiver ||
        (parent && !parent->managedGroupNode)) return false;
    const auto& grid=object.custom.objectGroup;
    if (grid && (!grid->publicPrefab || grid->fixedCells || !object.componentEnabled(ComponentType::ObjectGroup))) return false;
    if (!parent && !grid) return false;
    return directEditExposure(object) || (parent && object.custom.item && object.componentEnabled(ComponentType::Item) &&
        slotItemEditExposure(object) && parent->object.custom.slot && parent->object.componentEnabled(ComponentType::Slot));
}

inline void prepareWithMembers(ProbeState& candidate,SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify,
    std::optional<Json> metadata={}) {
    std::set<ObjectId> expected;
    for (const auto& object:candidate.objects) expected.insert(object.id);
    if (const auto code=prepareSceneCandidate(candidate,{},nullptr,SceneInputPolicy::Normalize,encoding,std::move(metadata));FAILED(code))
        throw code;
    if (candidate.objects.size()!=expected.size() || std::any_of(candidate.objects.begin(),candidate.objects.end(),
        [&](const auto& object){return !expected.contains(object.id);})) throw E_ACCESSDENIED;
}

template<class Operation>
inline SceneChange attempt(Operation&& operation) {
    try { return operation(); }
    catch (HRESULT code) { return {code}; }
    catch (const std::bad_alloc&) { return {E_OUTOFMEMORY}; }
    catch (...) { return {E_INVALIDARG}; }
}
}

inline void validateGroupMembership(const ProbeState& scene,const SceneScope& scope,const EditGroups& groups) {
    if (groups.empty()) return;
    scene_detail::requireScope(scene,scope);
    const scene_detail::SceneIndex index(scene);
    (void)scene_detail::groupBoundaries(index.graph,[&](ObjectId id) { return index.objects.at(id); },
        scene_detail::groupWorld(index),&scope,groups,EditGroupIndex(groups));
}

inline void validateGroupStructure(const ProbeState& scene,const EditGroups& groups) {
    if (groups.empty()) return;
    const scene_detail::SceneIndex index(scene);
    (void)scene_detail::groupBoundaries(index.graph,[&](ObjectId id) { return index.objects.at(id); },
        scene_detail::groupWorld(index),nullptr,groups,EditGroupIndex(groups));
}

inline std::optional<ItemTooltipTargets> itemTooltipForPlacement(const InstancePolicy& policy,
    const detail_scene::Registry& details,const ObjectGraph& graph,std::optional<ObjectId> parent) {
    const auto detail=parent?detail_scene::contentAncestor(details,graph,*parent):std::nullopt;
    const auto& declared=detail?policy.declaration.detailSceneItemTooltip:policy.declaration.desktopItemTooltip;
    if (!declared) return {};
    if (detail) {
        const auto local=policy.detailTooltips.find(*detail);
        if (local!=policy.detailTooltips.end() &&
            detail_scene::contentAncestor(details,graph,local->second.display)==detail &&
            detail_scene::contentAncestor(details,graph,local->second.text)==detail) return local->second;
    }
    const auto targets=resolveItemTooltipTargets(*declared,[&](ObjectId stable) -> ObjectId {
        const auto runtime=policy.runtimeObjects.find(stable);
        return runtime!=policy.runtimeObjects.end() && graph.contains(runtime->second)?runtime->second:ObjectId{};
    });
    if (targets && detail && (detail_scene::contentAncestor(details,graph,targets->display)!=detail ||
        detail_scene::contentAncestor(details,graph,targets->text)!=detail)) return {};
    return targets;
}

inline std::optional<ItemTooltipTargets> prepareItemTooltipForPlacement(SavedObject& object,
    const InstancePolicy& policy,const ProbeState& scene,const ObjectGraph& graph,std::optional<ObjectId> parent) {
    if (!object.custom.item || (!policy.declaration.desktopItemTooltip && !policy.declaration.detailSceneItemTooltip)) return {};
    const auto targets=itemTooltipForPlacement(policy,detail_scene::readRegistry(scene),graph,parent);
    if (targets && !object.custom.item->tooltip) object.custom.item->tooltip=ItemTooltipOptions{true};
    return targets;
}

inline void bindAuthoredItemTooltips(ProbeState& scene,const std::map<ObjectId,ItemTooltipTargets>& targets) {
    if (targets.empty()) return;
    const scene_detail::SceneIndex index(scene);
    const auto isWithin=[&](ObjectId object,ObjectId root) {
        for (auto node=object;node;node=index.graph.parent(node).value_or(0))
            if (node==root) return true;
        return false;
    };
    for (auto& object:scene.objects) {
        const auto found=targets.find(object.id);
        if (found==targets.end() || !object.custom.item || !object.componentEnabled(ComponentType::Item)) continue;
        const auto [displayId,textId]=found->second;
        const auto text=index.objects.find(textId);
        if (!index.objects.contains(displayId) || text==index.objects.end() || !text->second->basic.text ||
            !text->second->componentEnabled(ComponentType::Text) || !isWithin(textId,displayId) ||
            isWithin(object.id,displayId)) continue;
        auto tooltip=object.custom.item->tooltip.value_or(ItemTooltipOptions{});
        tooltip.displayObjectId=displayId;
        tooltip.textObjectId=textId;
        object.custom.item->tooltip=tooltip;
    }
}

namespace scene_detail {
inline ObjectId placePrefabConversionIds(ObjectId id,PrefabConversionContent& content,ObjectId oldItem,ObjectId& nextId) {
    content.root.id=id;
    const auto itemId=content.item?(oldItem?oldItem:reserveObjectId(nextId)):ObjectId{};
    if (content.item) {
        auto& item=content.item->object;
        item.id=itemId;
        item.transform.position=content.root.transform.position;
        if (!oldItem && content.root.custom.slot && !content.root.custom.slot->itemSizeLink)
            initializeSlotItemLink(content.root,item);
    }
    if (content.root.custom.slot) {
        auto& link=content.root.custom.slot->itemSizeLink;
        if (!itemId) link.reset();
        else if (link) link->itemId=itemId;
        if (content.root.basic.childSize && content.root.basic.childSize->childId==oldItem)
            content.root.basic.childSize->childId=itemId;
    }
    return itemId;
}

class PrefabConversionScene {
public:
    PrefabConversionScene(const ProbeState& source,const SceneIndex& index,const SceneScope& scope,ObjectId id)
        : candidate(source), index(index), edits(readSceneEdits(source.libraryMetadata)),
          metadata(gallery_scene::metadata(source)), scope(scope), owner(ownerFor(scope,id)) {
        initializeSceneIdentity(candidate);
        for (std::size_t i=0;i<candidate.objects.size();++i) offsets.emplace(candidate.objects[i].id,i);
    }

    PrefabConversionContent content(ObjectId id) const {
        const auto& root=*index.objects.at(id);
        const auto& children=index.graph.children(id);
        requireOwned(id);
        PrefabConversionContent result{root,std::nullopt,gallery_scene::copyObjectLayer(metadata,root),{}};
        if (children.empty()) return result;
        if (children.size()!=1 || !root.custom.slot) throw E_ACCESSDENIED;
        const auto child=*children.begin();
        const auto& item=*index.objects.at(child);
        requireOwned(child);
        if (!item.custom.item || !item.componentEnabled(ComponentType::Item) || !slotItemEditExposure(item) ||
            !index.graph.children(child).empty()) throw E_ACCESSDENIED;
        result.item=PreparedSlotItem{edits.objects.at(child).source.prefabId,item};
        result.itemLayer=gallery_scene::copyObjectLayer(metadata,item);
        return result;
    }

    std::set<ObjectId> groupMembers(ObjectId id,const ObjectGroupComponent& group) const {
        requireOwned(id);
        std::set<ObjectId> roots{group.templateId};
        for (const auto& [_,member]:group.cells) roots.insert(member);
        const auto children=index.graph.children(id);
        if (!group.publicPrefab || !group.hoverLayout || group.fixedCells ||
            roots!=std::set<ObjectId>(children.begin(),children.end())) throw E_ACCESSDENIED;
        return roots;
    }

    void retire(const PrefabConversionContent& source) {
        removed.insert(source.root.id);
        if (source.item) removed.insert(source.item->object.id);
    }

    ObjectId place(ObjectId id,PrefabConversionContent content,const ObjectOrigin& origin,
        const PrefabConversionContent& source) {
        const auto oldItem=source.item?source.item->object.id:ObjectId{};
        if (oldItem) removed.insert(oldItem);
        const auto itemId=placePrefabConversionIds(id,content,oldItem,candidate.nextObjectId);
        if (content.item) {
            removed.erase(itemId);
            auto itemOrigin=oldItem?edits.objects.at(oldItem):origin;
            itemOrigin.source.prefabId=std::move(content.item->prefabId);
            auto& item=content.item->object;
            rememberImageSources(source,content.root,&item);
            replaceObject(std::move(item),std::move(itemOrigin),content.itemLayer);
            std::erase_if(candidate.links,[itemId](const auto& link) {return link.child==itemId;});
            candidate.links.push_back({id,itemId});
        } else rememberImageSources(source,content.root,nullptr);
        replaceObject(std::move(content.root),origin,content.rootLayer);
        return itemId;
    }

    SavedObject& get(ObjectId id) { return candidate.objects.at(offsets.at(id)); }

    void rememberWrappedImageSources(const PrefabConversionContent& source,ObjectId groupId) {
        const auto object=[&](ObjectId id) -> const SavedObject& {
            return *std::ranges::find(candidate.objects,id,&SavedObject::id);
        };
        const auto& group=*object(groupId).custom.objectGroup;
        const auto member=[&](ObjectId id) {
            const auto item=std::ranges::find(candidate.links,id,&ObjectLink::parent);
            rememberImageSources(source,object(id),item==candidate.links.end()?nullptr:&object(item->child));
        };
        member(group.templateId);
        for (const auto& [_,id]:group.cells) member(id);
    }

    void transferImageSelections(const ProbeState& before) {
        auto changed=affected;
        changed.insert(created.begin(),created.end());
        changed.insert(removed.begin(),removed.end());
        resource_layers::transferConvertedImageSelections(before,candidate,owner,changed,imageSources);
    }

    void useImageSelection(ObjectId destination,ObjectId source) {
        imageSources.erase(destination);
        const auto found=index.objects.find(source);
        const auto& image=get(destination).basic.image;
        if (found!=index.objects.end() && image && found->second->basic.image &&
            image->path==found->second->basic.image->path) imageSources.emplace(destination,source);
    }

    nlohmann::json captureImageSelection(ObjectId source) const {
        const auto layers=metadata.find(resource_layers::selectionKey);
        if (!source || layers==metadata.end()) return {};
        const auto instance=std::ranges::find_if(metadata.at("instances"),[&](const auto& row){return row.at("id")==owner;});
        const auto& assetId=edits.objects.at(source).source.assetId;
        std::optional<std::string> stable;
        if (instance!=metadata.at("instances").end())
            for (const auto& [key,id]:instance->at("elements").items())
                if (stateUnsigned(id)==source) {stable=key;break;}
        if (const auto* selection=resource_layers::imageSelectionForObject(*layers,owner,assetId,source,
            stable?&*stable:nullptr)) return {{"assetId",assetId},{"image",*selection}};
        return {};
    }

    void finish(const ProbeState& before,ObjectId id) {
        if (!removed.empty()) for (const auto& object:candidate.objects)
            if (!removed.contains(object.id) && referencesRemoval(object,removed)) throw E_ACCESSDENIED;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto workspace=asset_script::readWorkspace(before);
        if (!asset_script::objectRemovalReferences(workspace,removed).empty()) throw E_ACCESSDENIED;
#else
        (void)before;
#endif
        std::erase_if(candidate.objects,[&](const auto& object) {return removed.contains(object.id);});
        std::erase_if(candidate.links,[&](const auto& link) {return removed.contains(link.child) || removed.contains(link.parent);});
        for (const auto retired:removed) edits.objects.erase(retired);
        candidate.libraryMetadata=metadata.dump();
        writeSceneEdits(candidate,edits);
        if (candidate.selectedHighlight && removed.contains(*candidate.selectedHighlight)) candidate.selectedHighlight.reset();
        candidate.selectedId=id;
        reconcileSceneOwnership(candidate,removed);
    }

    ProbeState candidate;
    std::set<ObjectId> affected,created,removed;

private:
    void rememberImageSources(const PrefabConversionContent& source,const SavedObject& root,const SavedObject* item) {
        const auto transfer=[&](const SavedObject* object,const SavedObject* converted) {
            if (object && converted && object->basic.image && converted->basic.image &&
                object->basic.image->path==converted->basic.image->path)
                imageSources.insert_or_assign(converted->id,object->id);
        };
        const auto* oldItem=source.item?&source.item->object:nullptr;
        if (root.custom.slot) {
            if (source.root.custom.slot) transfer(&source.root,&root);
            transfer(source.root.custom.slot?oldItem:&source.root,item);
        } else transfer(source.root.custom.slot?oldItem:&source.root,&root);
    }

    void requireOwned(ObjectId id) const {
        const auto origin=edits.objects.find(id);
        if (!scope.members.contains(id) || ownerFor(scope,id)!=owner || origin==edits.objects.end() ||
            origin->second.instanceId!=owner) throw E_ACCESSDENIED;
    }

    void replaceObject(SavedObject object,ObjectOrigin origin,const nlohmann::json& layer) {
        if (!validOrigin(origin)) throw E_ACCESSDENIED;
        const auto id=object.id;
        if (const auto it=metadata.find(gallery_scene::metadataKey);it!=metadata.end()) {
            const auto key=std::to_string(id);
            it->at("images").erase(key);
            it->at("geometry").erase(key);
        }
        gallery_scene::assignObjectLayer(metadata,object,layer);
        edits.objects.insert_or_assign(id,std::move(origin));
        affected.insert(id);
        if (const auto found=offsets.find(id);found!=offsets.end()) candidate.objects[found->second]=std::move(object);
        else {
            if (candidate.objects.size()-removed.size()>=stateLimits::objects) throw E_BOUNDS;
            offsets.emplace(id,candidate.objects.size());
            candidate.objects.push_back(std::move(object));
            created.insert(id);
        }
    }

    const SceneIndex& index;
    SceneEdits edits;
    nlohmann::json metadata;
    const SceneScope& scope;
    std::string owner;
    std::map<ObjectId,std::size_t> offsets;
    std::map<ObjectId,ObjectId> imageSources;
};

}

namespace scene_detail {
struct GroupMemberConversion {
    PrefabConversionContent content;
    ObjectId rootImageSource{},itemImageSource{};
    bool independent{};
};

inline GroupMemberConversion planGroupMemberConversion(const PrefabConversionContent& original,
    const PrefabConversionContent& oldTemplate,const PrefabConversionContent& destination,
    const PublicObjectGroupBaseline& baseline,const ImageVisualMap& visuals,double surfaceScale) {
    auto source=original;
    const bool independent=source.item && source.item->object.id!=baseline.itemId;
    const auto itemLinkTarget=oldTemplate.item?
        std::optional(source.item?source.item->object.id:ObjectId{}):std::nullopt;
    source.root=applyPublicGroupDefaults(original.root,oldTemplate.root,true,itemLinkTarget);
    source.rootLayer=oldTemplate.rootLayer;
    if (source.item && oldTemplate.item) {
        source.item->object=applyPublicGroupDefaults(original.item->object,oldTemplate.item->object,false);
        source.itemLayer=oldTemplate.itemLayer;
    } else if (source.item) {
        source.itemLayer=public_group_edit::defaultGalleryChoice(std::move(source.itemLayer));
    } else if (oldTemplate.item && !destination.root.custom.slot) {
        // On conversion to a single object there is no longer a slot to leave empty.
        source.item=oldTemplate.item;
        source.itemLayer=oldTemplate.itemLayer;
    }
    if (source.item) rebasePublicGroupItemLink(source.root,source.item->object);
    auto converted=convertPrefabContent(source,destination,visuals,surfaceScale,true);
    const auto sourceItem=oldTemplate.item?oldTemplate.item->object.id:source.item?source.item->object.id:0;
    const bool oldSlot=source.root.custom.slot.has_value(),newSlot=converted.root.custom.slot.has_value();
    const auto rootImageSource=oldSlot==newSlot?oldTemplate.root.id:oldSlot?sourceItem:0;
    const auto itemImageSource=newSlot?(oldSlot?sourceItem:oldTemplate.root.id):0;
    converted.root.transform.active=true;
    public_group_edit::useMemberInput(converted.root.transform);
    if (converted.item) public_group_edit::useMemberInput(converted.item->object.transform);
    return {std::move(converted),rootImageSource,itemImageSource,independent};
}

inline void convertParkedGroupCells(PublicObjectGroupSession::Group& parked,const ObjectOrigin& target,
    const PrefabConversionContent& oldTemplate,const PrefabConversionContent& destination,
    const PublicObjectGroupBaseline& defaults,const ImageVisualMap& visuals,double surfaceScale,ObjectId& nextId,
    const nlohmann::json& rootImageSelection,const nlohmann::json& itemImageSelection) {
    using Member=PublicObjectGroupSession::Member;
    std::set<ObjectId> retired;
    const auto templateDefaults=std::make_shared<const PublicObjectGroupSession::TemplateDefaults>(defaults.member,defaults.item);
    for (auto& entry:parked.parked) {
        auto cell=*entry;
        const auto root=std::ranges::find_if(cell.members,[&](const auto& member){return member.object.id==cell.id;});
        const auto owned=[&](const auto& member) { return member.origin && member.origin->instanceId==target.instanceId; };
        if (root==cell.members.end() || !owned(*root) || cell.members.size()>2) throw E_ACCESSDENIED;
        const Member* item=nullptr;
        PrefabConversionContent original{root->object,std::nullopt,root->gallery,{}};
        if (cell.members.size()==2) {
            item=&cell.members[root==cell.members.begin()?1:0];
            if (!owned(*item) || !original.root.custom.slot || !item->object.custom.item ||
                !item->object.componentEnabled(ComponentType::Item) || !slotItemEditExposure(item->object) ||
                std::ranges::find(cell.links,ObjectLink{cell.id,item->object.id})==cell.links.end()) throw E_ACCESSDENIED;
            original.item.emplace(PreparedSlotItem{item->origin->source.prefabId,item->object});
            original.itemLayer=item->gallery;
        }
        auto cellVisuals=visuals;
        cellVisuals.insert(cell.imageVisuals.begin(),cell.imageVisuals.end());
        auto conversion=planGroupMemberConversion(original,oldTemplate,destination,cell.baseline,cellVisuals,surfaceScale);
        auto& converted=conversion.content;
        const auto itemId=placePrefabConversionIds(cell.id,converted,item?item->object.id:0,nextId);
        if (converted.item) rebasePublicGroupItemLink(converted.root,converted.item->object);
        const auto useImageSelection=[&](Member& member,ObjectId source) {
            const auto* configured=source==oldTemplate.root.id?&oldTemplate.root:
                oldTemplate.item && source==oldTemplate.item->object.id?&oldTemplate.item->object:nullptr;
            const auto& image=member.object.basic.image;
            const bool matching=source && image && (configured?configured->basic.image && configured->basic.image->path==image->path:
                item && item->object.id==source && item->object.basic.image && item->object.basic.image->path==image->path);
            if (!matching) member.resourceSelection={};
            else if (configured) member.resourceSelection=source==oldTemplate.root.id?rootImageSelection:itemImageSelection;
            else member.resourceSelection=item->resourceSelection;
            member.stableResourceOwner=matching && !configured && source==member.object.id?item->stableResourceOwner:nlohmann::json{};
        };
        auto nextRoot=*root;
        nextRoot.object=std::move(converted.root);
        nextRoot.gallery=std::move(converted.rootLayer);
        nextRoot.origin=target;
        useImageSelection(nextRoot,conversion.rootImageSource);
        std::optional<Member> nextItem;
        if (converted.item) {
            nextItem=item?*item:Member{};
            nextItem->object=std::move(converted.item->object);
            nextItem->gallery=std::move(converted.itemLayer);
            if (!nextItem->origin) {
                nextItem->origin=target;
                if (root->authored && !root->authored->script.empty())
                    nextItem->authored=PublicObjectGroupSession::AuthoredMember{root->authored->instanceId,{},root->authored->script};
            }
            nextItem->origin->source.prefabId=std::move(converted.item->prefabId);
            useImageSelection(*nextItem,conversion.itemImageSource);
        } else if (item) retired.insert(item->object.id);

        if (!itemId && item) {
            std::erase_if(cell.links,[&](const auto& link){return link.child==item->object.id;});
            std::erase_if(cell.particleEvents,[&](const auto& event){return event.objectId==item->object.id;});
            std::erase_if(cell.audioEvents,[&](const auto& event){return event.objectId==item->object.id;});
        } else if (itemId && !item) cell.links.push_back({cell.id,itemId});
        cell.members.clear();
        cell.members.push_back(std::move(nextRoot));
        if (nextItem) cell.members.push_back(std::move(*nextItem));
        cell.templateDefaults=templateDefaults;
        cell.baseline.member=defaults.member;
        cell.baseline.itemId=defaults.itemId && !conversion.independent?(itemId?itemId:missingPublicGroupItem):ObjectId{};
        cell.baseline.item=cell.baseline.itemId?defaults.item:std::string{};
        public_group_edit::refreshParkedCellResources(cell);
        entry=std::make_shared<const PublicObjectGroupSession::Cell>(std::move(cell));
    }
    parked.pendingDefaults.clear();
    if (!retired.empty()) for (const auto& entry:parked.parked) for (const auto& member:entry->members)
        if (referencesRemoval(member.object,retired)) throw E_ACCESSDENIED;
}

} // namespace scene_detail

inline SceneChange convertScenePrefab(const ProbeState& before,const SceneScope& scope,ObjectId id,
    ObjectOrigin target,PrefabConversionContent destination,std::optional<std::string> wrapMember={},
    std::optional<PrefabConversionContent> memberDestination={},bool replaceGroupMember=false,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify,PublicObjectGroupSession* groupSession=nullptr) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        const SceneIndex index(before);
        requireExposed(index,scope,id);
        if (target.instanceId!=ownerFor(scope,id)) throw E_ACCESSDENIED;
        const auto& root=*index.objects.at(id);
        const auto& group=root.custom.objectGroup;
        PrefabConversionScene edit(before,index,scope,id);
        std::shared_ptr<const PublicObjectGroupSession::Group> convertedParked;
        if (replaceGroupMember) {
            if (!group || !group->publicPrefab || wrapMember || memberDestination) throw E_ACCESSDENIED;
            if (group->publicPrefab->prefabId==target.source.prefabId) return {S_OK};
            (void)edit.groupMembers(id,*group);
            const auto& presentation=root.custom.slotPresentation;
            const auto surfaceScale=presentation && presentation->valid() && root.componentEnabled(ComponentType::ObjectGroup) &&
                root.componentEnabled(ComponentType::SlotPresentation)?std::max(1.0,presentation->itemScale):1.0;
            auto oldTemplate=edit.content(group->templateId);
            oldTemplate.rootLayer=public_group_edit::defaultGalleryChoice(std::move(oldTemplate.rootLayer));
            if (oldTemplate.item) oldTemplate.itemLayer=public_group_edit::defaultGalleryChoice(
                std::move(oldTemplate.itemLayer));
            auto convertedTemplate=convertPrefabContent(oldTemplate,destination,before.imageVisuals,surfaceScale,true);
            convertedTemplate.root.transform.active=false;
            public_group_edit::useMemberInput(convertedTemplate.root.transform);
            if (convertedTemplate.item) public_group_edit::useMemberInput(convertedTemplate.item->object.transform);
            const auto newTemplateItem=edit.place(group->templateId,std::move(convertedTemplate),target,oldTemplate);
            if (newTemplateItem) rebasePublicGroupItemLink(edit.get(group->templateId),edit.get(newTemplateItem));
            const auto memberBaseline=capturePublicGroupDefaults(edit.get(group->templateId),true);
            const auto itemBaseline=newTemplateItem?capturePublicGroupDefaults(edit.get(newTemplateItem),false):std::string{};
            auto updated=*group;
            auto& defaults=*updated.publicPrefab;
            defaults.prefabId=target.source.prefabId;
            for (const auto& [cell,member]:group->cells) {
                auto original=edit.content(member);
                auto& baseline=defaults.appliedDefaults.at(cell);
                auto converted=planGroupMemberConversion(original,oldTemplate,destination,baseline,before.imageVisuals,surfaceScale);
                if (converted.content.root.custom.slot) converted.content.root.custom.slot->cell=cell;
                const auto itemId=edit.place(member,std::move(converted.content),target,original);
                edit.useImageSelection(member,converted.rootImageSource);
                if (itemId) {
                    edit.useImageSelection(itemId,converted.itemImageSource);
                    rebasePublicGroupItemLink(edit.get(member),edit.get(itemId));
                }
                baseline.member=memberBaseline;
                baseline.itemId=newTemplateItem && !converted.independent?(itemId?itemId:missingPublicGroupItem):ObjectId{};
                baseline.item=baseline.itemId?itemBaseline:std::string{};
            }
            if (groupSession) {
                const auto previous=groupSession->groups.find(id);
                if (previous!=groupSession->groups.end() && !previous->second->parked.empty()) {
                    auto reserved=*previous->second;
                    convertParkedGroupCells(reserved,target,oldTemplate,destination,{memberBaseline,itemBaseline,newTemplateItem},
                        before.imageVisuals,surfaceScale,edit.candidate.nextObjectId,
                        edit.captureImageSelection(oldTemplate.root.id),
                        edit.captureImageSelection(oldTemplate.item?oldTemplate.item->object.id:0));
                    convertedParked=std::make_shared<const PublicObjectGroupSession::Group>(std::move(reserved));
                }
            }
            edit.get(id).custom.objectGroup=std::move(updated);
        } else if (group) {
            const auto members=edit.groupMembers(id,*group);
            auto source=edit.content(group->templateId);
            source.root.transform=composeTransform(root.transform,source.root.transform);
            source.root.transform.active=root.transform.active;
            source.root.transform.loadOrder=root.transform.loadOrder;
            source.root.transform.dragEnabled=root.transform.dragEnabled;
            source.root.transform.position=root.transform.position;
            source.root.transform.sortingLayer=root.transform.sortingLayer;
            for (const auto member:members) edit.retire(edit.content(member));
            edit.place(id,convertPrefabContent(source,std::move(destination),before.imageVisuals),target,source);
        } else {
            const auto source=edit.content(id);
            if (wrapMember) {
                if (!memberDestination || destination.root.custom.objectGroup!=ObjectGroupComponent{})
                    throw E_INVALIDARG;
                auto member=source;
                member.root.transform.x=member.root.transform.y=member.root.transform.rotation=0;
                member.root.transform.scale=1;
                member=convertPrefabContent(member,std::move(*memberDestination),before.imageVisuals);
                auto& pose=destination.root.transform;
                pose.x=source.root.transform.x;
                pose.y=source.root.transform.y;
                pose.scale=source.root.transform.scale;
                pose.rotation=source.root.transform.rotation;
                pose.active=source.root.transform.active;
                pose.position=source.root.transform.position;
                pose.sortingLayer=source.root.transform.sortingLayer;
                pose.behindDesktopIcons=source.root.transform.behindDesktopIcons;
                pose.monitorId=source.root.transform.monitorId;
                pose.loadOrder=source.root.transform.loadOrder;
                edit.place(id,std::move(destination),target,source);
                edit.finish(before,id);
                auto change=initializePublicObjectGroup(edit.candidate,id,std::move(*wrapMember),std::move(member.root),{},
                    target.source.revision,std::move(member.item),member.rootLayer,member.itemLayer,true);
                edit.created.merge(change.createdObjects);
                std::ranges::find(edit.candidate.objects,id,&SavedObject::id)->transform.dragEnabled=source.root.transform.dragEnabled;
                edit.rememberWrappedImageSources(source,id);
            } else edit.place(id,convertPrefabContent(source,std::move(destination),before.imageVisuals),target,source);
        }
        if (!wrapMember) edit.finish(before,id);
        if (replaceGroupMember) refreshConvertedPublicObjectGroup(edit.candidate,id);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto workspace=asset_script::readWorkspace(before);
        if (!workspace.is_null()) {
            const auto script=asset_script::objectOwner(workspace,id);
            if (script.empty()) throw E_ACCESSDENIED;
            asset_script::reconcileWorkspace(edit.candidate,&before,script);
        }
#endif
        edit.transferImageSelections(before);
        finalizeManagedOrders(before,edit.candidate);
        validateGroupStructure(edit.candidate,readSceneGroups(edit.candidate.libraryMetadata));
        prepareWithMembers(edit.candidate,encoding);
        edit.affected.insert(id);
        edit.affected.merge(edit.created);
        edit.affected.merge(edit.removed);
        SceneChange result{S_OK,std::move(edit.candidate),std::move(edit.affected),id,std::set<ObjectId>{id}};
        result.holdObjectEditor=true;
        if (convertedParked) groupSession->groups.at(id)=std::move(convertedParked);
        return result;
    });
}

inline SceneChange insertObjects(const ProbeState& before,const SceneScope& scope,
    std::span<const PreparedNode> nodes,const Placement& placement,const EditGroups& clipboardGroups={},
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        if (nodes.empty() || nodes.size()>stateLimits::objects ||
            before.objects.size()>stateLimits::objects-nodes.size() || nodes.front().parent) throw E_INVALIDARG;
        auto metadata=readEditableSceneMetadata(before.libraryMetadata);
        const auto& verified=scope.verifiedCreationInstance;
        if (placement.instanceId.empty()) throw E_ACCESSDENIED;
        if (verified) {
            if (verified->id!=placement.instanceId || std::ranges::none_of(metadata.at("instances"),[&](const auto& instance){
                return instance.at("id")==verified->id && instance.at("assetId")==verified->assetId;
            })) throw E_ACCESSDENIED;
        } else if (std::ranges::none_of(scope.owners,[&](const auto& owner){return owner.second==placement.instanceId;}))
            throw E_ACCESSDENIED;
        auto edits=readSceneEditsFromJson(metadata);
        std::optional<std::size_t> placementParentIndex;
        if (placement.parent) {
            if (!placementParentAdmitted(before,scope,*placement.parent,placement.instanceId,&metadata))
                throw E_ACCESSDENIED;
            const auto parent=std::ranges::find(before.objects,*placement.parent,&SavedObject::id);
            if (parent==before.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (parent->custom.objectGroup && parent->custom.objectGroup->hasAuthoredCells()) throw E_ACCESSDENIED;
            placementParentIndex=static_cast<std::size_t>(parent-before.objects.begin());
        }
        auto candidate=before;
        initializeSceneIdentity(candidate,&metadata);
        requireObjectIdCapacity(candidate.nextObjectId,nodes.size());
        std::vector<ObjectId> ids;
        ids.reserve(nodes.size());
        std::map<ObjectId,ObjectId> copiedObjects;
        for (const auto& node:nodes) {
            ids.push_back(reserveObjectId(candidate.nextObjectId));
            if (node.sourceObject && !copiedObjects.emplace(node.sourceObject,ids.back()).second) throw E_INVALIDARG;
        }
        std::set<ObjectId> roots;
        std::optional<ObjectId> changedPlacementSlot;
        std::map<ObjectId,ObjectId> groupMembers;
        std::map<ObjectId,ItemTooltipTargets> authoredTooltips;
        std::set<std::wstring> existingImages;
        std::set<ObjectId> hoverDisplayReceivers;
        std::set<ObjectId> existingObjects;
        for (const auto& object:before.objects) {
            existingObjects.insert(object.id);
            if (object.basic.image && !object.basic.image->path.empty())
                existingImages.insert(imageVisualIdentity(object.basic.image->path));
            if (object.basic.hoverReceive && object.basic.hoverReceive->kind==HoverReceiveKind::HoverDisplay)
                hoverDisplayReceivers.insert(object.id);
        }
        for (std::size_t index=0;index<nodes.size();++index) {
            const auto& node=nodes[index];
            if (!validOrigin(node.origin) || node.origin.instanceId!=placement.instanceId ||
                (verified && verified->assetId!=node.origin.source.assetId) ||
                (node.parent && *node.parent>=index)) throw E_INVALIDARG;
            const auto* parentNode=node.parent?&nodes[*node.parent]:nullptr;
            if (node.managedGroupNode) {
                if (!managedClipboardObject(node,parentNode) || (scope.owners.contains(node.sourceObject) &&
                    ownerFor(scope,node.sourceObject)!=placement.instanceId)) throw E_ACCESSDENIED;
            } else if (!publicPreparedObject(node.object,node.groupMember.has_value()) ||
                (parentNode && parentNode->managedGroupNode)) throw E_INVALIDARG;
            if (node.groupMember && (nodes.size()!=1 || node.origin.source.prefabId!="object-group" ||
                !publicPreparedObject(node.groupMember->object) || (node.groupMember->initialItem &&
                !publicPreparedObject(node.groupMember->initialItem->object)))) throw E_ACCESSDENIED;
            auto object=node.object;
            if (node.managedGroupNode) {
                const auto outsideOwner=[&](ObjectId id) {
                    if (!id || copiedObjects.contains(id)) return false;
                    const auto owner=scope.owners.find(id);
                    return !existingObjects.contains(id) || owner==scope.owners.end() || owner->second!=placement.instanceId;
                };
                if (removalReferenceMatching(object,outsideOwner)) throw E_ACCESSDENIED;
                if (const auto& grid=object.custom.objectGroup;grid && (!copiedObjects.contains(grid->templateId) ||
                    !std::ranges::all_of(grid->cells,[&](const auto& cell){return copiedObjects.contains(cell.second);})))
                    throw E_ACCESSDENIED;
                remapClonedObjectReferences(object,copiedObjects);
            }
            if (const auto receiver=node.authoredHoverReceiver) {
                if (!object.custom.slot || !object.basic.hoverFeedback || !hoverDisplayReceivers.contains(*receiver) ||
                    ownerFor(scope,*receiver)!=placement.instanceId) throw E_ACCESSDENIED;
                object.basic.hoverSend=HoverSendComponent{{*receiver}};
            }
            object.id=ids[index];
            if (!node.managedGroupNode || !node.parent) {
                object.transform.position=placement.position;
                object.transform.sortingLayer=placement.sortingLayer;
                object.transform.behindDesktopIcons=placement.behindDesktopIcons;
                object.transform.monitorId=placement.monitorId;
            }
            if (!node.parent) {
                object.transform.x=placement.localPoint.x+(index?node.object.transform.x:0);
                object.transform.y=placement.localPoint.y+(index?node.object.transform.y:0);
                roots.insert(object.id);
            }
            if (!node.parent || node.managedGroupNode)
                groupMembers.emplace(static_cast<ObjectId>(index+1),object.id);
            if (!validTransform(object.transform)) throw E_INVALIDARG;
            if (node.imageVisual) {
                if (!node.imageVisual->valid() || !object.basic.image || object.basic.image->path.empty()) throw E_INVALIDARG;
                const auto identity=imageVisualIdentity(object.basic.image->path);
                // Image adjustments belong to the scene's shared resource. A
                // paste cannot change the current value of another live object.
                if (!node.imageVisual->isDefault() && !existingImages.contains(identity))
                    candidate.imageVisuals.try_emplace(identity,*node.imageVisual);
            }
            const auto parent=node.parent?std::optional(ids.at(*node.parent)):placement.parent;
            if (parent) {
                candidate.links.push_back({*parent,object.id});
                if (object.custom.item && (!node.managedGroupNode || !node.parent)) {
                    const auto parentIndex=node.parent?before.objects.size()+*node.parent:*placementParentIndex;
                    auto& owner=candidate.objects.at(parentIndex);
                    if (owner.custom.slot) {
                        initializeSlotItemLink(owner,object);
                        if (!node.parent) changedPlacementSlot=owner.id;
                    }
                }
            }
            if (!edits.objects.emplace(object.id,node.origin).second) throw E_UNEXPECTED;
            if (node.authoredTooltip) {
                const auto& targets=*node.authoredTooltip;
                if (ownerFor(scope,targets.display)!=placement.instanceId || ownerFor(scope,targets.text)!=placement.instanceId)
                    throw E_ACCESSDENIED;
                authoredTooltips.emplace(object.id,targets);
            }
            candidate.objects.push_back(std::move(object));
        }
        if (!clipboardGroups.empty()) {
            const auto mapped=remapEditGroups(clipboardGroups,groupMembers);
            if (mapped.size()!=clipboardGroups.size()) throw E_INVALIDARG;
            std::map<EditGroupId,EditGroupId> fresh;
            for (const auto& [id,_]:mapped) fresh.emplace(id,newStateIdentity());
            for (const auto& [id,group]:mapped) {
                auto copy=group;
                for (auto& member:copy.members) if (auto* child=std::get_if<EditGroupId>(&member)) *child=fresh.at(*child);
                if (!edits.groups.emplace(fresh.at(id),std::move(copy)).second) throw E_UNEXPECTED;
            }
            validateGroupStructure(candidate,edits.groups);
        }
        bindAuthoredItemTooltips(candidate,authoredTooltips);
        writeSceneEdits(candidate,edits,&metadata);
        if (std::ranges::any_of(nodes,[](const auto& node){return !node.galleryLayer.empty();})) {
            for (std::size_t index=0;index<nodes.size();++index)
                gallery_scene::assignObjectLayer(metadata,candidate.objects[before.objects.size()+index],nodes[index].galleryLayer);
            candidate.libraryMetadata=metadata.dump();
        }
        std::set<ObjectId> affected(ids.begin(),ids.end());
        if (changedPlacementSlot) affected.insert(*changedPlacementSlot);
        bool metadataCurrent=true;
        if (nodes.front().groupMember) {
            const auto& member=*nodes.front().groupMember;
            if (const auto receiver=member.hoverReceiver;receiver &&
                (!member.object.custom.slot || !member.object.basic.hoverFeedback ||
                    !hoverDisplayReceivers.contains(*receiver) || ownerFor(scope,*receiver)!=placement.instanceId))
                throw E_ACCESSDENIED;
            auto groupChange=initializePublicObjectGroup(candidate,ids.front(),member.prefabId,member.object,
                member.hoverReceiver,{},member.initialItem);
            affected.merge(groupChange.createdObjects);
            metadataCurrent=false;
        }
        finalizeManagedOrders(before,candidate);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (const auto workspace=asset_script::readWorkspaceFromJson(metadata);!workspace.is_null()) {
            const auto assetId=workspace.at("assetId").get<std::string>();
            if (placement.creationScript.empty() || std::any_of(nodes.begin(),nodes.end(),[&](const auto& node){
                return node.origin.source.assetId!=assetId;
            })) throw E_ACCESSDENIED;
            asset_script::reconcileWorkspace(candidate,&before,placement.creationScript);
            metadataCurrent=false;
        }
#endif
        candidate.selectedId=ids.front();
        prepareWithMembers(candidate,encoding,metadataCurrent?std::make_optional(std::move(metadata)):std::nullopt);
        return {S_OK,std::move(candidate),std::move(affected),ids.front(),std::move(roots)};
    });
}

inline PreparedNode prepareCreationRecipeNode(const InstancePolicy& policy,const PrefabDefinition& recipe,
    const ProbeState& scene,const ObjectGraph& graph,const Placement& placement,bool english) {
    if (!menuCreationPrefab(policy.declaration,recipe)) throw E_ACCESSDENIED;
    const auto makeObject=[&](const PrefabDefinition& definition) {
        const auto* image=policy.managedImagePath(definition);
        if (definition.image && !image) throw HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        return instantiatePrefab(definition,0,image?*image:std::wstring{},english,policy.galleryDefaults.get());
    };
    auto object=makeObject(recipe);
    const auto receiver=preparePrefabHoverTarget(object,recipe,policy.runtimeObjects);
    const auto tooltip=prepareItemTooltipForPlacement(object,policy,scene,graph,placement.parent);
    std::optional<PreparedGroupMember> groupMember;
    if (recipe.objectGroup) {
        const auto& members=policy.declaration.prefabs;
        const auto member=std::ranges::find(members,recipe.objectGroup->defaultPrefab,&PrefabDefinition::id);
        if (member==members.end()) throw E_INVALIDARG;
        auto memberObject=makeObject(*member);
        const auto memberReceiver=preparePrefabHoverTarget(memberObject,*member,policy.runtimeObjects);
        groupMember=PreparedGroupMember{member->id,std::move(memberObject),memberReceiver};
    }
    return {std::move(object),{placement.instanceId,{policy.assetId,policy.revision,recipe.id}},
        std::nullopt,std::nullopt,tooltip,{},receiver,std::move(groupMember)};
}

inline std::set<ObjectId> outerEditSelection(const EditGroups& groups,const EditGroupIndex& index,
    const std::set<ObjectId>& selected) {
    std::set<GroupMember> units;
    for (const auto id:selected) units.insert(index.outer(id));
    std::set<ObjectId> result;
    for (const auto& unit:units) result.merge(index.leaves(groups,unit));
    return result;
}

// The clipboard and duplicate commands have a single instance context.
// Cutting moves existing objects and does not require a creation recipe.
inline bool singleInstanceTargets(const SceneScope& scope,const std::set<ObjectId>& targets,
    std::string_view instance,const std::map<ObjectId,ObjectOrigin>* sources=nullptr) {
    return !instance.empty() && !targets.empty() && std::ranges::all_of(targets,[&](ObjectId id) {
        const auto owner=scope.owners.find(id);
        if (!scope.exposed.contains(id) || owner==scope.owners.end() || owner->second!=instance) return false;
        if (!sources) return true;
        const auto origin=sources->find(id);
        return origin!=sources->end() && origin->second.instanceId==instance;
    });
}

inline std::set<ObjectId> duplicateSceneRoots(const ObjectGraph& graph,const std::set<ObjectId>& selected) {
    auto roots=selected;
    for (const auto id:selected)
        for (auto parent=graph.parent(id);parent;parent=graph.parent(*parent))
            if (selected.contains(*parent)) { roots.erase(id); break; }
    return roots;
}

inline bool allowsDuplicateSibling(const SavedObject& root,const SavedObject& parent) {
    return !(parent.custom.objectGroup && (parent.custom.objectGroup->publicPrefab ||
        parent.custom.objectGroup->fixedCells)) &&
        !(root.custom.slot && root.custom.slot->cell) &&
        !(root.custom.item && parent.custom.slot);
}

inline SceneChange duplicateObjects(const ProbeState& before,const SceneScope& scope,
    const std::set<ObjectId>& targets,ObjectId primary,const std::map<ObjectId,ObjectOrigin>& verifiedOrigins,
    [[maybe_unused]] const std::set<ObjectId>& studioDrafts,std::set<ObjectId>& copiedDrafts,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        auto metadata=readEditableSceneMetadata(before.libraryMetadata);
        auto edits=readSceneEditsFromJson(metadata);
        const SceneIndex scene(before);
        const auto find=[&](ObjectId id) {return scene.find(id);};
        const auto anchor=commandTarget(scene.graph,scope,primary,find);
        requireExposed(scene,scope,anchor);
        const auto& instance=ownerFor(scope,anchor);
        const auto requested=normalizeCommandTargets(scene.graph,scope,targets,find);
        const auto selected=outerEditSelection(edits.groups,EditGroupIndex(edits.groups),requested);
        if (!selected.contains(anchor)) throw E_INVALIDARG;
        for (const auto id:selected) requireExposed(scene,scope,id);
        const auto roots=duplicateSceneRoots(scene.graph,selected);
        const std::vector<ObjectId> rootIds(roots.begin(),roots.end());
        const auto world=resolveTransformPaths(scene.graph,rootIds,[&](ObjectId id,const Object*) -> std::optional<Object> {
            return scene.objects.at(id)->transform;
        });
        if (!world) throw E_INVALIDARG;
        std::set<ObjectId> originals;
        for (const auto id:roots) originals.merge(SlotManager::sceneSubtree(scene.graph,id));
        for (const auto id:roots) if (const auto parent=scene.graph.parent(id)) {
            const auto& parentObject=*scene.objects.at(*parent);
            const auto& root=*scene.objects.at(id);
            if (!placementParentAdmitted(before,scope,*parent,instance,&metadata) || !allowsDuplicateSibling(root,parentObject))
                throw E_ACCESSDENIED;
        }
        if (before.objects.size()>stateLimits::objects ||
            originals.size()>stateLimits::objects-before.objects.size()) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        auto candidate=before;
        initializeSceneIdentity(candidate,&metadata);
        requireObjectIdCapacity(candidate.nextObjectId,originals.size());
        std::map<ObjectId,ObjectId> copies;
        for (const auto& object:before.objects)
            if (originals.contains(object.id)) copies.emplace(object.id,reserveObjectId(candidate.nextObjectId));
        std::map<ObjectId,std::string> clonedOwners;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        std::set<ObjectId> newDrafts;
        const auto workspace=asset_script::readWorkspaceFromJson(metadata);
#endif
        const bool hasGallery=gallery_scene::hasLayer(before);
        std::set<ObjectId> affected;
        const auto remap=[&](ObjectId& id) {
            if (const auto found=copies.find(id);found!=copies.end()) id=found->second;
        };
        for (const auto& source:before.objects) {
            const auto found=copies.find(source.id);
            if (found==copies.end()) continue;
            if (ownerFor(scope,source.id)!=instance ||
                (source.custom.objectGroup && source.custom.objectGroup->fixedCells)) throw E_ACCESSDENIED;
            auto copy=source;
            copy.id=found->second;
            const auto parent=scene.graph.parent(source.id);
            if (roots.contains(source.id)) offsetDuplicateRoot(copy.transform,parent?&world->at(*parent):nullptr);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
            if (workspace.is_object()) {
                const auto script=asset_script::objectOwner(workspace,source.id);
                if (script.empty()) throw E_ACCESSDENIED;
                clonedOwners.emplace(copy.id,script);
            }
#endif
            if (const auto origin=verifiedOrigins.find(source.id);origin!=verifiedOrigins.end()) {
                if (origin->second.instanceId!=instance || !validOrigin(origin->second)) throw E_ACCESSDENIED;
                edits.objects.emplace(copy.id,origin->second);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
                if (studioDrafts.contains(source.id)) newDrafts.insert(copy.id);
#endif
            } else if (!clonedOwners.contains(copy.id) || directEditExposure(source)) throw E_ACCESSDENIED;
            remapClonedObjectReferences(copy,copies);
            if (hasGallery) gallery_scene::assignObjectLayer(metadata,copy,gallery_scene::copyObjectLayer(metadata,source));
            if (parent) {
                const auto parentCopy=copies.find(*parent);
                candidate.links.push_back({parentCopy==copies.end()?*parent:parentCopy->second,copy.id});
            }
            affected.insert(copy.id);
            candidate.objects.push_back(std::move(copy));
        }
        auto copiedGroups=remapEditGroups(edits.groups,copies);
        std::map<EditGroupId,EditGroupId> groupIds;
        for (const auto& [id,_]:copiedGroups) groupIds.emplace(id,newStateIdentity());
        for (auto& [id,group]:copiedGroups) {
            for (auto& member:group.members)
                if (auto* child=std::get_if<EditGroupId>(&member)) *child=groupIds.at(*child);
            if (!edits.groups.emplace(groupIds.at(id),std::move(group)).second) throw E_UNEXPECTED;
        }
        validateGroupStructure(candidate,edits.groups);
        if (writeSceneEditsToJson(metadata,edits) || hasGallery)
            candidate.libraryMetadata=encodeSceneEditsMetadata(metadata);
        const auto copyEvents=[&](const auto& source,auto& destination) {
            for (auto event:source) if (copies.contains(event.objectId)) {
                remap(event.objectId);
                destination.push_back(event);
            }
        };
        copyEvents(before.audio.events,candidate.audio.events);
        copyEvents(before.eventBindings,candidate.eventBindings);
        auto preparedMetadata=std::make_optional(std::move(metadata));
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (workspace.is_object()) {
            asset_script::reconcileWorkspace(candidate,&before,{},clonedOwners);
            asset_common::cloneTargets(candidate,copies);
            resource_layers::cloneAuthoredImageSelections(candidate,instance,
                workspace.at("assetId").get_ref<const std::string&>(),copies);
            preparedMetadata.reset();
        }
#endif
        finalizeManagedOrders(before,candidate);
        std::set<ObjectId> selection;
        for (const auto id:roots) selection.insert(copies.at(id));
        const auto selectedCopy=selection.contains(copies.at(anchor))?copies.at(anchor):*selection.begin();
        candidate.selectedId=selectedCopy;
        prepareWithMembers(candidate,encoding,std::move(preparedMetadata));
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        copiedDrafts=std::move(newDrafts);
#else
        copiedDrafts.clear();
#endif
        return {S_OK,std::move(candidate),std::move(affected),selectedCopy,std::move(selection)};
    });
}

inline SceneChange deleteObjects(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& targets,
    SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        auto metadata=std::make_optional(readEditableSceneMetadata(before.libraryMetadata));
        auto edits=readSceneEditsFromJson(*metadata);
        const SceneIndex scene(before);
        if (targets.empty()) throw E_INVALIDARG;
        const auto requested=normalizeCommandTargets(scene.graph,scope,targets,[&](ObjectId id) {return scene.find(id);});
        const auto roots=outerEditSelection(edits.groups,EditGroupIndex(edits.groups),requested);
        std::set<ObjectId> removed;
        for (const auto root:roots) {
            requireExposed(scene,scope,root);
            removed.merge(SlotManager::sceneSubtree(scene.graph,root));
        }
        for (const auto id:removed) {
            const auto& group=scene.objects.at(id)->custom.objectGroup;
            if (group && group->fixedCells) throw E_ACCESSDENIED;
        }
        for (const auto id:removed)
            if (const auto parent=scene.graph.parent(id);parent && removed.contains(*parent))
                requireAffectedChild(scene,scope,removed,id);
        for (const auto& object:before.objects)
            if (!removed.contains(object.id) && referencesRemoval(object,removed)) throw E_ACCESSDENIED;
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        const auto workspace=asset_script::readWorkspaceFromJson(*metadata);
        if (!asset_script::objectDeletionBlockers(workspace,removed).empty()) throw E_ACCESSDENIED;
#endif
        auto candidate=before;
        std::erase_if(candidate.objects,[&](const auto& object){return removed.contains(object.id);});
        std::erase_if(candidate.links,[&](const auto& link){return removed.contains(link.parent) || removed.contains(link.child);});
        if (removed.contains(candidate.selectedId)) candidate.selectedId=UINT64_MAX;
        if (candidate.selectedHighlight && removed.contains(*candidate.selectedHighlight)) candidate.selectedHighlight.reset();
        pruneSceneEdits(candidate,&*metadata);
        for (const auto id:removed) edits.objects.erase(id);
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        if (!workspace.is_null()) {
            asset_script::reconcileWorkspace(candidate,&before,{},{},removed);
            metadata.reset();
        }
#endif
        reconcileRemoval(candidate,edits,removed,metadata?&*metadata:nullptr);
        prepareWithMembers(candidate,encoding,std::move(metadata));
        return {S_OK,std::move(candidate),std::move(removed),{},std::set<ObjectId>{}};
    });
}

inline SceneChange deleteObjects(const ProbeState& before,const SceneScope& scope,ObjectId root) {
    return deleteObjects(before,scope,std::set<ObjectId>{root});
}

inline ObjectOrderPlan planReorder(const ProbeState& before,const SceneScope& scope,
    const std::set<ObjectId>& targets,ObjectReorderOperation operation) {
    using namespace scene_detail;
    requireScope(before,scope);
    if (before.libraryMetadata.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
    const auto metadata=before.libraryMetadata.empty()?Json::object():Json::parse(before.libraryMetadata);
    const auto edits=readSceneEditsFromJson(metadata);
    const SceneIndex scene(before);
    const EditGroupIndex groupIndex(edits.groups);
    const auto requested=normalizeCommandTargets(scene.graph,scope,targets,[&](ObjectId id) {return scene.find(id);});
    std::set<ObjectId> anchors;
    for (const auto id:requested) {
        requireExposed(scene,scope,id);
        auto anchor=id;
        for (auto parent=scene.graph.parent(anchor);parent && slotItemPaintPair(*scene.find(anchor),*scene.find(*parent));
            parent=scene.graph.parent(anchor)) anchor=*parent;
        anchors.insert(anchor);
    }
    const auto roots=outerEditSelection(edits.groups,groupIndex,anchors);
    for (const auto id:roots) {
        requireExposed(scene,scope,id);
        const auto& group=scene.objects.at(id)->custom.objectGroup;
        if (group && group->fixedCells) throw E_ACCESSDENIED;
    }
    const std::vector<ObjectId> ids(roots.begin(),roots.end());
    const auto details=detail_scene::readRegistry(metadata);
    auto result=object_order_detail::plan(before,scene.graph,details,edits.groups,groupIndex,ids,operation,
        details.root?&scope.exposed:nullptr);
    for (const auto id:result.affectedIds)
        if (!roots.contains(id)) requireAffectedChild(scene,scope,result.affectedIds,id);
    return result;
}

inline SceneChange reorder(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& targets,
    ObjectReorderOperation operation) {
    return scene_detail::attempt([&]() -> SceneChange {
        if (const auto code=validateSceneContent(before);FAILED(code)) throw code;
        auto plan=planReorder(before,scope,targets,operation);
        if (plan.orders.empty()) return {S_OK};
        auto candidate=before;
        for (auto& object:candidate.objects)
            if (const auto next=plan.orders.find(object.id);next!=plan.orders.end()) object.transform.loadOrder=next->second;
        if (const auto code=validateSceneCandidate(candidate);FAILED(code)) throw code;
        return {S_OK,std::move(candidate),std::move(plan.affectedIds),{}};
    });
}

inline SceneChange reorder(const ProbeState& before,const SceneScope& scope,ObjectId target,ObjectReorderOperation operation) {
    auto change=reorder(before,scope,std::set<ObjectId>{target},operation);
    if (change.candidate) change.selected=target;
    return change;
}

inline bool canGroupObjects(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& ids) {
    if (ids.size()<2) return false;
    try {
        (void)scene_detail::groupableSelection(before,scope,readSceneGroups(before.libraryMetadata),ids);
        return true;
    } catch (...) { return false; }
}

template<class ObjectLookup>
bool canGroupObjects(std::string_view sceneId,const SceneScope& scope,const EditGroups& groups,
    const EditGroupIndex& index,const ObjectGraph& graph,const std::set<ObjectId>& ids,const ObjectLookup& findObject) {
    if (ids.size()<2) return false;
    try {
        (void)scene_detail::groupableSelection(sceneId,scope,groups,index,graph,ids,findObject);
        return true;
    } catch (...) { return false; }
}

inline SceneChange groupObjects(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& ids) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        auto edits=readSceneEdits(before.libraryMetadata);
        auto selection=groupableSelection(before,scope,edits.groups,ids);
        const SceneIndex scene(before);
        EditGroup group;
        for (const auto& unit:selection.units) {
            group.members.push_back(unit);
            if (const auto* object=std::get_if<ObjectId>(&unit))
                group.dragEnabled|=scene.objects.at(*object)->transform.dragEnabled;
            else group.dragEnabled|=edits.groups.at(std::get<EditGroupId>(unit)).dragEnabled;
        }
        if (!edits.groups.emplace(newStateIdentity(),std::move(group)).second) throw E_UNEXPECTED;
        auto candidate=before;
        writeSceneEdits(candidate,edits);
        const bool fixedOrder=std::ranges::any_of(selection.ids,[&](ObjectId id) {
            const auto& grid=scene.objects.at(id)->custom.objectGroup;
            return grid && grid->fixedCells;
        });
        // A fixed grid can share the group's transform without moving its OIL block.
        if (fixedOrder) {
            if (const auto code=validateSceneCandidate(candidate);FAILED(code)) throw code;
            return {S_OK,std::move(candidate),selection.ids,{},std::move(selection.ids)};
        }
        const std::vector<ObjectId> leaves(selection.ids.begin(),selection.ids.end());
        auto ordered=reorderObjectUnits(candidate,leaves,std::nullopt);
        if (FAILED(ordered.code)) throw ordered.code;
        for (const auto id:ordered.affectedIds)
            if (!selection.ids.contains(id)) requireAffectedChild(scene,scope,ordered.affectedIds,id);
        if (const auto code=validateSceneCandidate(ordered.candidate);FAILED(code)) throw code;
        return {S_OK,std::move(ordered.candidate),std::move(ordered.affectedIds),{},std::move(selection.ids)};
    });
}

inline SceneChange ungroupObjects(const ProbeState& before,const SceneScope& scope,const EditGroupId& id,ObjectId anchor) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        auto edits=readSceneEdits(before.libraryMetadata);
        const EditGroupIndex index(edits.groups);
        if (!edits.groups.contains(id)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        requireScope(before,scope);
        const SceneIndex scene(before);
        const auto find=[&](ObjectId object) {return scene.find(object);};
        anchor=commandTarget(scene.graph,scope,anchor,find);
        if (index.parent(id) || index.outer(anchor)!=GroupMember{id}) throw E_ACCESSDENIED;
        auto affected=index.leaves(edits.groups,id);
        requireCommonGroupBoundary(scene.graph,scope,affected,find);
        GroupMember branch=anchor;
        for (auto owner=index.parent(branch);owner && *owner!=id;owner=index.parent(branch)) branch=*owner;
        auto selection=index.leaves(edits.groups,branch);
        auto candidate=before;
        edits.groups.erase(id);
        writeSceneEdits(candidate,edits);
        return {S_OK,std::move(candidate),std::move(affected),anchor,std::move(selection)};
    });
}

inline SceneChange setEditDragEnabled(const ProbeState& before,const SceneScope& scope,const std::set<ObjectId>& ids,bool enabled) {
    using namespace scene_detail;
    return attempt([&]() -> SceneChange {
        requireScope(before,scope);
        if (ids.empty()) throw E_INVALIDARG;
        auto edits=readSceneEdits(before.libraryMetadata);
        const EditGroupIndex index(edits.groups);
        const SceneIndex scene(before);
        const auto targets=normalizeCommandTargets(scene.graph,scope,ids,[&](ObjectId id) {return scene.find(id);});
        std::set<GroupMember> units;
        for (const auto id:targets) units.insert(index.outer(id));
        auto candidate=before;
        std::set<ObjectId> affected;
        std::set<ObjectId> objects;
        bool changedGroup=false;
        for (const auto& unit:units) {
            if (const auto* object=std::get_if<ObjectId>(&unit)) {
                requireExposed(scene,scope,*object);
                objects.insert(*object);
            } else {
                const auto& groupId=std::get<EditGroupId>(unit);
                auto members=index.leaves(edits.groups,unit);
                for (const auto id:members) requireExposed(scene,scope,id);
                auto& group=edits.groups.at(groupId);
                if (group.dragEnabled==enabled) continue;
                group.dragEnabled=enabled;
                changedGroup=true;
                affected.merge(members);
            }
        }
        for (auto& object:candidate.objects)
            if (objects.contains(object.id) && object.transform.dragEnabled!=enabled) {
                object.transform.dragEnabled=enabled;
                affected.insert(object.id);
            }
        if (affected.empty()) return {S_OK};
        if (changedGroup) writeSceneEdits(candidate,edits);
        return {S_OK,std::move(candidate),std::move(affected),{}};
    });
}
}
