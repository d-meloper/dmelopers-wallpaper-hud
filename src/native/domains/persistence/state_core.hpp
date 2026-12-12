#pragma once
#include "probe_state.hpp"
#include "native/json_wire_unsigned.hpp"
#include "native/domains/scene/pointer_policy.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/scene/slot_group_scene.hpp"
#include "native/slot_highlights.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "native/domains/editor/interactive_edit_metrics.hpp"
#include "content/content_contract.hpp"
#include "core/transforms.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <set>
#include <string_view>

namespace hud {
inline nlohmann::json parseSceneLibraryMetadata(std::string_view encoded) {
    observeInteractiveEdit(&InteractiveEditMetrics::sceneMetadataParses);
    return nlohmann::json::parse(encoded);
}

inline void observeSceneId(ObjectId& next,ObjectId id) {
    if (id==UINT64_MAX) return; // Legacy explicit missing action sentinel.
    if (id>=UINT64_MAX-1) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    next=std::max(next,id+1);
}
inline void observeMetadataIds(ObjectId& next,const nlohmann::json& value,const std::string& field={}) {
    if (value.is_object()) {
        const bool action=field=="action" || field=="clickAction";
        const auto type=action?value.find("type"):value.end();
        const bool named=action && type!=value.end() && *type==static_cast<unsigned>(LaunchType::DetailScene);
        for (const auto& [key,child]:value.items()) observeMetadataIds(next,child,
            field=="elements"?"runtimeId":action && !named && key=="path"?"action":key);
    } else if (value.is_array()) {
        for (const auto& child:value) observeMetadataIds(next,child,field);
    } else if ((field=="id" || field=="parent" || field=="child" || field=="runtimeId" || field=="targetIds" ||
                field=="targetId" || field=="displayObjectId" || field=="textObjectId" || field=="tombstones" ||
                field=="attachmentIds") && value.is_number_unsigned()) observeSceneId(next,value.get<ObjectId>());
    else if (field=="action" && value.is_string()) {
        const auto text=value.get<std::string>();
        if (const auto target=parseObjectAction(std::wstring(text.begin(),text.end()))) observeSceneId(next,target->id);
    }
}
inline void initializeSceneObjectIdentity(ProbeState& state) {
    if (state.sceneId.empty()) state.sceneId=newStateIdentity();
    if (!state.nextObjectId) state.nextObjectId=1;
    for (const auto& object:state.objects) {
        observeSceneId(state.nextObjectId,object.id);
        if (const auto& sender=object.basic.hoverSend) for (const auto id:sender->targetIds)
            observeSceneId(state.nextObjectId,id);
        if (object.custom.item && object.custom.item->tooltip) {
            observeSceneId(state.nextObjectId,object.custom.item->tooltip->displayObjectId);
            observeSceneId(state.nextObjectId,object.custom.item->tooltip->textObjectId);
        }
        if (const auto& group=object.custom.objectGroup) {
            if (group->templateId) observeSceneId(state.nextObjectId,group->templateId);
            for (const auto& [cell,id]:group->cells) observeSceneId(state.nextObjectId,id);
            if (group->publicPrefab) for (const auto& [_,baseline]:group->publicPrefab->appliedDefaults)
                if (baseline.itemId && baseline.itemId!=missingPublicGroupItem) observeSceneId(state.nextObjectId,baseline.itemId);
        }
        if (object.custom.slotPresentation && object.custom.slotPresentation->sourceGroupId)
            observeSceneId(state.nextObjectId,*object.custom.slotPresentation->sourceGroupId);
        if (object.custom.slot && object.custom.slot->itemSizeLink)
            observeSceneId(state.nextObjectId,object.custom.slot->itemSizeLink->itemId);
        if (object.custom.indicatorBar) for (const auto& cell:object.custom.indicatorBar->cells) {
            observeSceneId(state.nextObjectId,cell.cellId);
            observeSceneId(state.nextObjectId,cell.emptyImageId);
            observeSceneId(state.nextObjectId,cell.filledImageId);
        }
        if (object.basic.clickAction && isObjectAction(*object.basic.clickAction))
            if (const auto target=parseObjectAction(object.basic.clickAction->path))
                observeSceneId(state.nextObjectId,target->id);
    }
}
inline std::optional<nlohmann::json> initializeSceneIdentityAndReadMetadata(ProbeState& state,
    std::optional<nlohmann::json> metadata={}) {
    initializeSceneObjectIdentity(state);
    if (state.libraryMetadata.empty()) return {};
    if (!metadata) metadata.emplace(parseSceneLibraryMetadata(state.libraryMetadata));
    observeMetadataIds(state.nextObjectId,*metadata);
    return metadata;
}
inline void initializeSceneIdentity(ProbeState& state,const nlohmann::json* parsedMetadata=nullptr) {
    if (!parsedMetadata) {
        initializeSceneIdentityAndReadMetadata(state);
        return;
    }
    initializeSceneObjectIdentity(state);
    if (!state.libraryMetadata.empty()) observeMetadataIds(state.nextObjectId,*parsedMetadata);
}
void pruneImageVisuals(ProbeState& state,const nlohmann::json* parsedMetadata);
HRESULT encodeProbeStateWithMetadata(const ProbeState& input,std::vector<unsigned char>& bytes,
    std::optional<nlohmann::json> metadata);

// An optional parsed view belongs to the same metadata as the current scene candidate.
inline HRESULT validateSceneContent(const ProbeState& state,bool strict=true,ObjectGraph* validatedGraph=nullptr,
    const nlohmann::json* parsedMetadata=nullptr) {
    try {
        if (!state.audio.valid(stateLimits::objects) ||
        !validAssetParticleState(state.particleDefinitions,state.eventBindings,stateLimits::objects) ||
            state.imageVisuals.size()>stateLimits::objects) throw E_INVALIDARG;
        for (const auto& [key,visual]:state.imageVisuals)
            if (key.empty() || key.size()>stateLimits::stringUnits || !visual.valid() || visual.isDefault()) throw E_INVALIDARG;
        for (const auto& object:state.objects) if (object.basic.outline &&
            !object.basic.outline->options.value.valid()) throw E_INVALIDARG;
        if (state.objects.size()>stateLimits::objects || state.links.size()>stateLimits::links ||
            state.libraryMetadata.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
        detail_scene::Registry detailScenes;
        if (!state.libraryMetadata.empty()) {
            std::optional<nlohmann::json> localMetadata;
            if (!parsedMetadata) parsedMetadata=&localMetadata.emplace(parseSceneLibraryMetadata(state.libraryMetadata));
            const auto& meta=*parsedMetadata;
            if (!meta.is_object() || meta.value("version",0)!=2 ||
                !meta.contains("instances") || !meta["instances"].is_array()) throw E_INVALIDARG;
            detailScenes=detail_scene::readRegistry(meta);
            const auto compatible=[](const nlohmann::json& owner) {
                if (!owner.contains("contentContract")) return;
                const auto contract=content::parseContract(owner.at("contentContract"));
                if (!content::checkCompatibility(contract.requirements,content::wallpaperHudRuntime()).compatible)
                    throw HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            };
            compatible(meta);
            std::set<std::string> instances; std::set<ObjectId> owners;
            for (const auto& instance:meta["instances"]) {
                if (!instance.is_object() || !instance.contains("id") || !instance["id"].is_string() ||
                    !instances.insert(instance["id"].get<std::string>()).second || !instance.contains("elements") ||
                    !instance["elements"].is_object()) throw E_INVALIDARG;
                compatible(instance);
                for (const auto& [stable,id]:instance["elements"].items()) {
                    const auto stableId=stateUnsigned(stable);
                    if (stable!=std::to_string(stableId) || stableId>=UINT64_MAX-1 ||
                        !id.is_number_unsigned() || id.get<ObjectId>()>=UINT64_MAX-1) throw E_INVALIDARG;
                    if (detailScenes.root && (id==detailScenes.root || id==detailScenes.backdrop)) throw E_INVALIDARG;
                    if (!owners.insert(id.get<ObjectId>()).second) throw HRESULT_FROM_WIN32(ERROR_DUP_NAME);
                }
                if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
                    if (!attachments->is_array() || attachments->size()>stateLimits::objects) throw E_INVALIDARG;
                    for (const auto& value:*attachments) {
                        if (!value.is_number_unsigned()) throw E_INVALIDARG;
                        const auto id=stateUnsigned(value);
                        if (id>=UINT64_MAX-1 || (detailScenes.root && (id==detailScenes.root || id==detailScenes.backdrop)))
                            throw E_INVALIDARG;
                        if (!owners.insert(id).second) throw HRESULT_FROM_WIN32(ERROR_DUP_NAME);
                    }
                }
            }
        }
        ObjectGraph graph;
        for (const auto& object:state.objects) {
            if (object.inputPolicyVersion!=1 || !graph.add(object.id)) throw E_INVALIDARG;
            if (object.basic.image && object.basic.image->pixelGrid!=0 && object.basic.image->pixelGrid!=16 &&
                object.basic.image->pixelGrid!=64) throw E_INVALIDARG;
            if (object.basic.image && (!validImageNineSliceDensity(object.basic.image->nineSlice) ||
                !validImageNineSliceBorderMode(object.basic.image->nineSlice.borderMode) ||
                (object.basic.image->nineSlice.enabled && object.basic.image->pixelGrid!=0))) throw E_INVALIDARG;
            if (object.custom.item && !object.custom.item->valid()) throw E_INVALIDARG;
            if (object.custom.objectGroup && (!object.custom.objectGroup->valid() ||
                std::uint64_t(object.custom.objectGroup->countX)*object.custom.objectGroup->countY>=stateLimits::objects ||
                object.custom.objectGroup->cells.size()>stateLimits::objects)) throw E_INVALIDARG;
            if (object.custom.slotPresentation &&
                (!object.custom.objectGroup || !object.custom.slotPresentation->valid())) throw E_INVALIDARG;
            if (object.custom.indicatorBar && (!object.custom.indicatorBar->valid() ||
                object.custom.indicatorBar->cells.size()>stateLimits::objects)) throw E_INVALIDARG;
            if (object.basic.animation && (!object.basic.animation->valid() ||
                (object.custom.indicatorBar && object.custom.indicatorBar->kind==IndicatorBarKind::Air &&
                 object.basic.animation->value.animated()))) throw E_INVALIDARG;
            if (object.basic.hoverFeedback && !object.basic.hoverFeedback->valid()) throw E_INVALIDARG;
            if (object.basic.hoverSend && object.basic.hoverSend->targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
            if (object.basic.audioPlayback && !object.basic.audioPlayback->valid()) throw E_INVALIDARG;
            if (object.basic.particlePlayback && !object.basic.particlePlayback->valid()) throw E_INVALIDARG;
            if (object.basic.hoverReceive &&
                (object.basic.hoverReceive->kind>HoverReceiveKind::SlotItemTextDisplay ||
                 object.basic.hoverReceive->mode>HoverDisplayMode::FollowHoveredX))
                throw E_INVALIDARG;
        }
        if (!graph.assignLinks(state.links)) throw E_INVALIDARG;
        std::map<ObjectId,const SavedObject*> objects;
        for (const auto& object:state.objects) objects.emplace(object.id,&object);
        const auto find=[&](ObjectId id)->const SavedObject* {
            const auto entry=objects.find(id);
            return entry==objects.end()?nullptr:entry->second;
        };
        const auto detailSceneNames=detail_scene::validateRegistry(detailScenes,graph,find);
        if (detailScenes.root && std::ranges::any_of(state.objects,[&](const SavedObject& object) {
            const auto& action=object.basic.clickAction;
            return action && action->type==LaunchType::DetailScene && !detailSceneNames.contains(action->path);
        })) throw E_INVALIDARG;
        for (const auto& owner:state.objects) if (owner.custom.objectGroup && owner.custom.objectGroup->hasAuthoredCells()) {
            const auto& group=*owner.custom.objectGroup;
            const auto& settings=group.publicPrefab;
            const auto* hidden=find(group.templateId);
            if (!hidden || graph.parent(group.templateId)!=owner.id ||
                (strict && (hidden->transform.active || (hidden->custom.slot && hidden->custom.slot->cell))) ||
                hidden->custom.objectGroup || group.cells.size()!=std::uint64_t(group.countX)*group.countY ||
                (settings && settings->appliedDefaults.size()!=group.cells.size())) throw E_INVALIDARG;
            std::set<ObjectId> members;
            for (const auto& [cell,id]:group.cells) {
                const auto* member=find(id);
                if (!member || id==group.templateId || !members.insert(id).second || graph.parent(id)!=owner.id ||
                    cell.x>=group.countX || cell.y>=group.countY || member->custom.objectGroup ||
                    (strict && (member->custom.slot && member->custom.slot->cell!=cell)) ||
                    (strict && (!member->transform.leftClickAllowed || (member->transform.dragAllowed && !member->custom.slot) ||
                        member->transform.rightClickAllowed || member->transform.dragEnabled))) throw E_INVALIDARG;
                if (!settings) continue;
                const auto defaults=settings->appliedDefaults.find(cell);
                if (defaults==settings->appliedDefaults.end() || bool(member->custom.slot)!=bool(hidden->custom.slot) ||
                    bool(member->custom.item)!=bool(hidden->custom.item)) throw E_INVALIDARG;
                const auto expectedItem=defaults->second.itemId;
                if (!hidden->custom.slot && expectedItem) throw E_INVALIDARG;
                if (expectedItem && expectedItem!=missingPublicGroupItem) {
                    const auto* item=find(expectedItem);
                    if (item && !item->custom.item) throw E_INVALIDARG;
                }
            }
        }
        for (const auto& object:state.objects) if (object.custom.slotPresentation) {
            const auto& rule=*object.custom.slotPresentation;
            if (!rule.sourceGroupId) continue;
            const auto source=objects.find(*rule.sourceGroupId);
            if (source==objects.end() || !source->second->custom.objectGroup || source->first==object.id)
                throw E_INVALIDARG;
            if (rule.sourceEnabled) {
                const auto& destinationCells=object.custom.objectGroup->cells;
                const auto& sourceCells=source->second->custom.objectGroup->cells;
                if (destinationCells.empty() || std::any_of(destinationCells.begin(),destinationCells.end(),
                    [&](const auto& cell){
                        const auto mapped=sourceCells.find(cell.first);
                        if (mapped==sourceCells.end()) return true;
                        const auto destination=objects.find(cell.second),original=objects.find(mapped->second);
                        return destination==objects.end() || original==objects.end() ||
                            !destination->second->custom.slot || !original->second->custom.slot ||
                            graph.parent(cell.second)!=object.id || graph.parent(mapped->second)!=source->first;
                    })) throw E_INVALIDARG;
            }
        }
        for (const auto& object:state.objects) if (object.custom.slot) {
            std::size_t items{};
            for (const auto child:graph.children(object.id))
                if (objects.at(child)->custom.item && ++items>1) throw E_INVALIDARG;
            if (const auto& link=object.custom.slot->itemSizeLink;link) {
                if (!link->valid()) throw E_INVALIDARG;
                if (strict && (!activeSlotItemSizeBinding(graph,object.id,find) ||
                    (link->sizeEnabled && !compatibleSlotItemSizeLink(object,*objects.at(link->itemId))))) throw E_INVALIDARG;
            }
        }
        if (validatedGraph) *validatedGraph=std::move(graph);
        return S_OK;
    } catch (HRESULT hr) { return hr; } catch (...) { return E_INVALIDARG; }
}
inline HRESULT validateSceneCandidate(const ProbeState& state,std::vector<unsigned char>* preparedBytes=nullptr,bool managed=true,
    std::optional<nlohmann::json> metadata={}) {
    auto candidate=state;
    if (managed) if (const auto hr=normalizePointerPolicy(candidate);FAILED(hr)) return hr;
    if (const auto hr=validateSceneContent(candidate,true,nullptr,metadata?&*metadata:nullptr);FAILED(hr)) return hr;
    std::vector<unsigned char> encoded;
    return encodeProbeStateWithMetadata(candidate,preparedBytes?*preparedBytes:encoded,std::move(metadata));
}
inline constexpr char personalGalleryMetadataKey[]="personalGallery";
inline void reconcileSceneSlotItemSizeLinks(ProbeState& state) {
    if (std::none_of(state.objects.begin(),state.objects.end(),[](const auto& object) {
        return object.custom.slot && object.custom.slot->itemSizeLink;
    })) return;
    std::map<ObjectId,const SavedObject*> objects;
    std::set<ObjectLink> links(state.links.begin(),state.links.end());
    for (const auto& object:state.objects) objects.emplace(object.id,&object);
    for (auto& object:state.objects) if (object.custom.slot && object.custom.slot->itemSizeLink) {
        auto& link=object.custom.slot->itemSizeLink;
        if (!link->valid()) continue;
        const auto item=objects.find(link->itemId);
        if (!object.componentEnabled(ComponentType::Slot) || item==objects.end() ||
            !links.contains({object.id,link->itemId}) || !item->second->custom.item ||
            !item->second->componentEnabled(ComponentType::Item)) link.reset();
    }
}

inline void reconcileSceneOwnership(ProbeState& state,const std::set<ObjectId>& removed={},nlohmann::json* parsedMetadata=nullptr) {
    reconcileSceneSlotItemSizeLinks(state);
    std::erase_if(state.audio.events,[&](const auto& binding) {
        return removed.contains(binding.objectId) || std::none_of(state.objects.begin(),state.objects.end(),[&](const auto& object) {
            return object.id==binding.objectId && object.basic.audioPlayback.has_value();
        });
    });
    std::erase_if(state.eventBindings,[&](const auto& binding) { return removed.contains(binding.objectId); });
    const auto reconcile=[&](LaunchAction& action) {
        if (!isObjectAction(action)) return;
        if (auto target=parseObjectAction(action.path);target && removed.contains(target->id)) {
            const auto confirm=action.confirmBeforeRun; target->id=UINT64_MAX;
            action=makeObjectAction(*target); action.confirmBeforeRun=confirm;
        }
    };
    for (auto& object:state.objects) {
        if (object.custom.objectGroup && object.custom.objectGroup->publicPrefab)
            for (auto& [_,baseline]:object.custom.objectGroup->publicPrefab->appliedDefaults)
                if (removed.contains(baseline.itemId)) baseline.itemId=missingPublicGroupItem;
        if (object.basic.clickAction) reconcile(*object.basic.clickAction);
        if (object.basic.hoverSend) std::erase_if(object.basic.hoverSend->targetIds,
            [&](ObjectId id){return removed.contains(id);});
        if (object.custom.item && object.custom.item->tooltip) {
            auto& tooltip=*object.custom.item->tooltip;
            if (removed.contains(tooltip.displayObjectId)) tooltip.displayObjectId=0;
            if (removed.contains(tooltip.textObjectId)) tooltip.textObjectId=0;
        }
        if (object.custom.slotPresentation && object.custom.slotPresentation->sourceGroupId &&
            removed.contains(*object.custom.slotPresentation->sourceGroupId)) {
            object.custom.slotPresentation->sourceGroupId.reset();
            object.custom.slotPresentation->sourceEnabled=false;
        }
    }
    if (state.libraryMetadata.empty()) return;
    std::optional<nlohmann::json> localMetadata;
    if (!parsedMetadata) parsedMetadata=&localMetadata.emplace(parseSceneLibraryMetadata(state.libraryMetadata));
    auto& meta=*parsedMetadata;
    if (!meta.is_object() || meta.value("version",0)!=2 || !meta.contains("instances") || !meta["instances"].is_array())
        throw E_INVALIDARG;
    std::set<ObjectId> live; for (const auto& object:state.objects) live.insert(object.id);
    if (const auto layer=meta.find(personalGalleryMetadataKey);layer!=meta.end()) {
        std::set<ObjectId> images;
        for (const auto& object:state.objects) if (object.basic.image) images.insert(object.id);
        const auto prune=[](nlohmann::json& entries,const std::set<ObjectId>& owners) {
            for (auto entry=entries.begin();entry!=entries.end();)
                if (!owners.contains(stateUnsigned(nlohmann::json(entry.key())))) entry=entries.erase(entry);
                else ++entry;
        };
        prune(layer->at("images"),images);
        prune(layer->at("geometry"),live);
        const auto keys=layer->find("visualKeys");
        if (layer->at("images").empty() && layer->at("geometry").empty() &&
            (keys==layer->end() || keys->empty())) meta.erase(layer);
    }
    auto& instances=meta["instances"];
    std::set<std::string> liveOriginOwners;
    if (!removed.empty() && meta.contains("editMode")) {
        for (const auto& [id,origin]:meta.at("editMode").at("objects").items())
            if (live.contains(stateUnsigned(id))) liveOriginOwners.insert(origin.at("instanceId").get<std::string>());
    }
    for (auto it=instances.begin();it!=instances.end();) {
        auto& instance=*it;
        if (!instance.contains("elements") || !instance["elements"].is_object()) throw E_INVALIDARG;
        bool anyLive=false,explicitlyChanged=false;
        auto tombstones=instance.value("tombstones",nlohmann::json::array());
        if (!tombstones.is_array()) throw E_INVALIDARG;
        for (const auto& [stable,runtime]:instance["elements"].items()) {
            const auto id=runtime.get<ObjectId>(); anyLive=anyLive || live.contains(id);
            if (!removed.contains(id)) continue;
            explicitlyChanged=true;
            const auto stableId=std::stoull(stable);
            if (std::find(tombstones.begin(),tombstones.end(),nlohmann::json(stableId))==tombstones.end()) tombstones.push_back(stableId);
        }
        if (const auto attachments=instance.find("attachmentIds");attachments!=instance.end()) {
            if (!attachments->is_array()) throw E_INVALIDARG;
            for (auto attachment=attachments->begin();attachment!=attachments->end();) {
                const auto id=stateUnsigned(*attachment);
                if (live.contains(id)) {
                    anyLive=true;
                    ++attachment;
                } else {
                    attachment=attachments->erase(attachment);
                    explicitlyChanged=explicitlyChanged || removed.contains(id);
                }
            }
            if (attachments->empty()) instance.erase(attachments);
        }
        if (!anyLive && explicitlyChanged && !liveOriginOwners.contains(instance.at("id").get<std::string>())) {
            it=instances.erase(it);
            continue;
        }
        if (!tombstones.empty()) instance["tombstones"]=std::move(tombstones);
        ++it;
    }
    state.libraryMetadata=meta.dump();
}
enum class SceneInputPolicy { Normalize, PreservePointerPolicy, AssetSource, AssetPackage, AssetSourceWithDerivedSlotPositions };
enum class SceneCandidateEncoding { Verify, DeferToCommit };
inline HRESULT prepareSceneCandidate(ProbeState& state,const std::wstring& background={},std::vector<unsigned char>* preparedBytes=nullptr,
    SceneInputPolicy inputPolicy=SceneInputPolicy::Normalize,SceneCandidateEncoding encoding=SceneCandidateEncoding::Verify,
    std::optional<nlohmann::json> metadata={}) {
    try {
        auto candidate=state;
        metadata=initializeSceneIdentityAndReadMetadata(candidate,std::move(metadata));
        auto* parsedMetadata=metadata?&*metadata:nullptr;
        pruneImageVisuals(candidate,parsedMetadata); projectImageVisuals(candidate);
        if (const auto hr=resolveObjectOutlines(candidate);FAILED(hr)) return hr;
        ObjectGraph graph;
        if (const auto hr=validateSceneContent(candidate,false,&graph,parsedMetadata);FAILED(hr)) return hr;
        const bool captureAssetSlotPositions=inputPolicy==SceneInputPolicy::AssetSourceWithDerivedSlotPositions;
        const bool assetSource=inputPolicy==SceneInputPolicy::AssetSource || captureAssetSlotPositions;
        const auto transformPolicy=assetSource?ObjectTransformPolicy::Preserve:ObjectTransformPolicy::Whole;
        const bool preserveAssetValues=assetSource || inputPolicy==SceneInputPolicy::AssetPackage;
        std::vector<SceneObject> objects;
        objects.reserve(candidate.objects.size());
        for (const auto& saved:candidate.objects) {
            auto object=restoreObject(saved);
            if (transformPolicy==ObjectTransformPolicy::Whole) normalizeSceneObjectTransform(object);
            objects.push_back(std::move(object));
        }
        std::set<ObjectId> moved;
        normalizeSlotGroups(objects,graph,candidate.nextObjectId,background,moved,transformPolicy,!preserveAssetValues);
        normalizeHoverCallReferences(objects);
        if (!moved.empty()) {
            const auto find=[&](ObjectId id)->const SceneObject* {
                const auto object=std::ranges::find(objects,id,&SceneObject::id);
                return object==objects.end()?nullptr:&*object;
            };
            for (auto& object:objects) detachStaleSlotItemSizeLink(object,graph,find);
        }
        // Text dimensions here are the saved common box. Live edit/load paths
        // measure text before this candidate is prepared.
        // Exact package verification retains the declared record shape.
        // The live projection captures missing Item position ratios after admission.
        const auto slotPositionPolicy=preserveAssetValues && !captureAssetSlotPositions?
            SlotItemPositionPolicy::Preserve:SlotItemPositionPolicy::CaptureMissing;
        if (!resolveChildSizes(objects,graph,ChildSizeLinkPolicy::RejectInvalid,nullptr,transformPolicy,
            ChildSizeSceneScope::Complete,slotPositionPolicy)) return E_INVALIDARG;
        std::set<ObjectId> remaining,removed;
        for (const auto& object:objects) remaining.insert(object.id);
        for (const auto& object:candidate.objects) if (!remaining.contains(object.id)) removed.insert(object.id);
        candidate.objects.clear();
        for (const auto& object:objects) candidate.objects.push_back(saveObject(object));
        pruneImageVisuals(candidate,parsedMetadata); projectImageVisuals(candidate);
        candidate.links.assign(graph.links().begin(),graph.links().end());
        reconcileSceneOwnership(candidate,removed,parsedMetadata);
        std::set<ObjectId> members;
        if (inputPolicy==SceneInputPolicy::Normalize)
            if (const auto code=normalizePointerPolicy(candidate);FAILED(code)) return code;
        const auto hr=encoding==SceneCandidateEncoding::DeferToCommit && !preparedBytes?
            validateSceneContent(candidate,true,nullptr,parsedMetadata):
            validateSceneCandidate(candidate,preparedBytes,inputPolicy==SceneInputPolicy::Normalize,std::move(metadata));
        if (FAILED(hr)) return hr;
        state=std::move(candidate); return S_OK;
    } catch (HRESULT hr) { return hr; } catch (...) { return E_INVALIDARG; }
}
inline void appendPersonalGalleryUnderlayPaths(const nlohmann::json& metadata,std::vector<std::wstring>& paths) {
    const auto layer=metadata.find(personalGalleryMetadataKey);
    if (layer==metadata.end()) return;
    for (const auto& entry:layer->at("images")) {
        const auto& text=entry.at("base").get_ref<const std::string&>();
        if (!text.empty()) paths.push_back(std::filesystem::path(std::u8string(text.begin(),text.end())).wstring());
    }
}
inline void appendObjectResourcePaths(const SavedObject& object,std::vector<std::wstring>& paths) {
    if (object.basic.image && !object.basic.image->path.empty()) paths.push_back(object.basic.image->path);
    if (object.basic.audioPlayback && !object.basic.audioPlayback->path.empty()) paths.push_back(object.basic.audioPlayback->path);
    if (object.custom.indicatorBar && !object.custom.indicatorBar->emptyImagePath.empty())
        paths.push_back(object.custom.indicatorBar->emptyImagePath);
    if (object.basic.text && !object.basic.text->font.path.empty()) paths.push_back(object.basic.text->font.path);
}
inline std::vector<std::wstring> sceneResourcePaths(const ProbeState& state) {
    std::vector<std::wstring> result;
    for (const auto& playlist:state.audio.playlists) for (const auto& path:playlist.tracks) result.push_back(path);
    for (const auto& definition:state.particleDefinitions) if (!definition.config.imagePath.empty())
        result.push_back(definition.config.imagePath);
    for (const auto& object:state.objects) appendObjectResourcePaths(object,result);
    if (!state.libraryMetadata.empty()) {
        const auto metadata=parseSceneLibraryMetadata(state.libraryMetadata);
        appendPersonalGalleryUnderlayPaths(metadata,result);
        for (const auto& instance:metadata.value("instances",nlohmann::json::array())) {
            if (instance.contains("packagePath") && instance["packagePath"].is_string()) {
                const auto path=instance["packagePath"].get<std::string>();
                result.push_back(std::filesystem::path(std::u8string(path.begin(),path.end())).wstring());
            }
            if (!instance.contains("baseline") || !instance["baseline"].is_object()) continue;
            for (const auto& playlist:instance["baseline"].value("audioPlaylists",nlohmann::json::array()))
                for (const auto& path:playlist.at("tracks")) result.push_back(std::filesystem::path(std::u8string(path.get_ref<const std::string&>().begin(),path.get_ref<const std::string&>().end())).wstring());
            for (const auto& definition:instance["baseline"].value("particleDefinitions",nlohmann::json::array())) {
                const auto path=definition.at("config").value("imagePath",std::string{});
                if (!path.empty()) result.push_back(std::filesystem::path(std::u8string(path.begin(),path.end())).wstring());
            }
            for (const auto& object:instance["baseline"].value("objects",nlohmann::json::array())) {
                if (!object.contains("components") || !object["components"].is_object() ||
                    !object["components"].contains("basic") || !object["components"]["basic"].is_object()) continue;
                const auto& basic=object["components"]["basic"];
                if (basic.contains("audioPlayback") && basic["audioPlayback"].is_object()) {
                    const auto path=basic["audioPlayback"].value("path",std::string{});
                    if (!path.empty()) result.push_back(std::filesystem::path(std::u8string(path.begin(),path.end())).wstring());
                }
                if (basic.contains("text") && basic["text"].is_object()) {
                    const auto path=basic["text"].at("font").value("path",std::string{});
                    if (!path.empty()) result.push_back(std::filesystem::path(std::u8string(path.begin(),path.end())).wstring());
                }
                if (!basic.contains("image") || !basic["image"].is_object() || !basic["image"].contains("path")) continue;
                const auto path=basic["image"]["path"].get<std::string>();
                if (!path.empty()) result.push_back(std::filesystem::path(std::u8string(path.begin(),path.end())).wstring());
            }
        }
    }
    return result;
}
enum class SceneChangeKind { Properties, Composition, Ownership, Environment, Selection };
struct SceneEditTransaction {
    ProbeState before,candidate;
    // Bound to candidate by prepare(); the state writer consumes these exact
    // validated bytes instead of normalizing and serializing it a second time.
    std::vector<unsigned char> encodedCandidate;
    std::vector<SceneChangeKind> changes;
    std::vector<std::wstring> leases;
    static bool sameSnapshot(ProbeState expected,ProbeState current) {
        // Both the object count and the ordered links are written verbatim.
        if (expected.objects.size()!=current.objects.size() || expected.links!=current.links) return false;
        const auto highwater=std::max(expected.nextObjectId,current.nextObjectId);
        expected.nextObjectId=current.nextObjectId=highwater;
        // Asset stable IDs obey the same identity fence as runtime IDs. A
        // history traversal may retain newer allocators without changing the
        // object membership or any authored value represented by that entry.
        if (expected.libraryMetadata!=current.libraryMetadata && !expected.libraryMetadata.empty() && !current.libraryMetadata.empty()) {
            try {
                auto left=parseSceneLibraryMetadata(expected.libraryMetadata),right=parseSceneLibraryMetadata(current.libraryMetadata);
                bool normalized=false;
                if (left.is_object() && right.is_object() && left.contains("instances") && right.contains("instances") &&
                    left.at("instances").is_array() && right.at("instances").is_array())
                    for (auto& before:left.at("instances")) for (auto& after:right.at("instances"))
                        if (before.is_object() && after.is_object() && before.contains("id") && after.contains("id") &&
                            before.contains("assetId") && after.contains("assetId") && before.at("id")==after.at("id") &&
                            before.at("assetId")==after.at("assetId"))
                            for (const auto* field:{"nextStableId"}) {
                                if (!before.contains(field) && !after.contains(field)) continue;
                                const auto high=std::max(before.contains(field)?stateUnsigned(before.at(field)):std::uint64_t{1},
                                    after.contains(field)?stateUnsigned(after.at(field)):std::uint64_t{1});
                                before[field]=after[field]=high;normalized=true;
                            }
                if (normalized) {expected.libraryMetadata=left.dump();current.libraryMetadata=right.dump();}
            } catch (...) {return false;}
        }
        expected.generation=current.generation=0;
        std::vector<unsigned char> expectedBytes,currentBytes;
        return SUCCEEDED(encodeProbeState(expected,expectedBytes)) && SUCCEEDED(encodeProbeState(current,currentBytes)) && expectedBytes==currentBytes;
    }
    enum class ResourceLeases { Collect, Skip };
    HRESULT prepare(ProbeState next,ResourceLeases resourceLeases=ResourceLeases::Collect) {
        if (next.sceneId!=before.sceneId || next.generation<before.generation) return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        next.nextObjectId=std::max(next.nextObjectId,before.nextObjectId);
        std::set<ObjectId> removed,live;
        for (const auto& object:next.objects) live.insert(object.id);
        for (const auto& object:before.objects) if (!live.contains(object.id)) removed.insert(object.id);
        std::optional<nlohmann::json> metadata;
        try {
            if (!next.libraryMetadata.empty()) metadata.emplace(parseSceneLibraryMetadata(next.libraryMetadata));
            reconcileSceneOwnership(next,removed,metadata?&*metadata:nullptr);
        } catch (...) { return E_INVALIDARG; }
        std::vector<unsigned char> preparedBytes;
        if (const auto code=finalizePointerPolicy(before,next);FAILED(code)) return code;
        const auto hr=prepareSceneCandidate(next,{},&preparedBytes,SceneInputPolicy::Normalize,
            SceneCandidateEncoding::Verify,std::move(metadata));
        if (FAILED(hr)) return hr;
        changes={SceneChangeKind::Properties};
        if (before.objects.size()!=next.objects.size() || before.links!=next.links) changes.push_back(SceneChangeKind::Composition);
        if (before.libraryMetadata!=next.libraryMetadata) changes.push_back(SceneChangeKind::Ownership);
        if (before.selectedId!=next.selectedId) changes.push_back(SceneChangeKind::Selection);
        if (before.framesPerSecond!=next.framesPerSecond) changes.push_back(SceneChangeKind::Environment);
        if (resourceLeases==ResourceLeases::Collect) {
            leases=sceneResourcePaths(before);
            const auto after=sceneResourcePaths(next);
            leases.insert(leases.end(),after.begin(),after.end());
        } else leases.clear();
        // Object count and links are encoded verbatim, so a composition change
        // cannot be a no-op. Avoid two full-scene encodes for Slot transfers.
        if (before.objects.size()==next.objects.size() && before.links==next.links) {
            auto comparable=next; comparable.generation=before.generation;
            std::vector<unsigned char> beforeBytes,afterBytes;
            if (SUCCEEDED(encodeProbeState(before,beforeBytes)) && SUCCEEDED(encodeProbeState(comparable,afterBytes)) && beforeBytes==afterBytes) changes.clear();
        }
        candidate=std::move(next); encodedCandidate=std::move(preparedBytes); return S_OK;
    }
    ProbeState inverse() const {
        auto state=before; state.nextObjectId=std::max(state.nextObjectId,candidate.nextObjectId);
        return state;
    }
    HRESULT reverse(const ProbeState& current,ProbeState& restored) const {
        if (current.sceneId!=candidate.sceneId || current.generation!=candidate.generation || current.generation==UINT64_MAX ||
            !sameSnapshot(candidate,current))
            return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto next=inverse(); next.generation=current.generation+1; next.nextObjectId=std::max(next.nextObjectId,current.nextObjectId);
        const auto code=prepareSceneCandidate(next); if (SUCCEEDED(code)) restored=std::move(next); return code;
    }
    HRESULT reapply(const ProbeState& current,ProbeState& restored) const {
        if (current.sceneId!=candidate.sceneId || candidate.generation>=UINT64_MAX-1 ||
            current.generation!=candidate.generation+1 || !sameSnapshot(inverse(),current))
            return HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto next=candidate; next.generation=current.generation+1; next.nextObjectId=std::max(next.nextObjectId,current.nextObjectId);
        const auto code=prepareSceneCandidate(next); if (SUCCEEDED(code)) restored=std::move(next); return code;
    }
};
}
