#pragma once
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "edit_mode_prefab.hpp"
#include "edit_mode_scene_edits.hpp"
#include "native/gallery_scene.hpp"
#include "native/domains/scene/managed_object_order.hpp"
#include "object_group_defaults.hpp"
#include "object_group_session.hpp"
#include "native/resource_layer_selections.hpp"
#include "scene_object_references.hpp"
#include "user_edit_bindings.hpp"

namespace hud {
struct ObjectGroupEditResult {
    HRESULT code{E_INVALIDARG};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> createdObjects,removedObjects;
};
inline ObjectGroupEditResult configureObjectGroup(const ProbeState& before,ObjectId groupId,ObjectId templateId,
    unsigned countX,unsigned countY,double spaceX,double spaceY,bool templateAsObject=false) {
    ObjectGroupEditResult result;
    try {
        auto next=before;
        auto group=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& value){return value.id==groupId;});
        auto source=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& value){return value.id==templateId;});
        if (group==next.objects.end() || source==next.objects.end() || !group->custom.objectGroup)
            throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (templateAsObject && std::find(next.links.begin(),next.links.end(),ObjectLink{groupId,templateId})==next.links.end()) {
            result.message=L"일반 객체로 변환할 원본은 객체 묶음의 직접 자식이어야 합니다.";return result;
        }
        auto& config=*group->custom.objectGroup;
        if (config.hasAuthoredCells()) throw E_ACCESSDENIED;
        if (config.cells.empty()) for (const auto& link:next.links) if (link.parent==groupId) {
            const auto child=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& value){return value.id==link.child;});
            if (child!=next.objects.end()) if (const auto slot=child->custom.slot?&*child->custom.slot:nullptr;slot && slot->cell)
                if (!config.cells.emplace(*slot->cell,child->id).second) throw E_INVALIDARG;
        }
        if (templateAsObject) {
            if (source->custom.slot) {
                const auto ownership=std::find_if(next.links.begin(),next.links.end(),
                    [&](const auto& link){
                        if (link.parent!=source->id) return false;
                        const auto child=std::find_if(next.objects.begin(),next.objects.end(),
                            [&](const auto& object){return object.id==link.child;});
                        return child!=next.objects.end() && child->custom.item.has_value();
                    });
                if (ownership!=next.links.end()) {
                    ObjectGraph beforeGraph; TransformMap local;
                    for (const auto& object:next.objects) {
                        if (!beforeGraph.add(object.id)) throw E_INVALIDARG;
                        local.emplace(object.id,object.transform);
                    }
                    for (const auto& link:next.links) if (!beforeGraph.connect(link.parent,link.child)) throw E_INVALIDARG;
                    const auto world=resolveTransforms(beforeGraph,local); if (!world) throw E_INVALIDARG;
                    const auto item=std::find_if(next.objects.begin(),next.objects.end(),
                        [&](const auto& object){return object.id==ownership->child;});
                    if (item==next.objects.end()) throw E_INVALIDARG;
                    const auto active=item->transform.active;
                    item->transform=world->at(item->id);
                    item->transform.active=active;
                    if (source->basic.childSize && source->basic.childSize->childId==ownership->child)
                        source->basic.childSize->childId=0;
                    next.links.erase(ownership);
                }
            }
            source->custom.slot.reset();
        }
        config.countX=countX;config.countY=countY;config.spaceX=spaceX;config.spaceY=spaceY;
        config.templateId=templateId;
        std::vector<SceneObject> measuring;ObjectGraph graph;
        for (const auto& saved:next.objects) { measuring.push_back(restoreObject(saved));graph.add(saved.id); }
        for (const auto& link:next.links) if (!graph.connect(link.parent,link.child)) throw E_INVALIDARG;
        const auto size=objectGroupTemplateSize(measuring,graph,templateId);
        config.cellWidth=size.first;config.cellHeight=size.second;
        if (!config.valid() || std::uint64_t(countX)*countY>=stateLimits::objects) throw E_INVALIDARG;
        const auto hr=prepareSceneCandidate(next);if (FAILED(hr)) throw hr;
        std::set<ObjectId> oldIds,newIds;
        for (const auto& object:before.objects) oldIds.insert(object.id);
        for (const auto& object:next.objects) newIds.insert(object.id);
        for (const auto id:newIds) if (!oldIds.contains(id)) result.createdObjects.insert(id);
        for (const auto id:oldIds) if (!newIds.contains(id)) result.removedObjects.insert(id);
        result.candidate=std::move(next);result.code=S_OK;
        result.message=L"객체 묶음의 복제 원본과 grid를 적용했습니다.";
    } catch (HRESULT hr) { result.code=hr; }
    catch (...) { result.code=E_FAIL; }
    return result;
}


struct PublicObjectGroupChange {
    std::set<ObjectId> createdObjects,removedObjects;
    std::set<ObjectId> affectedObjects;
    std::set<ObjectId> restoredObjects;
    std::map<ObjectId,std::string> restoredScripts;

    void includeAffected(std::set<ObjectId>& destination) {
        destination.merge(createdObjects);
        destination.merge(removedObjects);
        destination.merge(affectedObjects);
    }
};

inline void reconcilePublicObjectGroupStructure(const ProbeState& before,ProbeState& candidate,ObjectId groupId,
    const PublicObjectGroupChange& change) {
    if (change.createdObjects.empty() && change.removedObjects.empty()) return;
    const auto workspace=asset_script::readWorkspace(before);
    if (!workspace.is_null()) {
        if (!asset_script::objectRemovalReferences(workspace,change.removedObjects).empty()) throw E_ACCESSDENIED;
        const auto script=asset_script::objectOwner(workspace,groupId);
        if (script.empty()) throw E_ACCESSDENIED;
        asset_script::reconcileWorkspace(candidate,&before,script,change.restoredScripts);
    }
    if (change.restoredObjects.empty()) finalizeManagedOrders(before,candidate);
    else {
        ProbeState order;
        order.objects=before.objects;
        for (const auto& object:candidate.objects)
            if (change.restoredObjects.contains(object.id)) order.objects.push_back(object);
        finalizeManagedOrders(order,candidate);
    }
}

