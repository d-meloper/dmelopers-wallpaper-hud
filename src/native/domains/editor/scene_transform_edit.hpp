#pragma once

#include "native/domains/persistence/scene_snapshot.hpp"
#include "batch_component_edit.hpp"
#include "core/angle.hpp"
#include "core/transforms.hpp"

namespace hud {

inline bool sceneTransformSizeField(ProjectProperty field) {
    return field==ProjectProperty::Width || field==ProjectProperty::Height;
}

inline bool sceneTransformPositionField(ProjectProperty field) {
    return field==ProjectProperty::X || field==ProjectProperty::Y;
}

inline bool validSceneTransformInput(ProjectProperty field,double value) {
    if (!std::isfinite(value)) return false;
    switch (field) {
    case ProjectProperty::Scale: return value>0;
    case ProjectProperty::Width: case ProjectProperty::Height: return value>=1 && value==wholeObjectUnit(value);
    case ProjectProperty::X: case ProjectProperty::Y: case ProjectProperty::Rotation: return value==wholeObjectUnit(value);
    default: return false;
    }
}

struct SceneTransformRestrictions {
    bool managedCell{},managedIndicator{},linkedWidth{},linkedHeight{},linkedSlotSize{};

    const char* reason(ProjectProperty field,bool resizeLinkedSlot=false) const {
        if (managedIndicator) return "managed-indicator";
        if (managedCell && (field==ProjectProperty::X || field==ProjectProperty::Y)) return "managed-position";
        if (managedCell && field==ProjectProperty::Scale) return "managed-scale";
        if (linkedSlotSize && !resizeLinkedSlot && sceneTransformSizeField(field)) return "linked-slot-size";
        if ((field==ProjectProperty::Width && linkedWidth) || (field==ProjectProperty::Height && linkedHeight))
            return "linked-size";
        return nullptr;
    }

