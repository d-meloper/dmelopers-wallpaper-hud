#pragma once
#include "scene_object.hpp"
#include "native/domains/editor/resize_geometry.hpp"
#include <cstddef>
#include <map>
#include <set>
#include <tuple>
#include <vector>

namespace hud {
enum class ChildSizeLinkPolicy { RejectInvalid, DetachInvalid };

template<class FindObject>
inline bool objectGroupOwnsChild(const ObjectGraph& graph,ObjectId id,FindObject&& findObject) {
    const auto parent=graph.parent(id);
    const auto* object=parent?findObject(*parent):nullptr;
    if (!object || !object->custom.objectGroup) return false;
    const auto& group=*object->custom.objectGroup;
    return group.templateId==id || std::ranges::any_of(group.cells,[id](const auto& cell) {
        return cell.second==id;
    });
}

template<class SceneEntry>
inline const ChildSizeComponent* activeChildSizeBinding(const SceneEntry& object) {
    const auto& binding=object.basic.childSize;
    return binding && binding->childId && object.componentEnabled(ComponentType::ChildSize)?&*binding:nullptr;
}

template<class SceneEntry>
inline bool childSizeBlocksResize(const SceneEntry& object,const Object& current,double width,double height) {
    const auto* binding=activeChildSizeBinding(object);
    return binding && ((binding->widthEnabled && width!=current.width) ||
        (binding->heightEnabled && height!=current.height));
}

template<class FindObject>
inline std::optional<ObjectId> slotItemSizeTarget(const ObjectGraph& graph,ObjectId slotId,const FindObject& find) {
    const auto* slot=find(slotId);
    if (!slot || !slot->custom.slot || !slot->componentEnabled(ComponentType::Slot)) return {};
    std::optional<ObjectId> item;
    for (const auto child:graph.children(slotId)) {
        const auto* entry=find(child);
        if (!entry || !entry->custom.item || !entry->componentEnabled(ComponentType::Item)) continue;
        if (item) return {};
        item=child;
    }
    return item;
}

template<class SceneEntry>
inline bool compatibleSlotItemSizeLink(const SceneEntry& slot,const SceneEntry&) {
    const auto ownsAxis=[](const ChildSizeComponent* link) {return link && (link->widthEnabled || link->heightEnabled);};
    return !ownsAxis(activeChildSizeBinding(slot)) &&
        !(slot.basic.text && slot.basic.text->sizeMode==TextSizeMode::Automatic);
}

template<class SceneEntry>
inline bool slotItemSizeEnabledOnAttachment(const SceneEntry& slot,const SceneEntry& item,
    const std::optional<SlotItemSizeLink>& previous) {
    return (!previous || previous->sizeEnabled) && compatibleSlotItemSizeLink(slot,item);
}

template<class FindObject>
inline const SlotItemSizeLink* activeSlotItemSizeBinding(const ObjectGraph& graph,ObjectId slotId,const FindObject& find) {
    const auto* slot=find(slotId);
    if (!slot || !slot->custom.slot || !slot->custom.slot->itemSizeLink) return nullptr;
    const auto& link=*slot->custom.slot->itemSizeLink;
    return link.valid() && slotItemSizeTarget(graph,slotId,find)==link.itemId?&link:nullptr;
}

template<class FindObject>
inline bool hasSlotLinkedSize(const ObjectGraph& graph,ObjectId slotId,const FindObject& find) {
    const auto* link=activeSlotItemSizeBinding(graph,slotId,find);
    return link && link->sizeEnabled;
}

inline SlotItemPositionRatios slotItemPositionRatios(const Object& slot,const Object& item) {
    return {item.x/slot.width,item.y/slot.height};
}

template<class SavedEntry>
inline SlotItemSizeLink captureSlotItemLink(const SavedEntry& slot,const SavedEntry& item,bool sizeEnabled) {
    return {item.id,item.transform.width/slot.transform.width,item.transform.height/slot.transform.height,
        slotItemPositionRatios(slot.transform,item.transform),sizeEnabled};
}

template<class SavedEntry>
inline void initializeSlotItemLink(SavedEntry& slot,const SavedEntry& item) {
    if (!slot.custom.slot || !slot.componentEnabled(ComponentType::Slot) ||
        !item.custom.item || !item.componentEnabled(ComponentType::Item)) return;
    auto& previous=slot.custom.slot->itemSizeLink;
    const auto link=captureSlotItemLink(slot,item,slotItemSizeEnabledOnAttachment(slot,item,previous));
    if (!link.valid()) throw E_INVALIDARG;
    previous=link;
}

inline bool applySlotItemPosition(const SlotItemPositionRatios& ratios,const Object& slot,Object& item) {
    item.x=wholeObjectUnit(ratios.x*slot.width);
    item.y=wholeObjectUnit(ratios.y*slot.height);
    return validTransform(item);
}

inline bool rebaseEditedSlotItemPosition(SlotItemSizeLink& link,const Object& slot,const Object& previous,const Object& item) {
    const auto ratios=slotItemPositionRatios(slot,item);
    if (!link.positionRatios) link.positionRatios=ratios;
    else {
        if (item.x!=previous.x) link.positionRatios->x=ratios.x;
        if (item.y!=previous.y) link.positionRatios->y=ratios.y;
    }
    return link.valid();
}

inline std::optional<resize_geometry::Size> linkedFollowerSize(resize_geometry::Size originalDriver,
    resize_geometry::Size requestedDriver,resize_geometry::Size originalFollower) {
    if (!resize_geometry::valid(originalDriver) || !resize_geometry::valid(requestedDriver) ||
        !resize_geometry::valid(originalFollower)) return {};
    const auto originalArea=originalDriver.first*originalDriver.second;
    const auto requestedArea=requestedDriver.first*requestedDriver.second;
    const auto areaRatio=requestedArea/originalArea;
    if (areaRatio==1) return originalFollower;
    // Taking square roots first also supports sizes whose area exceeds double precision.
    const auto factor=std::isfinite(areaRatio) && areaRatio>0?std::sqrt(areaRatio):
        (std::sqrt(requestedDriver.first)/std::sqrt(originalDriver.first))*
        (std::sqrt(requestedDriver.second)/std::sqrt(originalDriver.second));
    if (!std::isfinite(factor) || factor<=0) return {};
    const auto width=originalFollower.first*factor,height=originalFollower.second*factor;
    if (!std::isfinite(width) || !std::isfinite(height)) return {};
    return resize_geometry::Size{wholeObjectSize(std::max(1.0,width)),wholeObjectSize(std::max(1.0,height))};
}

inline double linkedItemAxis(double slotSize,double ratio) {
    return wholeObjectSize(std::max(1.0,slotSize*ratio));
}

inline bool updateSlotItemSizeRatios(SlotItemSizeLink& link,const Object& slot,const Object& item) {
    auto next=link;
    // Retain the exact stored ratio while it still resolves to the accepted whole size.
    if (linkedItemAxis(slot.width,next.widthRatio)!=item.width) next.widthRatio=item.width/slot.width;
    if (linkedItemAxis(slot.height,next.heightRatio)!=item.height) next.heightRatio=item.height/slot.height;
    if (!next.valid() || linkedItemAxis(slot.width,next.widthRatio)!=item.width ||
        linkedItemAxis(slot.height,next.heightRatio)!=item.height) return false;
    link=next;
    return true;
}

inline std::optional<Object> linkedSlotTransform(const SlotItemSizeLink& link,const Object& item,Object slot) {
    const auto size=[](double source,double target,double ratio) {
        // Keep the accepted size when it already matches the rounded link.
        if (linkedItemAxis(target,ratio)==source) return target;
        return wholeObjectSize(std::max(1.0,source/ratio));
    };
    slot.width=size(item.width,slot.width,link.widthRatio);
    slot.height=size(item.height,slot.height,link.heightRatio);
    return validTransform(slot)?std::optional(std::move(slot)):std::nullopt;
}

inline std::optional<Object> followLinkedItemPosition(Object slot,const Object& previous,const Object& edited) {
    const auto delta=rotateScenePoint({(edited.x-previous.x)*slot.scale,(edited.y-previous.y)*slot.scale},slot.rotation);
    slot.x=wholeObjectUnit(slot.x+delta.x);
    slot.y=wholeObjectUnit(slot.y+delta.y);
    return validTransform(slot)?std::optional(std::move(slot)):std::nullopt;
}

inline void rebaseSlotItemSizeLink(SlotItemSizeLink& link,const Object& slot,double width,double height) {
    const auto rebaseSize=[](double ratio,double before,double after) {
        if (before==after) return ratio;
        const auto previous=before*ratio;
        const auto resized=previous/after;
        const auto size=wholeObjectSize(std::max(1.0,previous));
        // Keep the visible size if floating-point division crosses a half-DIP boundary.
        return resized>0 && linkedItemAxis(after,resized)==size?resized:size/after;
    };
    link.widthRatio=rebaseSize(link.widthRatio,slot.width,width);
    link.heightRatio=rebaseSize(link.heightRatio,slot.height,height);
    if (!link.valid()) throw E_INVALIDARG;
}

template<class SceneEntry>
inline bool hasObjectSizeBinding(const SceneEntry& object) {
    return object.basic.childSize || (object.custom.slot && object.custom.slot->itemSizeLink);
}

template<class SceneEntry,class FindObject>
inline bool detachStaleSlotItemSizeLink(SceneEntry& slot,const ObjectGraph& graph,const FindObject& find) {
    if (!slot.custom.slot || !slot.custom.slot->itemSizeLink ||
        !slot.custom.slot->itemSizeLink->valid() || activeSlotItemSizeBinding(graph,slot.id,find)) return false;
    slot.custom.slot->itemSizeLink.reset();
    return true;
}

// Resolve at edit, restore, and resource-preparation boundaries. ChildSize
// and Slot size links read from a child. Order by actual size dependencies so unrelated transform edges do not affect the result.
// Failure leaves every object unchanged. Only an explicit graph removal or
// reparenting edit should request DetachInvalid.
enum class ChildSizeSceneScope { Complete, Subtree };
enum class SlotItemPositionPolicy { CaptureMissing, Preserve };
inline bool resolveChildSizes(std::vector<SceneObject>& objects,const ObjectGraph& graph,
    ChildSizeLinkPolicy policy=ChildSizeLinkPolicy::RejectInvalid,std::set<ObjectId>* changed=nullptr,
    ObjectTransformPolicy transformPolicy=ObjectTransformPolicy::Whole,ChildSizeSceneScope scope=ChildSizeSceneScope::Complete,
    SlotItemPositionPolicy slotPositionPolicy=SlotItemPositionPolicy::CaptureMissing) {
    std::map<ObjectId,std::size_t> indices;
    std::vector<Object> proposed;
    proposed.reserve(objects.size());
    for (std::size_t i=0;i<objects.size();++i) {
        if (!indices.emplace(objects[i].id,i).second || !graph.contains(objects[i].id)) return false;
        proposed.push_back(objects[i].object);
    }
    if (scope==ChildSizeSceneScope::Complete) {
        for (const auto& link:graph.links())
            if (!indices.contains(link.parent) || !indices.contains(link.child)) return false;
    } else {
        for (const auto& object:objects) for (const auto child:graph.children(object.id))
            if (!indices.contains(child)) return false;
    }

    const auto find=[&](ObjectId id)->const SceneObject* {
        const auto entry=indices.find(id);
        return entry==indices.end()?nullptr:&objects[entry->second];
    };
    struct SizeSource {
        std::size_t index{};
        const ChildSizeComponent* child{};
        const SlotItemSizeLink* slot{};
    };
    std::vector<std::optional<SizeSource>> sources(objects.size());
    std::map<std::size_t,std::pair<std::size_t,SlotItemPositionRatios>> slotPositions;
    std::vector<bool> detachSlot(objects.size());
    std::map<std::size_t,SlotItemSizeLink> upgradedLinks;
    for (std::size_t i=0;i<objects.size();++i) {
        const auto& object=objects[i];
        if (const auto& link=object.basic.childSize;link && object.componentEnabled(ComponentType::ChildSize)) {
            if (!link->valid()) return false;
            const auto child=indices.find(link->childId);
            if (link->childId && child!=indices.end() && graph.parent(link->childId)==object.id &&
                !(object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic))
                sources[i]=SizeSource{child->second,&*link,{}};
        }
    }
    for (std::size_t i=0;i<objects.size();++i) {
        const auto& object=objects[i];
        if (!object.custom.slot || !object.custom.slot->itemSizeLink) continue;
        if (!object.custom.slot->itemSizeLink->valid()) return false;
        const auto* link=activeSlotItemSizeBinding(graph,object.id,find);
        if (!link) {
            if (policy==ChildSizeLinkPolicy::RejectInvalid) return false;
            detachSlot[i]=true;
            continue;
        }
        const auto item=indices.at(link->itemId);
        if (link->sizeEnabled && !compatibleSlotItemSizeLink(object,objects[item])) return false;
        if (!link->positionRatios && slotPositionPolicy==SlotItemPositionPolicy::CaptureMissing) {
            auto& upgraded=upgradedLinks.emplace(i,*link).first->second;
            upgraded.positionRatios=slotItemPositionRatios(object.object,objects[item].object);
            if (!upgraded.valid()) return false;
            link=&upgraded;
        }
        if (link->sizeEnabled) sources[i]=SizeSource{item,{},link};
        if (link->positionRatios && slotPositionPolicy==SlotItemPositionPolicy::CaptureMissing &&
            transformPolicy==ObjectTransformPolicy::Whole)
            slotPositions.emplace(item,std::pair{i,*link->positionRatios});
    }
    std::vector<std::vector<std::size_t>> dependents(objects.size());
    std::vector<std::size_t> ready;
    ready.reserve(objects.size());
    for (std::size_t i=0;i<objects.size();++i) {
        if (sources[i]) dependents[sources[i]->index].push_back(i);
        else ready.push_back(i);
    }

    std::vector<bool> applyTransform(objects.size()),applySize(objects.size());
    for (std::size_t cursor=0;cursor<ready.size();++cursor) {
        const auto index=ready[cursor];
        const auto& object=objects[index];
        if (const auto& link=sources[index]) {
                const auto& source=proposed[link->index];
                auto size=proposed[index];
                auto width=size.width,height=size.height;
                if (link->slot) {
                    const auto desired=linkedSlotTransform(*link->slot,source,size);
                    if (!desired) return false;
                    size=*desired;
                    width=size.width;height=size.height;
                } else {
                    if (link->child->widthEnabled) width=source.width+link->child->widthOffset;
                    if (link->child->heightEnabled) height=source.height+link->child->heightOffset;
                }
                if (!link->slot && transformPolicy==ObjectTransformPolicy::Whole) {
                    width=wholeObjectSize(width);height=wholeObjectSize(height);
                }
                if (!link->slot && !adjustCentreForResize(size,size.width,size.height,width,height)) return false;
                if (!link->slot && transformPolicy==ObjectTransformPolicy::Whole && objectGroupOwnsChild(graph,object.id,find)) {
                    size.x=object.object.x;size.y=object.object.y;
                }
                size.width=width;size.height=height;
                if (transformPolicy==ObjectTransformPolicy::Whole) normalizeObjectTransform(size);
                if (!validTransform(size)) return false;
                if (object.basic.text) {
                    auto text=*object.basic.text;
                    text.width=width;text.height=height;
                    if (!text.valid()) return false;
                }
                applySize[index]=width!=object.object.width || height!=object.object.height || (!link->slot && !object.object.sizeExplicit);
                applyTransform[index]=applySize[index] || size.x!=object.object.x || size.y!=object.object.y;
                proposed[index]=std::move(size);
        }
        ready.insert(ready.end(),dependents[index].begin(),dependents[index].end());
    }
    if (ready.size()!=objects.size()) return false;
    for (const auto& [item,placement]:slotPositions) {
        const auto& [slot,ratios]=placement;
        auto& pose=proposed[item];
        if (!applySlotItemPosition(ratios,proposed[slot],pose)) return false;
        applyTransform[item]=applyTransform[item] || pose.x!=objects[item].object.x || pose.y!=objects[item].object.y;
    }

    std::set<ObjectId> affected;
    for (std::size_t i=0;i<objects.size();++i) {
        auto& object=objects[i];
        if (applyTransform[i]) {
            object.object=proposed[i];
            if (applySize[i]) setObjectSize(object,proposed[i].width,proposed[i].height,true);
            affected.insert(object.id);
        }
        if (const auto link=upgradedLinks.find(i);link!=upgradedLinks.end()) {
            object.custom.slot->itemSizeLink=link->second;
            affected.insert(object.id);
        }
        if (policy==ChildSizeLinkPolicy::DetachInvalid && object.basic.childSize &&
            object.basic.childSize->childId && graph.parent(object.basic.childSize->childId)!=object.id) {
            object.basic.childSize->childId=0;
            affected.insert(object.id);
        }
        if (detachSlot[i]) {
            object.custom.slot->itemSizeLink.reset();
            affected.insert(object.id);
        }
    }
    if (changed) *changed=std::move(affected);
    return true;
}
}