namespace public_group_edit {
inline constexpr unsigned initialCountX=2,initialCountY=1;
inline constexpr double initialSpaceX=0,initialSpaceY=0;
inline void useMemberInput(Object& object) {
    object.leftClickAllowed=true;
    object.dragAllowed=false;
    object.rightClickAllowed=false;
    object.dragEnabled=false;
}

inline nlohmann::json defaultGalleryChoice(nlohmann::json layer) {
    if (!layer.is_object() || !layer.contains("image")) return {};
    layer.erase("geometry");
    auto& image=layer.at("image");
    image.erase("baseNineSlice");
    image.erase("appliedNineSlice");
    return layer;
}

inline void refreshParkedCellResources(PublicObjectGroupSession::Cell& cell) {
    ProbeState resources;
    auto gallery=nlohmann::json::object();
    for (const auto& member:cell.members) {
        resources.objects.push_back(member.object);
        gallery_scene::assignObjectLayer(gallery,member.object,member.gallery);
    }
    cell.paths=sceneResourcePaths(resources);
    appendPersonalGalleryUnderlayPaths(gallery,cell.paths);
}

template<class Lookup>
std::pair<double,double> measureTemplate(const ObjectGraph& graph,ObjectId source,Lookup&& objectFor) {
    std::vector<SceneObject> members;
    for (const auto id:SlotManager::sceneSubtree(graph,source)) members.push_back(restoreObject(objectFor(id)));
    return objectGroupTemplateSize(members,graph,source);
}

class Candidate {
public:
    Candidate(ProbeState& state,ObjectId groupId)
        : state_(state),groupId_(groupId),edits_(edit_mode::readSceneEdits(state.libraryMetadata)),
          metadata_(gallery_scene::metadata(state)) {
        initializeSceneIdentity(state_);
        for (std::size_t i=0;i<state_.objects.size();++i) {
            const auto id=state_.objects[i].id;
            if (!indices_.emplace(id,i).second || !graph_.add(id)) throw E_INVALIDARG;
        }
        for (const auto& link:state_.links)
            if (!graph_.connect(link.parent,link.child)) throw E_INVALIDARG;
        if (!get(groupId_).custom.objectGroup || !edits_.objects.contains(groupId_)) throw E_ACCESSDENIED;
        resourceOrigin_=edits_.objects.at(groupId_);
        config=*get(groupId_).custom.objectGroup;
    }

    Candidate(ProbeState& state,ObjectId groupId,const ObjectGraph& acceptedGraph,nlohmann::json metadata,
        std::optional<edit_mode::ObjectOrigin> resourceOrigin,const nlohmann::json* resourceInstance)
        : state_(state),groupId_(groupId),metadata_(std::move(metadata)),acceptedGraph_(&acceptedGraph),
          resourceOrigin_(std::move(resourceOrigin)),resourceInstance_(resourceInstance) {
        for (std::size_t i=0;i<state_.objects.size();++i) indices_.emplace(state_.objects[i].id,i);
        config=std::move(*get(groupId_).custom.objectGroup);
    }

    SavedObject& get(ObjectId id) { return state_.objects.at(indices_.at(id)); }

    ObjectId slotItem(ObjectId id) {
        if (!get(id).custom.slot) return {};
        for (const auto child:topology().children(id)) if (get(child).custom.item) return child;
        return {};
    }

    void requirePublicGroup() const {
        if (!config.publicPrefab || !config.templateId || !config.hoverLayout) throw E_ACCESSDENIED;
    }

    void deleteSubtree(ObjectId id) {
        const auto owned=SlotManager::sceneSubtree(graph_,id);
        change_.removedObjects.insert(owned.begin(),owned.end());
    }

    ObjectId append(SavedObject object,ObjectId parent,edit_mode::ObjectOrigin origin,
        const nlohmann::json& galleryLayer={}) {
        if (state_.objects.size()-change_.removedObjects.size()>=stateLimits::objects)
            throw E_BOUNDS;
        object.id=reserveObjectId(state_.nextObjectId);
        const auto id=object.id;
        applyParentDisplay(object.transform,parentDisplay(get(parent).transform));
        if (!graph_.add(id) || !graph_.connect(parent,id) ||
            !edits_.objects.emplace(id,std::move(origin)).second ||
            !indices_.emplace(id,state_.objects.size()).second) throw E_INVALIDARG;
        gallery_scene::assignObjectLayer(metadata_,object,galleryLayer);
        state_.objects.push_back(std::move(object));
        change_.createdObjects.insert(id);
        return id;
    }

    void installTemplate(std::string prefabId,SavedObject member,std::optional<ObjectId> receiver,
        std::optional<unsigned> memberRevision,std::optional<edit_mode::PreparedSlotItem> initialItem,
        const nlohmann::json& memberLayer={},const nlohmann::json& itemLayer={},bool conversion=false) {
        if (member.custom.objectGroup || (member.custom.item && member.custom.slot) || !directEditExposure(member))
            throw E_INVALIDARG;
        if (initialItem && (!member.custom.slot || !initialItem->object.custom.item ||
            initialItem->object.custom.slot || (!conversion && initialItem->object.basic.clickAction) ||
            !directEditExposure(initialItem->object))) throw E_INVALIDARG;
        auto origin=edits_.objects.at(groupId_);
        origin.source.prefabId=std::move(prefabId);
        if (memberRevision) origin.source.revision=*memberRevision;
        auto& settings=config.publicPrefab.emplace();
        settings.prefabId=origin.source.prefabId;
        if (!settings.valid()) throw E_INVALIDARG;
        if (member.custom.slot) member.custom.slot->cell.reset();
        if (receiver) member.basic.hoverSend=HoverSendComponent{{*receiver}};
        member.transform.active=false;
        useMemberInput(member.transform);
        config.templateId=append(std::move(member),groupId_,origin,memberLayer);
        if (initialItem) {
            origin.source.prefabId=std::move(initialItem->prefabId);
            if (!edit_mode::validOrigin(origin)) throw E_INVALIDARG;
            useMemberInput(initialItem->object.transform);
            const auto previousItem=initialItem->object.id;
            const auto itemId=append(std::move(initialItem->object),config.templateId,std::move(origin),itemLayer);
            auto& configured=get(config.templateId);
            if (auto& link=configured.custom.slot->itemSizeLink) link->itemId=itemId;
            else if (!conversion || !previousItem) initializeSlotItemLink(configured,get(itemId));
            if (previousItem && configured.basic.childSize && configured.basic.childSize->childId==previousItem)
                configured.basic.childSize->childId=itemId;
        }
        config.hoverLayout=ObjectGroupComponent::publicHoverLayout;
        auto& root=get(groupId_).transform;
        root.leftClickAllowed=true;
        root.dragAllowed=true;
        root.rightClickAllowed=true;
    }