    bool canResizeBoth(bool resizeLinkedSlot=false) const {
        return !reason(ProjectProperty::Width,resizeLinkedSlot) && !reason(ProjectProperty::Height,resizeLinkedSlot);
    }
};

inline std::optional<ObjectId> sceneSlotItemSizeTarget(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId slotId) {
    return slotItemSizeTarget(graph,slotId,[&](ObjectId id) {return scene.object(id);});
}

inline const SlotItemSizeLink* activeSlotItemSizeLink(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId slotId) {
    return activeSlotItemSizeBinding(graph,slotId,[&](ObjectId id) {return scene.object(id);});
}

inline std::optional<ObjectId> sceneSlotForItem(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId itemId) {
    const auto slot=graph.parent(itemId);
    return slot && sceneSlotItemSizeTarget(scene,graph,*slot)==itemId?slot:std::nullopt;
}

inline SlotItemPositionRatios sceneSlotItemPosition(const Object& slot,const Object& item,ObjectId itemId,
    const std::optional<SlotItemSizeLink>& link) {
    if (link && link->itemId==itemId && link->positionRatios) return *link->positionRatios;
    return slotItemPositionRatios(slot,item);
}

inline SlotItemPositionRatios sceneSlotItemPosition(const SavedObject& slot,const SavedObject& item) {
    return sceneSlotItemPosition(slot.transform,item.transform,item.id,slot.custom.slot->itemSizeLink);
}

inline bool canEnableSlotItemSizeLink(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId slotId) {
    const auto target=sceneSlotItemSizeTarget(scene,graph,slotId);
    const auto* item=target?scene.object(*target):nullptr;
    const auto* slot=scene.object(slotId);
    return slot && item && compatibleSlotItemSizeLink(*slot,*item);
}

inline SavedObject planSlotItemSizeLink(const SceneSnapshot& scene,const ObjectGraph& graph,ObjectId slotId,bool enabled) {
    const auto* current=scene.object(slotId);
    if (!current || !current->custom.slot) throw E_ACCESSDENIED;
    auto replacement=*current;
    const auto target=sceneSlotItemSizeTarget(scene,graph,slotId);
    const auto* item=target?scene.object(*target):nullptr;
    if (!item || (enabled && !compatibleSlotItemSizeLink(*current,*item))) throw E_ACCESSDENIED;
    auto link=captureSlotItemLink(*current,*item,enabled);
    link.positionRatios=sceneSlotItemPosition(*current,*item);
    if (!link.valid()) throw E_INVALIDARG;
    replacement.custom.slot->itemSizeLink=link;
    return replacement;
}

inline SceneTransformRestrictions sceneTransformRestrictions(const SceneSnapshot& scene,const ObjectGraph& graph,
    const SavedObject& object) {
    const auto find=[&](ObjectId id) {return scene.object(id);};
    const auto* size=activeChildSizeBinding(object);
    const auto slotLinked=hasSlotLinkedSize(graph,object.id,find);
    return {objectGroupOwnsChild(graph,object.id,find),batchManagedIndicatorChild(graph,object.id,find),
        size && size->widthEnabled,size && size->heightEnabled,slotLinked};
}

inline bool sceneTransformCanDriveLinkedSlot(const SceneSnapshot& scene,const ObjectGraph& graph,const SavedObject& slot) {
    const auto* link=activeSlotItemSizeLink(scene,graph,slot.id);
    const auto* item=link && link->sizeEnabled?scene.object(link->itemId):nullptr;
    return item && compatibleSlotItemSizeLink(slot,*item) && sceneTransformRestrictions(scene,graph,*item).canResizeBoth();
}

inline bool canEditSceneTransformSize(const SceneSnapshot& scene,const ObjectGraph& graph,const SavedObject& object,
    bool resizeLinkedSlot=false) {
    const auto restrictions=sceneTransformRestrictions(scene,graph,object);
    return restrictions.canResizeBoth(resizeLinkedSlot && restrictions.linkedSlotSize &&
        sceneTransformCanDriveLinkedSlot(scene,graph,object));
}

inline std::optional<TransformMap> readSceneTransformPaths(const SceneSnapshot& scene,const ObjectGraph& graph,
    std::span<const ObjectId> targets) {
    // Read accepted authoring poses. Transient presentation effects are not scene edits.
    return resolveTransformPaths(graph,targets,[&](ObjectId id,const Object*) -> std::optional<Object> {
        if (const auto* object=scene.object(id)) return object->transform;
        return std::nullopt;
    });
}

inline double sceneTransformValue(ProjectProperty field,const Object& world,const Object& local) {
    switch (field) {
    case ProjectProperty::X: return wholeObjectUnit(world.x);
    case ProjectProperty::Y: return wholeObjectUnit(world.y);
    case ProjectProperty::Rotation: return displayAngleDegrees(wholeObjectUnit(world.rotation));
    case ProjectProperty::Width: return local.width;
    case ProjectProperty::Height: return local.height;
    case ProjectProperty::Scale: return local.scale;
    default: throw E_INVALIDARG;
    }
}

inline bool sceneTransformValuesMatch(ProjectProperty field,double first,double second) {
    return field==ProjectProperty::Rotation?sameAngleDirection(first,second):first==second;
}

inline double sceneTransformStep(ProjectProperty field,const Object* parent) {
    if (parent && (field==ProjectProperty::X || field==ProjectProperty::Y))
        return std::max(1.0,std::ceil(parent->scale));
    return field==ProjectProperty::Scale?0.01:1.0;
}

template<class LocalTransform>
std::optional<double> commonSceneTransformValue(std::span<const ObjectId> targets,const TransformMap& world,
    ProjectProperty field,LocalTransform&& localTransform,bool localSpace=false) {
    std::optional<double> common;
    bool mixed=false;
    for (const auto id:targets) {
        const auto& local=localTransform(id);
        const auto value=sceneTransformValue(field,localSpace?local:world.at(id),local);
        if (!std::isfinite(value)) throw E_INVALIDARG;
        if (!common) common=value;
        else if (!sceneTransformValuesMatch(field,*common,value)) mixed=true;
    }
    return mixed?std::nullopt:common;
}

struct SceneTransformEditPlan {
    std::vector<SavedObject> objects;
    std::optional<double> value;
    bool prepareScene{};
};

using SceneObjectSize=resize_geometry::Size;
using SceneObjectSizes=std::map<ObjectId,SceneObjectSize>;

inline SceneObjectSize sceneObjectSize(const Object& object) { return {object.width,object.height}; }

struct SlotItemResizeBasis {
    SlotItemSizeLink link;
    SceneObjectSize slotSize,itemSize;
    bool operator==(const SlotItemResizeBasis&) const = default;
};
using SlotItemResizeBases=std::map<ObjectId,SlotItemResizeBasis>;

inline SlotItemResizeBasis currentSlotItemResizeBasis(const SlotItemSizeLink& link,const SavedObject& slot,
    const SavedObject& item) {
    return {link,sceneObjectSize(slot.transform),sceneObjectSize(item.transform)};
}

inline SlotItemResizeBases captureSceneSlotItemResizeBases(const SceneSnapshot& scene,const ObjectGraph& graph,
    const std::set<ObjectId>& targets) {
    SlotItemResizeBases bases;
    const auto capture=[&](ObjectId slotId,std::optional<ObjectId> itemId) {
        if (bases.contains(slotId)) return;
        const auto* link=activeSlotItemSizeLink(scene,graph,slotId);
        if (!link || !link->sizeEnabled || (itemId && *itemId!=link->itemId)) return;
        const auto* slot=scene.object(slotId);
        const auto* item=scene.object(link->itemId);
        if (!slot || !item) throw E_INVALIDARG;
        bases.emplace(slotId,currentSlotItemResizeBasis(*link,*slot,*item));
    };
    for (const auto id:targets) {
        capture(id,std::nullopt);
        if (const auto slot=graph.parent(id)) capture(*slot,id);
    }
    return bases;
}

struct SceneAnchoredTransformEdit {
    Point localCentre;
    std::optional<SceneObjectSize> size;
    bool resizeLinkedSlot{};
    bool keepSlotSize{};
    bool stretchItemImage{};
};

struct SceneTransformEditRequest {
    std::optional<ProjectProperty> field;
    double value{};
    SceneObjectSizes sizes;
    bool localSpace{};
    bool slotPositionPercent{};
    bool resizeLinkedSlot{};
    SlotItemResizeBases linkedResizeBases{};
    std::optional<std::map<ObjectId,SceneAnchoredTransformEdit>> anchored;
    std::optional<SlotItemPositionRatios> slotPositionRatios;
};

inline void positionSlotItemAfterResize(const SavedObject& previousSlot,const SavedObject& previousItem,
    SavedObject& slot,SavedObject& item) {
    auto& link=slot.custom.slot->itemSizeLink;
    if (!link) link=captureSlotItemLink(previousSlot,previousItem,false);
    else if (!link->positionRatios) link->positionRatios=sceneSlotItemPosition(previousSlot,previousItem);
    if (link->itemId!=item.id || !link->valid() || !applySlotItemPosition(*link->positionRatios,slot.transform,item.transform))
        throw E_INVALIDARG;
}

inline void validateAffectedSceneTransformPaths(const SceneSnapshot& scene,const ObjectGraph& graph,
    const TransformMap& proposed,const std::vector<SavedObject>& replacements) {
    struct Branch { Object world; std::vector<ObjectId> children; };
    std::set<ObjectId> scheduled;
    std::vector<Branch> pending;
    const auto finiteExtent=[](const Object& world) {
        return std::isfinite(world.width*world.scale) && std::isfinite(world.height*world.scale);
    };
    for (const auto& replacement:replacements) {
        const auto* previous=scene.object(replacement.id);
        if (!previous) throw E_INVALIDARG;
        const auto& world=proposed.at(replacement.id);
        if (!finiteExtent(world)) throw E_INVALIDARG;
        const auto& before=previous->transform;
        const auto& after=replacement.transform;
        if (before.x==after.x && before.y==after.y && before.rotation==after.rotation && before.scale==after.scale)
            continue;
        auto children=graph.children(replacement.id);
        if (!children.empty()) {
            scheduled.insert(replacement.id);
            pending.push_back({world,std::move(children)});
        }
    }
    // Include inactive descendants. The display may defer those poses, while
    // persistence always validates the full composed scene.
    while (!pending.empty()) {
        auto [world,children]=std::move(pending.back());
        pending.pop_back();
        for (const auto child:children) if (scheduled.insert(child).second) {
            const auto* local=scene.object(child);
            if (!local) throw E_INVALIDARG;
            const auto cached=proposed.find(child);
            auto pose=cached!=proposed.end()?cached->second:composeTransform(world,local->transform);
            if (!validTransform(pose) || !finiteExtent(pose)) throw E_INVALIDARG;
            auto next=graph.children(child);
            if (!next.empty()) pending.push_back({std::move(pose),std::move(next)});
        }
    }
}

inline SceneTransformEditPlan planSceneTransformEdit(const SceneSnapshot& scene,const ObjectGraph& graph,
    const std::set<ObjectId>& selection,const SceneTransformEditRequest& request) {
    const auto field=request.field;
    const auto requested=request.value;
    const bool anchored=request.anchored.has_value();
    const bool bothAxes=!request.sizes.empty();
    const bool editSize=bothAxes || (field && sceneTransformSizeField(*field));
    if (request.slotPositionPercent || request.slotPositionRatios) {
        const bool singleAxis=request.slotPositionPercent;
        if (selection.size()!=1 || anchored || bothAxes || (singleAxis && request.slotPositionRatios) ||
            (singleAxis ? !field || !sceneTransformPositionField(*field) || !std::isfinite(requested) : field.has_value()))
            throw E_INVALIDARG;
        const auto id=*selection.begin();
        const auto slotId=sceneSlotForItem(scene,graph,id);
        if (!slotId) throw E_ACCESSDENIED;
        auto item=*scene.object(id);
        auto slot=*scene.object(*slotId);
        const auto previous=sceneSlotItemPosition(slot,item);
        auto ratios=request.slotPositionRatios.value_or(previous);
        if (singleAxis) (*field==ProjectProperty::X?ratios.x:ratios.y)=requested/100;
        const auto restrictions=sceneTransformRestrictions(scene,graph,item);
        if (singleAxis ? restrictions.reason(*field)!=nullptr :
            (ratios.x!=previous.x && restrictions.reason(ProjectProperty::X)) ||
            (ratios.y!=previous.y && restrictions.reason(ProjectProperty::Y))) throw E_ACCESSDENIED;
        const auto value=singleAxis?std::optional(requested):std::nullopt;
        if (ratios==previous) return {{},value};
        auto& link=slot.custom.slot->itemSizeLink;
        if (!link) link=captureSlotItemLink(slot,item,false);
        link->positionRatios=ratios;
        if (!link->valid() || !applySlotItemPosition(ratios,slot.transform,item.transform)) throw E_INVALIDARG;
        const ObjectId targets[]{*slotId,id};
        const auto world=resolveTransformPaths(graph,targets,[&](ObjectId target,const Object*) -> std::optional<Object> {
            if (target==id) return item.transform;
            if (const auto* object=scene.object(target)) return object->transform;
            return std::nullopt;
        });
        if (!world) throw E_INVALIDARG;
        SceneTransformEditPlan result{{std::move(slot),std::move(item)},value};
        validateAffectedSceneTransformPaths(scene,graph,*world,result.objects);
        return result;
    }
    if (selection.empty()) throw E_INVALIDARG;
    if (anchored) {
        if (field || bothAxes || request.anchored->size()!=selection.size()) throw E_INVALIDARG;
    } else if ((field && !validSceneTransformInput(*field,requested)) || (!field && !bothAxes) ||
        (bothAxes && (request.sizes.size()!=selection.size() || (field && !sceneTransformSizeField(*field))))) {
        throw E_INVALIDARG;
    }
    const std::vector<ObjectId> targets(selection.begin(),selection.end());
    const auto original=anchored?std::optional<TransformMap>{}:readSceneTransformPaths(scene,graph,targets);
    if (!anchored && !original) throw E_INVALIDARG;
    SceneTransformEditPlan plan;
    plan.objects.reserve(targets.size());
    const auto stageSize=[&](const SavedObject& before,double width,double height,bool preserveCentre,
        std::optional<SceneObjectSize> originalSize={}) {
        auto replacement=before;
        if (originalSize) std::tie(replacement.transform.width,replacement.transform.height)=*originalSize;
        batchSetSize(replacement,width,height);
        if (preserveCentre) {
            replacement.transform.x=before.transform.x;
            replacement.transform.y=before.transform.y;
        }
        if (replacement.basic.rectangle && !replacement.basic.rectangle->valid()) throw E_INVALIDARG;
        const auto parentId=graph.parent(before.id);
        const auto* owner=parentId?scene.object(*parentId):nullptr;
        const auto* binding=owner?activeChildSizeBinding(*owner):nullptr;
        plan.prepareScene|=before.basic.text.has_value() || (binding && binding->childId==before.id);
        return replacement;
    };
    auto proposed=resolveTransformPaths(graph,targets,[&](ObjectId id,const Object* parent) -> std::optional<Object> {
        const auto* before=scene.object(id);
        if (!before) return std::nullopt;
        if (!selection.contains(id)) return before->transform;
        const auto restrictions=sceneTransformRestrictions(scene,graph,*before);
        const auto& previous=before->transform;
        if (anchored) {
            const auto found=request.anchored->find(id);
            if (found==request.anchored->end()) throw E_INVALIDARG;
            const auto& edit=found->second;
            const bool driveSlot=edit.resizeLinkedSlot && restrictions.linkedSlotSize &&
                sceneTransformCanDriveLinkedSlot(scene,graph,*before);
            const auto originalSize=savedObjectSize(*before);
            const auto [width,height]=edit.size.value_or(originalSize);
            const bool resized=width!=originalSize.first || height!=originalSize.second;
            if (resized) {
                if (!validSceneTransformInput(ProjectProperty::Width,width) ||
                    !validSceneTransformInput(ProjectProperty::Height,height)) throw E_INVALIDARG;
                if ((width!=originalSize.first && restrictions.reason(ProjectProperty::Width,driveSlot)) ||
                    (height!=originalSize.second && restrictions.reason(ProjectProperty::Height,driveSlot))) throw E_ACCESSDENIED;
            }
            auto local=previous;
            local.x=edit.localCentre.x; local.y=edit.localCentre.y;
            if ((local.x!=previous.x && restrictions.reason(ProjectProperty::X)) ||
                (local.y!=previous.y && restrictions.reason(ProjectProperty::Y))) throw E_ACCESSDENIED;
            if (!validTransform(local) || !wholeObjectTransform(local)) throw E_INVALIDARG;
            if (!resized && local==previous) return local;
            auto replacement=resized?stageSize(*before,width,height,true,originalSize):*before;
            if (resized && edit.stretchItemImage && replacement.item() && replacement.basic.image &&
                replacement.componentEnabled(ComponentType::Item) && replacement.componentEnabled(ComponentType::Image))
                replacement.item()->stretchImage=true;
            replacement.transform.x=local.x; replacement.transform.y=local.y;
            local=replacement.transform;
            plan.objects.push_back(std::move(replacement));
            return local;
        }
        const bool driveSlot=request.resizeLinkedSlot && editSize && restrictions.linkedSlotSize &&
            sceneTransformCanDriveLinkedSlot(scene,graph,*before);
        if (bothAxes ? !restrictions.canResizeBoth(driveSlot) : restrictions.reason(*field,driveSlot)!=nullptr)
            throw E_ACCESSDENIED;
        auto local=before->transform;
        if (editSize) {
            auto width=local.width,height=local.height;
            if (bothAxes) {
                const auto found=request.sizes.find(id);
                if (found==request.sizes.end()) throw E_INVALIDARG;
                std::tie(width,height)=found->second;
                if (!validSceneTransformInput(ProjectProperty::Width,width) ||
                    !validSceneTransformInput(ProjectProperty::Height,height)) throw E_INVALIDARG;
            } else if (field==ProjectProperty::Width) width=requested;
            else height=requested;
            if (width==local.width && height==local.height) return local;
            auto replacement=stageSize(*before,width,height,restrictions.managedCell || request.localSpace);
            local=replacement.transform;
            plan.objects.push_back(std::move(replacement));
            return local;
        }
        if (request.localSpace && (field==ProjectProperty::X || field==ProjectProperty::Y)) {
            (*field==ProjectProperty::X?local.x:local.y)=requested;
        } else if (field==ProjectProperty::X || field==ProjectProperty::Y) {
            // Both local axes can change below a rotated parent. Use the proposed
            // parent and retain the other original scene axis for this selection.
            auto desired=original->at(id);
            const auto previous=sceneTransformValue(*field,desired,before->transform);
            if (previous!=requested) (field==ProjectProperty::X?desired.x:desired.y)=requested;
            const auto relative=parent?relativeTransform(desired,*parent):desired;
            local.x=wholeObjectUnit(relative.x);
            local.y=wholeObjectUnit(relative.y);
        } else if (field==ProjectProperty::Rotation) {
            const auto angle=wholeObjectUnit(requested-(!request.localSpace && parent?parent->rotation:0));
            if (!sameAngleDirection(local.rotation,angle)) local.rotation=angle;
        } else {
            local.scale=requested;
        }
        if (local!=before->transform) {
            auto replacement=*before;
            replacement.transform=local;
            plan.objects.push_back(std::move(replacement));
        }
        return local;
    });
    if (!proposed) throw E_INVALIDARG;
    bool linkedGeometryChanged=false;
    const auto find=[&](ObjectId id) {return scene.object(id);};
    const auto resizeBasis=[&](const SlotItemSizeLink& link,const SavedObject& slot,const SavedObject& item) {
        const auto stable=request.linkedResizeBases.find(slot.id);
        if (stable==request.linkedResizeBases.end()) return currentSlotItemResizeBasis(link,slot,item);
        if (!stable->second.link.sizeEnabled || stable->second.link.itemId!=item.id) throw E_ACCESSDENIED;
        return stable->second;
    };
    const auto updatePairRatios=[](const SlotItemResizeBasis& basis,SavedObject& slot,const SavedObject& item) {
        auto& link=*slot.custom.slot->itemSizeLink;
        link.widthRatio=basis.link.widthRatio;
        link.heightRatio=basis.link.heightRatio;
        if (!updateSlotItemSizeRatios(link,slot.transform,item.transform)) throw E_INVALIDARG;
    };
    const auto resizeFollower=[&](SavedObject& follower,SceneObjectSize size) {
        if (sceneObjectSize(follower.transform)==size) return;
        const auto previous=follower.transform;
        batchSetSize(follower,size.first,size.second);
        follower.transform.x=previous.x;
        follower.transform.y=previous.y;
        if (follower.basic.rectangle && !follower.basic.rectangle->valid()) throw E_INVALIDARG;
        const auto parentId=graph.parent(follower.id);
        const auto* parent=parentId?scene.object(*parentId):nullptr;
        const auto* binding=parent?activeChildSizeBinding(*parent):nullptr;
        plan.prepareScene|=follower.basic.text.has_value() || (binding && binding->childId==follower.id);
    };
    const auto originalCount=plan.objects.size();
    for (std::size_t index=0;index<originalCount;++index) {
        auto item=plan.objects[index];
        const auto slotId=graph.parent(item.id);
        const auto* link=slotId?activeSlotItemSizeLink(scene,graph,*slotId):nullptr;
        if (!slotId || (link?link->itemId!=item.id:!anchored || sceneSlotItemSizeTarget(scene,graph,*slotId)!=item.id)) continue;
        const bool sizeLinked=link && link->sizeEnabled;
        const bool keepSlotSize=anchored && request.anchored->at(item.id).keepSlotSize;
        const auto& previousItem=*scene.object(item.id);
        const auto& previous=previousItem.transform;
        const bool moved=item.transform.x!=previous.x || item.transform.y!=previous.y;
        const bool resized=item.transform.width!=previous.width || item.transform.height!=previous.height;
        const bool positionEdited=moved && (anchored || (field && sceneTransformPositionField(*field)));
        if (!positionEdited && !(resized && sizeLinked)) continue;
        const auto pending=std::ranges::find(plan.objects,*slotId,&SavedObject::id);
        const auto& previousSlot=*scene.object(*slotId);
        auto slot=pending==plan.objects.end()?previousSlot:*pending;
        if (sizeLinked && !compatibleSlotItemSizeLink(slot,item)) throw E_INVALIDARG;
        if (sizeLinked && positionEdited && !anchored && !request.localSpace &&
            !selection.contains(*slotId) && !objectGroupOwnsChild(graph,*slotId,find)) {
            const auto pose=followLinkedItemPosition(slot.transform,previous,item.transform);
            if (!pose) throw E_INVALIDARG;
            slot.transform=*pose;
            item.transform.x=previous.x;
            item.transform.y=previous.y;
            plan.objects[index]=item;
        } else if (positionEdited && !anchored) {
            if (!rebaseEditedSlotItemPosition(*slot.custom.slot->itemSizeLink,slot.transform,previous,item.transform))
                throw E_INVALIDARG;
        }
        if (resized && sizeLinked) {
            const auto basis=resizeBasis(*link,previousSlot,previousItem);
            if (!keepSlotSize && !selection.contains(*slotId)) {
                const auto size=linkedFollowerSize(basis.itemSize,sceneObjectSize(item.transform),basis.slotSize);
                if (!size) throw E_INVALIDARG;
                resizeFollower(slot,*size);
            }
            // Keep the link consistent with the accepted dimensions even when the Slot did not follow.
            updatePairRatios(basis,slot,item);
        }
        // A gesture computes the Item centre together with its size. Rebase
        // the centre against the Slot after its linked size has been settled.
        if (anchored) {
            auto& rebase=slot.custom.slot->itemSizeLink;
            if (!rebase) rebase=captureSlotItemLink(slot,item,false);
            else if (sizeLinked && !keepSlotSize) rebase->positionRatios=slotItemPositionRatios(slot.transform,item.transform);
            else if (!rebaseEditedSlotItemPosition(*rebase,slot.transform,previous,item.transform)) throw E_INVALIDARG;
            if (!rebase->valid()) throw E_INVALIDARG;
        }
        if (pending==plan.objects.end()) plan.objects.push_back(std::move(slot));
        else *pending=std::move(slot);
        linkedGeometryChanged=true;
    }
    const auto resizeCount=plan.objects.size();
    for (std::size_t index=0;index<resizeCount;++index) {
        auto& slot=plan.objects[index];
        if (!slot.custom.slot) continue;
        const auto& before=*scene.object(slot.id);
        const bool slotResized=sceneObjectSize(slot.transform)!=sceneObjectSize(before.transform);
        const auto itemId=sceneSlotItemSizeTarget(scene,graph,slot.id);
        if (!itemId) continue;
        const auto& previousItem=*scene.object(*itemId);
        const auto pending=std::ranges::find(plan.objects,*itemId,&SavedObject::id);
        auto item=pending==plan.objects.end()?previousItem:*pending;
        const bool itemResized=sceneObjectSize(item.transform)!=sceneObjectSize(previousItem.transform);
        const auto* link=activeSlotItemSizeLink(scene,graph,slot.id);
        const bool sizeLinked=link && link->sizeEnabled;
        if (!slotResized && !(sizeLinked && itemResized)) continue;
        if (slotResized && sizeLinked && selection.contains(slot.id)) {
            const auto basis=resizeBasis(*link,before,previousItem);
            if (!selection.contains(item.id)) {
                const auto size=linkedFollowerSize(basis.slotSize,sceneObjectSize(slot.transform),basis.itemSize);
                if (!size) throw E_INVALIDARG;
                resizeFollower(item,*size);
            }
            updatePairRatios(basis,slot,item);
        }
        positionSlotItemAfterResize(before,previousItem,slot,item);
        if (pending==plan.objects.end()) plan.objects.push_back(std::move(item));
        else *pending=std::move(item);
        linkedGeometryChanged=true;
    }
    if (linkedGeometryChanged) {
        std::map<ObjectId,const SavedObject*> replacements;
        auto paths=targets;
        for (const auto& object:plan.objects) {
            replacements.emplace(object.id,&object);
            if (!selection.contains(object.id)) paths.push_back(object.id);
        }
        proposed=resolveTransformPaths(graph,paths,[&](ObjectId id,const Object*) -> std::optional<Object> {
            const auto replacement=replacements.find(id);
            if (replacement!=replacements.end()) return replacement->second->transform;
            if (const auto* object=scene.object(id)) return object->transform;
            return std::nullopt;
        });
        if (!proposed) throw E_INVALIDARG;
    }
    validateAffectedSceneTransformPaths(scene,graph,*proposed,plan.objects);
    if (!field) return plan;
    if ((request.localSpace && *field!=ProjectProperty::Rotation) || sceneTransformSizeField(*field) ||
        field==ProjectProperty::Scale) {
        plan.value=requested;
    } else {
        plan.value=commonSceneTransformValue(targets,*proposed,*field,[&](ObjectId id) -> const Object& {
            return scene.object(id)->transform;
        },request.localSpace);
    }
    return plan;
}

} // namespace hud