    ObjectId cloneItem(ObjectId source,ObjectId slot) {
        auto copy=get(source);
        if (!copy.custom.item || !edits_.objects.contains(source)) throw E_INVALIDARG;
        useMemberInput(copy.transform);
        auto layer=defaultGalleryChoice(gallery_scene::copyObjectLayer(metadata_,copy));
        const auto id=append(std::move(copy),slot,edits_.objects.at(source),layer);
        imageSources_.emplace(id,source);
        return id;
    }

    ObjectId addCell(SlotGridCell cell) {
        auto copy=get(config.templateId);
        const auto sourceItem=slotItem(config.templateId);
        copy.transform.active=true;
        useMemberInput(copy.transform);
        if (copy.custom.slot) copy.custom.slot->cell=cell;
        if (copy.basic.childSize) copy.basic.childSize->childId=0;
        auto origin=edits_.objects.at(config.templateId);
        origin.source.prefabId=config.publicPrefab->prefabId;
        const auto id=append(copy,groupId_,origin,defaultGalleryChoice(gallery_scene::copyObjectLayer(metadata_,copy)));
        imageSources_.emplace(id,config.templateId);
        PublicObjectGroupBaseline baseline;
        if (sourceItem) {
            const auto item=cloneItem(sourceItem,id);
            auto& installed=get(id);
            if (installed.custom.slot->itemSizeLink) installed.custom.slot->itemSizeLink->itemId=item;
            if (installed.basic.childSize && copy.basic.childSize &&
                get(config.templateId).basic.childSize->childId==sourceItem) installed.basic.childSize->childId=item;
            baseline.itemId=item;
            baseline.item=capturePublicGroupDefaults(get(item),false);
        }
        baseline.member=capturePublicGroupDefaults(get(id),true);
        config.cells.emplace(cell,id);
        config.publicPrefab->appliedDefaults.emplace(cell,std::move(baseline));
        return id;
    }

    void measureTemplate() {
        std::tie(config.cellWidth,config.cellHeight)=public_group_edit::measureTemplate(topology(),config.templateId,
            [this](ObjectId id) -> const SavedObject& { return get(id); });
    }

    void resize(unsigned countX,unsigned countY,double spaceX,double spaceY,PublicObjectGroupSession* session=nullptr) {
        const auto shapeChanged=config.countX!=countX || config.countY!=countY;
        config.countX=countX;config.countY=countY;config.spaceX=spaceX;config.spaceY=spaceY;
        config.normalizePublicHighlight();
        measureTemplate();
        if (!config.valid() || std::uint64_t(countX)*countY>=stateLimits::objects ||
            !objectGroupCellBounds(config)) throw E_BOUNDS;
        if (session && shapeChanged) {
            resizeSessionGrid(*session);
            return;
        }
        for (auto it=config.cells.begin();it!=config.cells.end();) {
            if (it->first.x<countX && it->first.y<countY) { ++it; continue; }
            deleteSubtree(it->second);
            config.publicPrefab->appliedDefaults.erase(it->first);
            it=config.cells.erase(it);
        }
        for (unsigned y=0;y<countY;++y) for (unsigned x=0;x<countX;++x) {
            const SlotGridCell cell{x,y};
            if (!config.cells.contains(cell)) addCell(cell);
        }
    }

    void refreshGalleryChoice(const SavedObject& updated,const SavedObject& defaults) {
        if (const auto layer=metadata_.find(gallery_scene::metadataKey);layer!=metadata_.end()) {
            const auto key=std::to_string(updated.id);
            auto choice=defaultGalleryChoice(gallery_scene::copyObjectLayer(metadata_,defaults));
            layer->at("geometry").erase(key);
            layer->at("images").erase(key);
            gallery_scene::assignObjectLayer(metadata_,updated,choice);
        }
    }

    void refreshDefaultMember(ObjectId id,const SavedObject& defaults,bool member,
        std::optional<ObjectId> itemLinkTarget={}) {
        auto& object=get(id);
        auto updated=applyPublicGroupDefaults(object,defaults,member,itemLinkTarget);
        if (const auto actualItem=slotItem(id)) rebasePublicGroupItemLink(updated,get(actualItem));
        refreshGalleryChoice(updated,defaults);
        imageSources_.insert_or_assign(id,defaults.id);
        if (sameSavedObject(object,updated)) return;
        object=std::move(updated);
        change_.affectedObjects.insert(id);
    }

    bool reset(bool allowStructure=true,const std::set<ObjectId>* only=nullptr) {
        const auto configured=get(config.templateId);
        const auto configuredItem=slotItem(config.templateId);
        const auto configuredItemObject=configuredItem?std::optional(get(configuredItem)):std::nullopt;
        const auto configuredMemberBaseline=capturePublicGroupDefaults(configured,true);
        const auto configuredItemBaseline=configuredItemObject?
            capturePublicGroupDefaults(*configuredItemObject,false):std::string{};
        for (const auto& [cell,id]:config.cells) {
            if (only && !only->contains(id)) continue;
            auto& baseline=config.publicPrefab->appliedDefaults.at(cell);
            const auto actualItem=slotItem(id);
            std::optional<ObjectId> itemLinkTarget;
            if (configuredItemObject) {
                itemLinkTarget=actualItem;
                if (actualItem) {
                    refreshDefaultMember(actualItem,*configuredItemObject,false);
                } else if (!baseline.itemId) {
                    if (!allowStructure) return false;
                    const auto item=cloneItem(configuredItem,id);
                    itemLinkTarget=item;
                    baseline.itemId=item;
                }
                if (baseline.itemId) baseline.item=configuredItemBaseline;
            } else if (actualItem && baseline.itemId==actualItem && topology().children(actualItem).empty()) {
                if (!allowStructure) return false;
                deleteSubtree(actualItem);
                itemLinkTarget=ObjectId{};
                baseline.itemId=0;
                baseline.item.clear();
            }
            refreshDefaultMember(id,configured,true,itemLinkTarget);
            baseline.member=configuredMemberBaseline;
        }
        measureTemplate();
        return true;
    }

    void placeExistingCells() {
        if (!objectGroupCellBounds(config)) throw E_INVALIDARG;
        for (const auto& [cell,id]:config.cells) {
            auto& pose=get(id).transform;
            const auto [x,y]=objectGroupCellCenter(config,cell.x,cell.y);
            if (pose.x!=x || pose.y!=y) change_.affectedObjects.insert(id);
            pose.x=x;
            pose.y=y;
        }
        get(groupId_).custom.objectGroup=std::move(config);
    }

    void transferDefaultImageSelections() {
        if (!metadata_.contains(resource_layers::selectionKey) || !resourceOrigin_ ||
            (imageSources_.empty() && change_.removedObjects.empty())) return;
        const auto& owner=*resourceOrigin_;
        const auto* instance=resourceInstance_;
        if (const auto rows=metadata_.find("instances");!instance && rows!=metadata_.end()) {
            const auto found=std::ranges::find_if(*rows,[&](const auto& row){return row.at("id")==owner.instanceId;});
            if (found!=rows->end()) instance=&*found;
        }
        if (instance && instance->at("assetId")!=owner.source.assetId) throw E_ACCESSDENIED;
        auto targets=change_.removedObjects;
        for (const auto& [id,_]:imageSources_) targets.insert(id);
        const auto foreign=foreignImageTargets(edits_.objects);
        // A moved Item keeps its original package owner. Its shared image bytes
        // follow the group, while a previous selection from its own package expires.
        resource_layers::clearResourceImageSelections(metadata_,foreign);
        for (const auto id:foreign) {imageSources_.erase(id);targets.erase(id);}
        if (const auto layers=metadata_.find(resource_layers::selectionKey);layers!=metadata_.end() && !targets.empty())
            resource_layers::transferImageSelections(*layers,metadata_,instance,instance,
                owner.instanceId,owner.source.assetId,targets,imageSources_);
    }

    std::set<ObjectId> foreignImageTargets(const std::map<ObjectId,edit_mode::ObjectOrigin>& origins) const {
        std::set<ObjectId> targets;
        if (!resourceOrigin_) return targets;
        for (const auto& [id,_]:imageSources_) {
            if (const auto owner=origins.find(id);owner!=origins.end() &&
                (owner->second.instanceId!=resourceOrigin_->instanceId ||
                    owner->second.source.assetId!=resourceOrigin_->source.assetId)) targets.insert(id);
        }
        return targets;
    }

    const nlohmann::json& resourceMetadata() const { return metadata_; }
    const std::set<ObjectId>& affectedObjects() const { return change_.affectedObjects; }

    PublicObjectGroupChange finish() {
        placeExistingCells();
        transferDefaultImageSelections();
        const auto& sourceCells=get(groupId_).custom.objectGroup->cells;
        for (auto& object:state_.objects) {
            auto& presentation=object.custom.slotPresentation;
            if (!presentation || !presentation->sourceEnabled || presentation->sourceGroupId!=groupId_) continue;
            const auto& destination=object.custom.objectGroup;
            const bool compatible=destination && !destination->cells.empty() &&
                std::ranges::all_of(destination->cells,[&](const auto& member) {
                    const auto source=sourceCells.find(member.first);
                    return source!=sourceCells.end() && get(source->second).custom.slot && get(member.second).custom.slot;
                });
            if (!compatible) {
                if (requireConnectedSlots_) throw E_ACCESSDENIED;
                presentation->sourceEnabled=false;
                change_.affectedObjects.insert(object.id);
            }
        }
        for (const auto id:change_.removedObjects) {
            graph_.remove(id);
            edits_.objects.erase(id);
        }
        const auto removed=[&](ObjectId id) { return change_.removedObjects.contains(id); };
        std::erase_if(state_.objects,[&](const auto& object) { return removed(object.id); });
        for (auto& object:state_.objects) if (object.basic.childSize && removed(object.basic.childSize->childId))
            object.basic.childSize->childId=0;
        state_.links.assign(graph_.links().begin(),graph_.links().end());
        if (removed(state_.selectedId)) state_.selectedId=groupId_;
        if (state_.selectedHighlight && removed(*state_.selectedHighlight)) state_.selectedHighlight.reset();
        if (!change_.removedObjects.empty()) {
            std::map<ObjectId,ObjectId> retained;
            for (const auto& object:state_.objects) retained.emplace(object.id,object.id);
            edits_.groups=edit_mode::remapEditGroups(edits_.groups,retained);
        }
        state_.libraryMetadata=metadata_.dump();
        edit_mode::writeSceneEdits(state_,edits_);
        if (requireConnectedSlots_) edit_mode::scene_detail::reconcileRemoval(state_,edits_,change_.removedObjects);
        else reconcileSceneOwnership(state_,change_.removedObjects);
        return std::move(change_);
    }

    ObjectGroupComponent config;
private:
    struct ExistingCell {
        SlotGridCell coordinate;
        ObjectId id{};
    };

    bool disposableCell(ObjectId id,const PublicObjectGroupBaseline& baseline) {
        auto& member=get(id);
        if (capturePublicGroupDefaults(member,true)!=baseline.member ||
            !member.transform.active || member.transform.dragEnabled || member.transform.blockEditInput ||
            member.basic.hoverSend!=get(config.templateId).basic.hoverSend)
            return false;
        const auto item=slotItem(id);
        const auto templateItem=slotItem(config.templateId);
        const auto children=topology().children(id);
        if (children.size()!=(item?1u:0u) || item!=baseline.itemId)
            return false;
        const auto layer=gallery_scene::copyObjectLayer(metadata_,member);
        const auto& configured=get(config.templateId);
        if (layer!=defaultGalleryChoice(gallery_scene::copyObjectLayer(metadata_,configured)))
            return false;
        if (bool(member.basic.childSize)!=bool(configured.basic.childSize)) return false;
        if (member.basic.childSize) {
            auto expected=*configured.basic.childSize;
            if (expected.childId==templateItem) expected.childId=item;
            if (*member.basic.childSize!=expected) return false;
        }
        if (!item) return true;
        const auto& actual=get(item);
        if (!templateItem || !topology().children(item).empty() ||
            capturePublicGroupDefaults(actual,false)!=baseline.item ||
            actual.transform.dragEnabled || actual.transform.blockEditInput ||
            actual.basic.hoverSend!=get(templateItem).basic.hoverSend ||
            actual.basic.childSize!=get(templateItem).basic.childSize ||
            actual.custom.item->tooltip!=get(templateItem).custom.item->tooltip)
            return false;
        const auto& itemDefaults=get(templateItem);
        return gallery_scene::copyObjectLayer(metadata_,actual)==
            defaultGalleryChoice(gallery_scene::copyObjectLayer(metadata_,itemDefaults));
    }

    bool referencedOutside(const std::set<ObjectId>& members,const nlohmann::json& workspace) const {
        return std::ranges::any_of(state_.objects,[&](const auto& object) {
            return !members.contains(object.id) &&
                edit_mode::scene_detail::removalReference(object,members,object.id!=groupId_).has_value();
        }) || !asset_script::objectRemovalReferences(workspace,members).empty() ||
            std::ranges::any_of(edits_.groups,[&](const auto& row) {
                return std::ranges::any_of(row.second.members,[&](const auto& member) {
                    const auto* id=std::get_if<ObjectId>(&member);
                    return id && members.contains(*id);
                });
            });
    }

    std::set<ObjectId> connectedCells(const std::map<SlotGridCell,ObjectId>& oldCells,const nlohmann::json& workspace) {
        std::map<ObjectId,ObjectId> roots;
        for (const auto& [_,id]:oldCells)
            for (const auto member:SlotManager::sceneSubtree(graph_,id)) roots.emplace(member,id);
        const auto root=[&](ObjectId id) {
            const auto found=roots.find(id);
            return found==roots.end()?ObjectId{}:found->second;
        };
        std::set<ObjectId> connected;
        const auto record=[&](ObjectId id) { if (const auto cell=root(id)) connected.insert(cell); };
        for (const auto& object:state_.objects) {
            const auto source=root(object.id);
            edit_mode::scene_detail::removalReferenceMatching(object,[&](ObjectId id) {
                if (root(id)!=source) record(id);
                return false;
            },object.id!=groupId_);
        }
        std::set<ObjectId> candidates;
        for (const auto& [id,_]:roots) candidates.insert(id);
        for (const auto& reference:asset_script::objectRemovalReferences(workspace,candidates)) record(reference.objectId);
        for (const auto& [_,group]:edits_.groups) for (const auto& member:group.members)
            if (const auto* id=std::get_if<ObjectId>(&member)) record(*id);
        if (const auto layers=metadata_.find(resource_layers::selectionKey);layers!=metadata_.end()) {
            if (const auto authored=layers->find("authoredObjects");authored!=layers->end())
                for (const auto& [key,_]:authored->items()) record(stateUnsigned(key));
            const auto& owners=layers->at("instances");
            for (const auto& instance:metadata_.at("instances")) {
                const auto owner=owners.find(instance.at("id").get_ref<const std::string&>());
                if (owner==owners.end()) continue;
                const auto& elements=instance.at("elements");
                for (const auto& [stable,row]:owner->at("objects").items())
                    if (const auto runtime=elements.find(stable);runtime!=elements.end() && row.contains("image"))
                        record(stateUnsigned(*runtime));
            }
        }
        for (const auto& event:state_.eventBindings) record(event.objectId);
        for (const auto& event:state_.audio.events) record(event.objectId);
        return connected;
    }

    void takeResourceSelection(PublicObjectGroupSession::Member& member) {
        const auto layers=metadata_.find(resource_layers::selectionKey);
        if (layers==metadata_.end()) return;
        if (const auto authored=layers->find("authoredObjects");authored!=layers->end()) {
            const auto found=authored->find(std::to_string(member.object.id));
            if (found!=authored->end()) {
                member.resourceSelection=*found;
                authored->erase(found);
            }
            if (authored->empty()) layers->erase(authored);
        }
        auto& owners=layers->at("instances");
        if (member.authored) {
            const auto& binding=*member.authored;
            if (const auto owner=owners.find(binding.instanceId);owner!=owners.end()) {
                auto& entries=owner->at("objects");
                if (const auto entry=entries.find(binding.stableId);entry!=entries.end() && entry->contains("image")) {
                    if (member.resourceSelection.is_null()) {
                        member.resourceSelection={{"assetId",owner->at("assetId")},{"image",entry->at("image")}};
                        member.stableResourceOwner={{"assetId",owner->at("assetId")},
                            {"devRevision",owner->at("devRevision")},{"hash",owner->at("hash")}};
                    }
                    entry->erase("image");
                    if (entry->empty()) entries.erase(entry);
                }
                if (entries.empty()) owners.erase(owner);
            }
        }
        if (owners.empty() && !layers->contains("authoredObjects")) metadata_.erase(layers);
    }

    void restoreResourceSelection(const PublicObjectGroupSession::Member& member) {
        if (member.resourceSelection.is_null()) return;
        auto& layers=metadata_[resource_layers::selectionKey];
        if (layers.is_null()) layers={{"version",1},{"instances",nlohmann::json::object()}};
        if (member.stableResourceOwner.is_null()) {
            layers["authoredObjects"][std::to_string(member.object.id)]=member.resourceSelection;
            return;
        }
        if (!member.authored || member.authored->stableId.empty()) throw E_ACCESSDENIED;
        const auto& binding=*member.authored;
        auto& owner=layers.at("instances")[binding.instanceId];
        if (owner.is_null()) {
            owner=member.stableResourceOwner;
            owner["objects"]=nlohmann::json::object();
        } else {
            for (const auto& [key,value]:member.stableResourceOwner.items())
                if (owner.at(key)!=value) throw E_ACCESSDENIED;
        }
        owner.at("objects")[binding.stableId]["image"]=member.resourceSelection.at("image");
    }

    PublicObjectGroupSession::Cell parkCell(ObjectId id,PublicObjectGroupBaseline baseline,const nlohmann::json& workspace,
        std::shared_ptr<const PublicObjectGroupSession::TemplateDefaults> templateDefaults) {
        PublicObjectGroupSession::Cell cell;
        cell.id=id;
        cell.baseline=std::move(baseline);
        cell.templateDefaults=std::move(templateDefaults);
        const auto members=SlotManager::sceneSubtree(graph_,id);
        for (const auto memberId:members) {
            const auto& object=get(memberId);
            PublicObjectGroupSession::Member member;
            member.object=object;
            if (const auto origin=edits_.objects.find(memberId);origin!=edits_.objects.end()) member.origin=origin->second;
            member.gallery=gallery_scene::copyObjectLayer(metadata_,object);
            for (const auto& instance:metadata_.at("instances")) for (const auto& [stable,runtime]:instance.at("elements").items())
                if (runtime==memberId) {
                    if (member.authored) throw E_ACCESSDENIED;
                    member.authored=PublicObjectGroupSession::AuthoredMember{
                        instance.at("id").get<std::string>(),stable,asset_script::objectOwner(workspace,memberId)};
                }
            takeResourceSelection(member);
            cell.members.push_back(std::move(member));
            cell.links.push_back({*graph_.parent(memberId),memberId});
        }
        refreshParkedCellResources(cell);
        for (const auto& path:cell.paths) {
            const auto visual=state_.imageVisuals.find(imageVisualIdentity(path));
            if (visual!=state_.imageVisuals.end()) cell.imageVisuals.insert(*visual);
        }
        for (const auto& event:state_.eventBindings) if (members.contains(event.objectId)) cell.particleEvents.push_back(event);
        for (const auto& event:state_.audio.events) if (members.contains(event.objectId)) cell.audioEvents.push_back(event);
        change_.removedObjects.insert(members.begin(),members.end());
        return cell;
    }

    void restoreMember(const PublicObjectGroupSession::Member& member) {
        const auto id=member.object.id;
        if (id>=state_.nextObjectId || !graph_.add(id) || !indices_.emplace(id,state_.objects.size()).second)
            throw E_ACCESSDENIED;
        if (member.origin && !edits_.objects.emplace(id,*member.origin).second) throw E_ACCESSDENIED;
        gallery_scene::assignObjectLayer(metadata_,member.object,member.gallery);
        if (member.authored) {
            const auto& saved=*member.authored;
            if (!saved.stableId.empty()) {
                auto& instances=metadata_.at("instances");
                const auto found=std::ranges::find_if(instances,[&](const auto& instance){return instance.at("id")==saved.instanceId;});
                if (found==instances.end()) throw E_ACCESSDENIED;
                auto& elements=found->at("elements");
                if (const auto stable=elements.find(saved.stableId);stable!=elements.end() && *stable!=id) throw E_ACCESSDENIED;
                elements[saved.stableId]=id;
                if (const auto tombstones=found->find("tombstones");tombstones!=found->end()) {
                    const auto stable=stateUnsigned(saved.stableId);
                    const auto entry=std::find(tombstones->begin(),tombstones->end(),nlohmann::json(stable));
                    if (entry!=tombstones->end()) tombstones->erase(entry);
                }
            }
            if (!saved.script.empty()) change_.restoredScripts.emplace(id,saved.script);
        }
        restoreResourceSelection(member);
        state_.objects.push_back(member.object);
        change_.restoredObjects.insert(id);
        change_.createdObjects.insert(id);
    }

    void restoreCell(const PublicObjectGroupSession::Cell& cell,SlotGridCell coordinate) {
        if (state_.objects.size()-change_.removedObjects.size()+cell.members.size()>stateLimits::objects) throw E_BOUNDS;
        for (const auto& member:cell.members) restoreMember(member);
        for (const auto& link:cell.links) if (!graph_.connect(link.parent,link.child)) throw E_ACCESSDENIED;
        state_.eventBindings.insert(state_.eventBindings.end(),cell.particleEvents.begin(),cell.particleEvents.end());
        state_.audio.events.insert(state_.audio.events.end(),cell.audioEvents.begin(),cell.audioEvents.end());
        state_.imageVisuals.insert(cell.imageVisuals.begin(),cell.imageVisuals.end());
        assignCell(coordinate,cell.id,cell.baseline);
    }

    void assignCell(SlotGridCell coordinate,ObjectId id,PublicObjectGroupBaseline baseline) {
        if (auto& slot=get(id).custom.slot;slot && slot->cell!=coordinate) {
            slot->cell=coordinate;
            change_.affectedObjects.insert(id);
        }
        config.cells.emplace(coordinate,id);
        config.publicPrefab->appliedDefaults.emplace(coordinate,std::move(baseline));
    }

    void resizeSessionGrid(PublicObjectGroupSession& session) {
        auto group=PublicObjectGroupSession::Group{};
        if (const auto found=session.groups.find(groupId_);found!=session.groups.end()) group=*found->second;
        const auto oldCells=std::exchange(config.cells,{});
        auto baselines=std::exchange(config.publicPrefab->appliedDefaults,{});
        const auto workspace=asset_script::readWorkspace(state_);
        const auto connected=connectedCells(oldCells,workspace);
        std::vector<ExistingCell> old;
        old.reserve(oldCells.size());
        for (const auto& [coordinate,id]:oldCells) old.push_back({coordinate,id});
        std::ranges::sort(old,[](const auto& left,const auto& right) {
            return std::tie(left.coordinate.y,left.coordinate.x)<std::tie(right.coordinate.y,right.coordinate.x);
        });
        const auto fits=[&](SlotGridCell cell){return cell.x<config.countX && cell.y<config.countY;};
        std::erase_if(group.generated,[&](ObjectId id){return !indices_.contains(id);});
        std::map<SlotGridCell,ObjectId> placeholders;
        std::deque<ExistingCell> displaced;
        for (const auto& [coordinate,id]:old) {
            const bool disposable=group.generated.contains(id) && disposableCell(id,baselines.at(coordinate)) &&
                !connected.contains(id);
            if (!disposable) {
                group.generated.erase(id);
                if (fits(coordinate)) assignCell(coordinate,id,std::move(baselines.at(coordinate)));
                else displaced.push_back({coordinate,id});
            } else if (fits(coordinate)) placeholders.emplace(coordinate,id);
            else {
                group.generated.erase(id);
                deleteSubtree(id);
            }
        }
        std::vector<std::pair<SlotGridCell,std::shared_ptr<const PublicObjectGroupSession::Cell>>> restored;
        std::vector<SlotGridCell> empty;
        for (unsigned y=0;y<config.countY;++y) for (unsigned x=0;x<config.countX;++x) {
            const SlotGridCell coordinate{x,y};
            if (config.cells.contains(coordinate)) continue;
            const auto existing=placeholders.find(coordinate);
            if (group.parked.empty() && displaced.empty() && existing!=placeholders.end()) {
                assignCell(coordinate,existing->second,std::move(baselines.at(coordinate)));
                continue;
            }
            if (existing!=placeholders.end()) {
                group.generated.erase(existing->second);
                deleteSubtree(existing->second);
            }
            if (!group.parked.empty()) {
                restored.emplace_back(coordinate,std::move(group.parked.front()));
                group.parked.pop_front();
            } else if (!displaced.empty()) {
                const auto previous=displaced.front();
                displaced.pop_front();
                assignCell(coordinate,previous.id,std::move(baselines.at(previous.coordinate)));
            } else empty.push_back(coordinate);
        }
        std::shared_ptr<const PublicObjectGroupSession::TemplateDefaults> defaults;
        if (!displaced.empty() || !restored.empty()) {
            const auto item=slotItem(config.templateId);
            defaults=std::make_shared<const PublicObjectGroupSession::TemplateDefaults>(
                capturePublicGroupDefaults(get(config.templateId),true),
                item?capturePublicGroupDefaults(get(item),false):std::string{});
        }
        for (const auto& previous:displaced)
            group.parked.push_back(std::make_shared<const PublicObjectGroupSession::Cell>(
                parkCell(previous.id,std::move(baselines.at(previous.coordinate)),workspace,defaults)));
        if (!change_.removedObjects.empty() && referencedOutside(change_.removedObjects,workspace)) throw E_ACCESSDENIED;

        std::set<ObjectId> rebase;
        for (const auto& [coordinate,cell]:restored) {
            restoreCell(*cell,coordinate);
            if (group.pendingDefaults.erase(cell->id) || cell->templateDefaults->member!=defaults->member ||
                cell->templateDefaults->item!=defaults->item)
                rebase.insert(cell->id);
        }
        for (const auto id:change_.restoredObjects)
            if (edit_mode::scene_detail::removalReferenceMatching(get(id),[&](ObjectId target) {
                return target && target<UINT64_MAX-1 && (!graph_.contains(target) || change_.removedObjects.contains(target));
            })) throw E_ACCESSDENIED;
        if (!rebase.empty()) reset(true,&rebase);
        for (const auto coordinate:empty) group.generated.insert(addCell(coordinate));
        requireConnectedSlots_=true;
        if (group.parked.empty() && group.generated.empty()) session.groups.erase(groupId_);
        else session.groups.insert_or_assign(groupId_,std::make_shared<const PublicObjectGroupSession::Group>(std::move(group)));
    }

    const ObjectGraph& topology() const { return acceptedGraph_?*acceptedGraph_:graph_; }
    ProbeState& state_;
    ObjectId groupId_;
    edit_mode::SceneEdits edits_;
    nlohmann::json metadata_;
    ObjectGraph graph_;
    const ObjectGraph* acceptedGraph_{};
    std::optional<edit_mode::ObjectOrigin> resourceOrigin_;
    const nlohmann::json* resourceInstance_{};
    std::map<ObjectId,ObjectId> imageSources_;
    std::map<ObjectId,std::size_t> indices_;
    PublicObjectGroupChange change_;
    bool requireConnectedSlots_{};
};
}

inline PublicObjectGroupChange initializePublicObjectGroup(ProbeState& state,ObjectId groupId,std::string prefabId,
    SavedObject memberTemplate,std::optional<ObjectId> hoverReceiver={},std::optional<unsigned> memberRevision={},
    std::optional<edit_mode::PreparedSlotItem> initialItem={},const nlohmann::json& memberLayer={},
    const nlohmann::json& itemLayer={},bool conversion=false) {
    public_group_edit::Candidate edit(state,groupId);
    if (edit.config!=ObjectGroupComponent{}) throw E_ACCESSDENIED;
    edit.installTemplate(std::move(prefabId),std::move(memberTemplate),hoverReceiver,memberRevision,std::move(initialItem),
        memberLayer,itemLayer,conversion);
    edit.get(groupId).transform.dragEnabled=true;
    edit.resize(public_group_edit::initialCountX,public_group_edit::initialCountY,
        public_group_edit::initialSpaceX,public_group_edit::initialSpaceY);
    return edit.finish();
}

inline void refreshConvertedPublicObjectGroup(ProbeState& state,ObjectId groupId) {
    public_group_edit::Candidate edit(state,groupId);
    edit.requirePublicGroup();
    edit.measureTemplate();
    edit.placeExistingCells();
}

inline void addPublicObjectGroupCandidateOrigins(ProbeState& candidate,
    const std::map<ObjectId,edit_mode::ObjectOrigin>& additions) {
    if (additions.empty()) return;
    auto edits=edit_mode::readSceneEdits(candidate.libraryMetadata);
    for (const auto& [id,origin]:additions) {
        const auto [existing,inserted]=edits.objects.emplace(id,origin);
        if (!inserted && existing->second!=origin) throw E_ACCESSDENIED;
    }
    edit_mode::writeSceneEdits(candidate,edits);
}

inline PublicObjectGroupChange resizePublicObjectGroup(ProbeState& state,ObjectId groupId,
    unsigned countX,unsigned countY,double spaceX,double spaceY,PublicObjectGroupSession* session=nullptr) {
    public_group_edit::Candidate edit(state,groupId);
    edit.requirePublicGroup();
    auto staged=session?std::optional(*session):std::nullopt;
    edit.resize(countX,countY,spaceX,spaceY,staged?&*staged:nullptr);
    auto result=edit.finish();
    if (session) *session=std::move(*staged);
    return result;
}

inline PublicObjectGroupChange resetPublicObjectGroup(ProbeState& state,ObjectId groupId) {
    public_group_edit::Candidate edit(state,groupId);
    edit.requirePublicGroup();
    edit.reset();
    return edit.finish();
}

template<class Snapshot>
std::optional<UserEditPatch> planPublicObjectGroupSpacingPatch(const Snapshot& before,const ObjectGraph& graph,
    ObjectId groupId,double spaceX,double spaceY) {
    const auto* root=before.object(groupId);
    if (!root || !root->custom.objectGroup || !root->custom.objectGroup->publicPrefab) return std::nullopt;
    const auto& previous=*root->custom.objectGroup;
    if (!previous.templateId || graph.parent(previous.templateId)!=groupId ||
        previous.cells.size()!=std::uint64_t(previous.countX)*previous.countY ||
        previous.cells.size()!=previous.publicPrefab->appliedDefaults.size()) return std::nullopt;
    const auto size=public_group_edit::measureTemplate(graph,previous.templateId,[&](ObjectId id) -> const SavedObject& {
        const auto* object=before.object(id);
        if (!object) throw E_INVALIDARG;
        return *object;
    });
    if (size!=std::pair{previous.cellWidth,previous.cellHeight}) return std::nullopt;
    auto replacement=*root;
    auto& group=*replacement.custom.objectGroup;
    if (group.normalizePublicHighlight()) return std::nullopt;
    group.spaceX=spaceX;group.spaceY=spaceY;
    if (!objectGroupCellBounds(group)) throw E_BOUNDS;

    UserEditPatch patch;
    for (const auto& [coordinate,id]:group.cells) {
        const auto* cell=before.object(id);
        if (!cell || graph.parent(id)!=groupId || coordinate.x>=group.countX || coordinate.y>=group.countY ||
            !group.publicPrefab->appliedDefaults.contains(coordinate)) return std::nullopt;
        const auto current=objectGroupCellCenter(previous,coordinate.x,coordinate.y);
        if (cell->transform.x!=current.x || cell->transform.y!=current.y) return std::nullopt;
        const auto next=objectGroupCellCenter(group,coordinate.x,coordinate.y);
        if (current.x==next.x && current.y==next.y) continue;
        auto& moved=patch.objects.emplace_back(*cell);
        moved.transform.x=next.x;
        moved.transform.y=next.y;
    }
    if (group.spaceX!=previous.spaceX || group.spaceY!=previous.spaceY)
        patch.objects.push_back(std::move(replacement));
    return patch;
}

// A stable group already has accepted links, membership and resource leases.
// Reuse the full candidate's defaults application, staging only the group subtree.
// Structural or prepared-resource edits still use the full candidate path.
template<class Snapshot>
inline std::optional<UserEditPatch> planPublicObjectGroupDefaultsPatch(const Snapshot& before,const Snapshot& next,
    const ObjectGraph& graph,ObjectId groupId,const std::vector<SavedObject>& sourceChanges) {
    using nlohmann::json;
    const auto* root=next.object(groupId);
    if (!root || !root->custom.objectGroup || !root->custom.objectGroup->publicPrefab || activeChildSizeBinding(*root))
        return std::nullopt;
    std::vector<ObjectId> ids{groupId};
    ProbeState subtree;
    for (std::size_t cursor=0;cursor<ids.size();++cursor) {
        const auto id=ids[cursor];
        const auto* object=next.object(id);
        if (!object || (id!=groupId && object->custom.objectGroup)) return std::nullopt;
        subtree.objects.push_back(*object);
        auto children=graph.children(id);
        ids.insert(ids.end(),children.begin(),children.end());
    }
    const auto& rootMetadata=next.metadataRoot();
    const auto selections=rootMetadata.find(resource_layers::selectionKey);
    const auto& origins=next.editModeEdits().objects;
    const auto origin=origins.find(groupId);
    const auto owner=selections!=rootMetadata.end() && origin!=origins.end()?
        std::optional(origin->second):std::nullopt;
    auto resources=json::object();
    for (const auto* key:{gallery_scene::metadataKey,resource_layers::selectionKey})
        if (const auto found=rootMetadata.find(key);found!=rootMetadata.end()) resources[key]=*found;
    public_group_edit::Candidate edit(subtree,groupId,graph,resources,owner,owner?next.instance(owner->instanceId):nullptr);
    edit.requirePublicGroup();
    if (!edit.reset(false)) return std::nullopt;
    if (owner && !edit.foreignImageTargets(origins).empty()) return std::nullopt;
    edit.placeExistingCells();

    std::set<ObjectId> affected=edit.affectedObjects();
    affected.insert(groupId);
    for (const auto& object:sourceChanges) affected.insert(object.id);
    std::vector<SceneObject> objects;
    objects.reserve(subtree.objects.size());
    for (const auto& saved:subtree.objects) {
        auto live=restoreObject(saved);
        if (affected.contains(saved.id)) normalizeSceneObjectTransform(live);
        objects.push_back(std::move(live));
    }
    std::set<ObjectId> resized;
    if (!resolveChildSizes(objects,graph,ChildSizeLinkPolicy::RejectInvalid,&resized,
        ObjectTransformPolicy::Whole,ChildSizeSceneScope::Subtree)) return std::nullopt;
    affected.merge(resized);

    UserEditPatch patch;
    for (const auto& object:objects) if (affected.contains(object.id)) {
        const auto* original=before.object(object.id);
        auto replacement=saveObject(object);
        if (!original || original->basic.text!=replacement.basic.text ||
            original->basic.hoverFeedback!=replacement.basic.hoverFeedback ||
            original->basic.inputGroup!=replacement.basic.inputGroup ||
            original->basic.audioPlayback!=replacement.basic.audioPlayback ||
            original->basic.particlePlayback!=replacement.basic.particlePlayback ||
            bool(original->basic.image)!=bool(replacement.basic.image) ||
            (original->basic.image && (original->basic.image->path!=replacement.basic.image->path ||
                original->basic.image->nineSlice!=replacement.basic.image->nineSlice ||
                original->basic.image->flipX!=replacement.basic.image->flipX ||
                original->basic.image->flipY!=replacement.basic.image->flipY))) return std::nullopt;
        patch.objects.push_back(std::move(replacement));
    }
    edit.transferDefaultImageSelections();
    const auto& stagedResources=edit.resourceMetadata();
    if (stagedResources!=resources) {
        auto metadata=rootMetadata;
        for (const auto* key:{gallery_scene::metadataKey,resource_layers::selectionKey}) {
            if (const auto field=stagedResources.find(key);field!=stagedResources.end()) metadata[key]=*field;
            else metadata.erase(key);
        }
        patch.libraryMetadata=next.serializeLibraryMetadata(std::move(metadata));
    }
    return patch;
}

template<class Snapshot>
bool publicGroupDefaultSourceChanged(const Snapshot& before,const Snapshot& after,ObjectId groupId,
    const std::set<ObjectId>& affected) {
    const auto group=[groupId](const Snapshot& snapshot) -> const ObjectGroupComponent* {
        const auto* root=snapshot.object(groupId);
        return root && root->custom.objectGroup && root->custom.objectGroup->publicPrefab?&*root->custom.objectGroup:nullptr;
    };
    const auto* previous=group(before);
    const auto* next=group(after);
    if (!previous || !next || previous->templateId!=next->templateId ||
        previous->publicPrefab->prefabId!=next->publicPrefab->prefabId) return false;
    const auto id=next->templateId;
    const auto item=[id](const Snapshot& snapshot) -> const SavedObject* {
        for (const auto& link:snapshot.header().links)
            if (link.parent==id)
                if (const auto* child=snapshot.object(link.child);child && child->custom.item) return child;
        return nullptr;
    };
    const auto* oldTemplate=before.object(id);
    const auto* newTemplate=after.object(id);
    if (!oldTemplate || !newTemplate) return false;
    const auto* oldItem=oldTemplate->custom.slot?item(before):nullptr;
    const auto* newItem=newTemplate->custom.slot?item(after):nullptr;
    if (bool(oldItem)!=bool(newItem)) return true;
    if (oldItem && (oldItem->id!=newItem->id || (affected.contains(newItem->id) &&
        capturePublicGroupDefaults(*oldItem,false)!=capturePublicGroupDefaults(*newItem,false)))) return true;
    if (affected.contains(id) && capturePublicGroupDefaults(*oldTemplate,true)!=capturePublicGroupDefaults(*newTemplate,true))
        return true;
    if (!affected.contains(id) && (!newItem || !affected.contains(newItem->id))) return false;
    for (const auto* key:{gallery_scene::metadataKey,resource_layers::selectionKey}) {
        const auto& from=before.metadataRoot();
        const auto& to=after.metadataRoot();
        const auto prior=from.find(key),proposed=to.find(key);
        if ((prior==from.end())!=(proposed==to.end()) || (prior!=from.end() && *prior!=*proposed)) return true;
    }
    return false;
}
}
