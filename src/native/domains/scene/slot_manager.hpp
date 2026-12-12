#pragma once
#include "scene_object.hpp"
#include "native/image_assets.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "object_action.hpp"
#include "object_group_geometry.hpp"
#include "core/object_sorting.hpp"
#include <algorithm>
#include <limits>
#include <span>

namespace hud {
class SlotManager {
public:
static constexpr double gridSlotSize=60.0;
static std::optional<ObjectId> slotGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,ObjectId id) {
    id=interactionOwner(objects,graph,id);
    for (auto parent=graph.parent(id);parent;parent=graph.parent(id)) {
        if (ownsObjectGroup(objects,*parent)) return parent;
        id=*parent;
    }
    return {};
}
static std::optional<ObjectId> slotGroupOf(std::span<const SceneObject> objects,const ObjectGraph& graph,
    const std::map<ObjectId,std::size_t>& indices,ObjectId id) {
    id=interactionOwner(objects,graph,indices,id);
    for (auto parent=graph.parent(id);parent;parent=graph.parent(id)) {
        if (ownsObjectGroup(objects,indices,*parent)) return parent;
        id=*parent;
    }
    return {};
}
static std::set<ObjectId> sceneSubtree(const ObjectGraph& graph,ObjectId root) {
    std::set<ObjectId> result;
    std::vector<ObjectId> pending{root};
    while (!pending.empty()) {
        const auto id=pending.back(); pending.pop_back();
        if (!result.insert(id).second) continue;
        const auto children=graph.children(id); pending.insert(pending.end(),children.begin(),children.end());
    }
    return result;
}
// All references in a copied group stay inside its copied subtree.
static void remapObjectGroupReferences(ObjectGroupComponent& group,const std::map<ObjectId,ObjectId>& ids) {
    if (const auto found=ids.find(group.templateId);found!=ids.end()) group.templateId=found->second;
    for (auto& [cell,id]:group.cells) if (const auto found=ids.find(id);found!=ids.end()) id=found->second;
    if (group.publicPrefab) for (auto& [_,baseline]:group.publicPrefab->appliedDefaults) {
        if (!baseline.itemId || baseline.itemId==missingPublicGroupItem) continue;
        const auto found=ids.find(baseline.itemId);
        baseline.itemId=found==ids.end()?missingPublicGroupItem:found->second;
    }
}
static void remapSlotPresentationReferences(SlotPresentationComponent& presentation,
    const std::map<ObjectId,ObjectId>& ids) {
    if (!presentation.sourceGroupId) return;
    if (const auto found=ids.find(*presentation.sourceGroupId);found!=ids.end())
        presentation.sourceGroupId=found->second;
}
static std::pair<double,double> objectGroupTemplateSize(std::span<const SceneObject> objects,
    const ObjectGraph& graph,ObjectId root) {
    std::map<ObjectId,const SceneObject*> index;
    for (const auto& object:objects) index.emplace(object.id,&object);
    double left=0,right=0,bottom=0,top=0; bool present=false;
    struct Entry { ObjectId id; double x,y,scale; };
    std::vector<Entry> pending{{root,0,0,index.at(root)->object.scale}};
    while (!pending.empty()) {
        const auto entry=pending.back(); pending.pop_back(); const auto& object=*index.at(entry.id);
        const auto width=object.object.width,height=object.object.height;
        if (width>0 && height>0) {
            const auto l=entry.x-width*entry.scale/2,r=entry.x+width*entry.scale/2;
            const auto b=entry.y-height*entry.scale/2,t=entry.y+height*entry.scale/2;
            if (!present) { left=l;right=r;bottom=b;top=t;present=true; }
            else { left=std::min(left,l);right=std::max(right,r);bottom=std::min(bottom,b);top=std::max(top,t); }
        }
        for (const auto child:graph.children(entry.id)) {
            const auto pose=index.at(child)->object;
            pending.push_back({child,entry.x+pose.x*entry.scale,entry.y+pose.y*entry.scale,entry.scale*pose.scale});
        }
    }
    const auto width=present?2*std::max(std::abs(left),std::abs(right)):gridSlotSize,
        height=present?2*std::max(std::abs(bottom),std::abs(top)):gridSlotSize;
    if (!std::isfinite(width) || !std::isfinite(height) || width<=0 || height<=0) throw E_INVALIDARG;
    return {width,height};
}
// Edits only. Work on one candidate so an allocation/validation failure cannot
// partially shrink the caller's scene. Images and prepared text remain shared.
static bool normalizeSlotGroups(std::vector<SceneObject>& objects,ObjectGraph& graph,ObjectId& nextId,
    const std::wstring& backgroundPath,std::set<ObjectId>& moved,
    ObjectTransformPolicy transformPolicy=ObjectTransformPolicy::Whole,bool normalizeHighlight=true) {
    (void)backgroundPath;
    auto nextObjects=objects; auto nextGraph=graph; auto sequence=nextId;
    std::map<ObjectId,std::size_t> indices; std::vector<ObjectId> groups;
    for (std::size_t i=0;i<nextObjects.size();++i) {
        indices.emplace(nextObjects[i].id,i);
        if (nextObjects[i].slotGroup()) groups.push_back(nextObjects[i].id);
    }
    std::set<ObjectId> removed,relocated; bool changed=false;
    const auto append=[&](SceneObject object) {
        if (!nextGraph.add(object.id)) throw E_INVALIDARG;
        indices.emplace(object.id,nextObjects.size());
        if (object.slotGroup()) groups.push_back(object.id);
        nextObjects.push_back(std::move(object));
    };
    for (std::size_t groupIndex=0;groupIndex<groups.size();++groupIndex) {
        const auto id=groups[groupIndex]; if (removed.contains(id)) continue;
        auto& stored=*nextObjects[indices.at(id)].slotGroup();
        if (!stored.valid() || std::uint64_t(stored.countX)*stored.countY>=stateLimits::objects) throw E_INVALIDARG;
        if (stored.hasAuthoredCells()) {
            if (normalizeHighlight && stored.normalizePublicHighlight()) { relocated.insert(id);changed=true; }
            const auto& config=stored;
            if (!config.templateId || nextGraph.parent(config.templateId)!=id ||
                config.cells.size()!=std::size_t(config.countX)*config.countY ||
                (config.publicPrefab && config.cells.size()!=config.publicPrefab->appliedDefaults.size()) ||
                !objectGroupCellBounds(config,transformPolicy)) throw E_INVALIDARG;
            auto& root=nextObjects[indices.at(id)].object;
            if (!root.leftClickAllowed || !root.dragAllowed || !root.rightClickAllowed) {
                root.leftClickAllowed=root.dragAllowed=root.rightClickAllowed=true;
                changed=true;
            }
            auto& hidden=nextObjects[indices.at(config.templateId)];
            if (hidden.object.active) { hidden.object.active=false;changed=true; }
            if (auto* slot=hidden.slot();slot && slot->cell) { slot->cell.reset();changed=true; }
            std::set<ObjectId> members;
            for (const auto& [cell,memberId]:config.cells) {
                if (memberId==config.templateId || nextGraph.parent(memberId)!=id ||
                    cell.x>=config.countX || cell.y>=config.countY ||
                    !members.insert(memberId).second ||
                    (config.publicPrefab && !config.publicPrefab->appliedDefaults.contains(cell))) throw E_INVALIDARG;
                auto& member=nextObjects[indices.at(memberId)];
                const auto [x,y]=objectGroupCellCenter(config,cell.x,cell.y,transformPolicy);
                if (member.object.x!=x || member.object.y!=y) {
                    member.object.x=x;member.object.y=y;relocated.insert(memberId);changed=true;
                }
                auto& target=member.object;
                // A Slot may still be an item-transfer surface when the
                // group's movement is locked. Ordinary cells have no such path.
                const bool slotTransfer=target.dragAllowed && member.slot()!=nullptr;
                if (!target.leftClickAllowed || target.dragAllowed!=slotTransfer ||
                    target.rightClickAllowed || target.dragEnabled) {
                    target.leftClickAllowed=true;
                    target.dragAllowed=slotTransfer;
                    target.rightClickAllowed=target.dragEnabled=false;
                    changed=true;
                }
                if (auto* slot=member.slot();slot && slot->cell!=cell) { slot->cell=cell;changed=true; }
            }
            continue;
        }
        auto config=stored;
        const auto previous=config;
        auto bar=nextObjects[indices.at(id)].custom.indicatorBar;
        if (bar && (bar->cells.empty() || std::any_of(bar->cells.begin(),bar->cells.end(),[&](const auto& cell) {
            return !cell.cellId || !cell.filledImageId ||
                (bar->kind==IndicatorBarKind::Standard && !cell.emptyImageId);
        }))) bar.reset(); // Incomplete bars stay attached but do not control group generation.
        std::map<ObjectId,IndicatorBarCell> barCells;
        if (bar) for (const auto& cell:bar->cells) barCells.emplace(cell.cellId,cell);
        std::erase_if(config.cells,[&](const auto& entry) {
            return removed.contains(entry.second) || nextGraph.parent(entry.second)!=id;
        });
        if (config.templateId && (!nextGraph.contains(config.templateId) || removed.contains(config.templateId))) config.templateId=0;
        if (config.templateId==id) continue; // A group cannot copy itself as its template.
        if (config.templateId && nextGraph.parent(config.templateId)!=id) {
            // A changed external template leaves the bar attached but dormant
            // until its cell references are configured for the new group.
            bar.reset();
            // An external source is copied; its original parent/content stays put.
            const auto owned=sceneSubtree(nextGraph,config.templateId);
            if (owned.contains(id)) continue;
            std::vector<SceneObject> source;
            for (const auto member:owned) {
                const auto& object=nextObjects[indices.at(member)];(void)object;
                source.push_back(object);
            }
            for (const auto& [cell,member]:config.cells) {
                const auto subtree=sceneSubtree(nextGraph,member);removed.insert(subtree.begin(),subtree.end());
            }
            if (nextObjects.size()-removed.size()+source.size()>stateLimits::objects) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY);
            requireObjectIdCapacity(sequence,source.size());
            const auto links=nextGraph.links();
            std::map<ObjectId,ObjectId> mapping;
            for (const auto& object:source) mapping.emplace(object.id,reserveObjectId(sequence));
            for (auto copy:source) {
                copy.id=mapping.at(copy.id);
                copy.name=defaultObjectName(copy);
                remapCloneReferences(copy,mapping);
                append(std::move(copy));
            }
            for (const auto& link:links) if (mapping.contains(link.parent) && mapping.contains(link.child))
                if (!nextGraph.connect(mapping.at(link.parent),mapping.at(link.child))) throw E_INVALIDARG;
            config.templateId=mapping.at(config.templateId);config.cells.clear();
            if (!nextGraph.connect(id,config.templateId)) throw E_INVALIDARG;
            applyParentDisplay(nextObjects[indices.at(config.templateId)].object,
                parentDisplay(nextObjects[indices.at(id)].object));
            changed=true;
        }
        if (config.templateId && nextGraph.parent(config.templateId)==id && !config.cells.empty() &&
            std::none_of(config.cells.begin(),config.cells.end(),[&](const auto& entry){return entry.second==config.templateId;})) {
            for (const auto& [cell,member]:config.cells) {
                const auto subtree=sceneSubtree(nextGraph,member);removed.insert(subtree.begin(),subtree.end());
            }
            config.cells.clear();changed=true;
        }
        if (!config.templateId) {
            if (config!=previous) { *nextObjects[indices.at(id)].slotGroup()=std::move(config);changed=true; }
            continue; // Attached but unconfigured groups remain dormant.
        }
        // Selecting a different existing cell swaps its address with the origin.
        std::optional<SlotGridCell> priorCell;
        for (const auto& [cell,member]:config.cells) if (member==config.templateId) priorCell=cell;
        const auto origin=config.cells.find({0,0});
        const auto oldOrigin=origin==config.cells.end()?ObjectId{}:origin->second;
        if (priorCell && *priorCell!=SlotGridCell{0,0}) {
            config.cells.erase(*priorCell);
            if (oldOrigin) config.cells[*priorCell]=oldOrigin;
        }
        config.cells[{0,0}]=config.templateId;
        for (auto it=config.cells.begin();it!=config.cells.end();) {
            if (it->first.x<config.countX && it->first.y<config.countY) { ++it;continue; }
            const auto subtree=sceneSubtree(nextGraph,it->second);removed.insert(subtree.begin(),subtree.end());
            it=config.cells.erase(it);changed=true;
        }
        if (previous.cells.empty() || config.templateId!=previous.templateId ||
            !previous.cells.contains({0,0}) || previous.cells.at({0,0})!=config.templateId) {
            const auto size=objectGroupTemplateSize(nextObjects,nextGraph,config.templateId);
            config.cellWidth=size.first;config.cellHeight=size.second;
        }
        if (bar && (!barCells.contains(config.templateId) ||
            std::any_of(config.cells.begin(),config.cells.end(),[&](const auto& entry){return !barCells.contains(entry.second);})))
            bar.reset();
        if (!objectGroupCellBounds(config,transformPolicy)) throw E_INVALIDARG;
        const auto owned=sceneSubtree(nextGraph,config.templateId);
        std::vector<SceneObject> source; source.reserve(owned.size());
        for (const auto member:owned) source.push_back(nextObjects[indices.at(member)]);
        const auto links=nextGraph.links();
        for (unsigned y=0;y<config.countY;++y) for (unsigned x=0;x<config.countX;++x) {
            const SlotGridCell cell{x,y};
            if (!config.cells.contains(cell)) {
                if (nextObjects.size()-removed.size()+source.size()>stateLimits::objects) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_MEMORY);
                requireObjectIdCapacity(sequence,source.size());
                std::map<ObjectId,ObjectId> mapping;
                for (const auto& object:source) mapping.emplace(object.id,reserveObjectId(sequence));
                for (auto copy:source) {
                    copy.id=mapping.at(copy.id);
                    copy.name=defaultObjectName(copy);
                    remapCloneReferences(copy,mapping);
                    append(std::move(copy));
                }
                for (const auto& link:links) if (mapping.contains(link.parent) && mapping.contains(link.child))
                    if (!nextGraph.connect(mapping.at(link.parent),mapping.at(link.child))) throw E_INVALIDARG;
                const auto member=mapping.at(config.templateId);
                if (bar) {
                    const auto original=barCells.find(config.templateId);
                    if (original==barCells.end()) throw E_INVALIDARG;
                    barCells.emplace(member,IndicatorBarCell{member,
                        original->second.emptyImageId?mapping.at(original->second.emptyImageId):ObjectId{},
                        mapping.at(original->second.filledImageId)});
                }
                if (!nextGraph.connect(id,member)) throw E_INVALIDARG;
                config.cells.emplace(cell,member);changed=true;
            }
            auto& member=nextObjects[indices.at(config.cells.at(cell))];
            const auto [px,py]=objectGroupCellCenter(config,x,y,transformPolicy);
            if (member.object.x!=px || member.object.y!=py) {
                member.object.x=px;member.object.y=py;relocated.insert(member.id);changed=true;
            }
            if (auto* slot=member.slot();slot && slot->cell!=cell) { slot->cell=cell;changed=true; }
        }
        if (bar) {
            std::vector<IndicatorBarCell> cells;cells.reserve(std::size_t(config.countX)*config.countY);
            for (unsigned y=0;y<config.countY;++y) for (unsigned x=0;x<config.countX;++x) {
                const auto found=barCells.find(config.cells.at({x,y}));
                if (found==barCells.end()) throw E_INVALIDARG;
                cells.push_back(found->second);
            }
            bar->cells=std::move(cells);
            if (nextObjects[indices.at(id)].custom.indicatorBar!=bar) {
                nextObjects[indices.at(id)].custom.indicatorBar=std::move(bar);changed=true;
            }
        }
        if (config!=previous) { *nextObjects[indices.at(id)].slotGroup()=std::move(config);relocated.insert(id);changed=true; }
    }
    if (!removed.empty()) {
        for (const auto id:removed) nextGraph.remove(id);
        std::erase_if(nextObjects,[&](const auto& object){return removed.contains(object.id);});changed=true;
        for (auto& object:nextObjects) if (object.basic.childSize && removed.contains(object.basic.childSize->childId))
            object.basic.childSize->childId=0;
        for (auto& object:nextObjects) if (auto& slot=object.custom.slot;slot && slot->itemSizeLink &&
            removed.contains(slot->itemSizeLink->itemId)) slot->itemSizeLink.reset();
    }
    if (changed) {
        objects=std::move(nextObjects);graph=std::move(nextGraph);nextId=sequence;
        moved.insert(relocated.begin(),relocated.end());
    }
    return changed;
}

private:
static void remapCloneReferences(SceneObject& copy,const std::map<ObjectId,ObjectId>& mapping) {
    if (copy.basic.clickAction) remapObjectAction(*copy.basic.clickAction,mapping,false);
    if (auto* group=copy.slotGroup()) remapObjectGroupReferences(*group,mapping);
    if (copy.custom.slotPresentation) remapSlotPresentationReferences(*copy.custom.slotPresentation,mapping);
    if (copy.custom.slot) remapSlotItemSizeReference(*copy.custom.slot,mapping);
    if (copy.custom.indicatorBar) remapIndicatorBarReferences(*copy.custom.indicatorBar,mapping);
    if (copy.basic.childSize) {
        const auto found=mapping.find(copy.basic.childSize->childId);
        copy.basic.childSize->childId=found==mapping.end()?0:found->second;
    }
    if (auto* send=copy.hoverSend()) for (auto& target:send->targetIds)
        if (const auto found=mapping.find(target);found!=mapping.end()) target=found->second;
    if (copy.custom.item && copy.custom.item->tooltip)
        remapItemTooltipReferences(*copy.custom.item->tooltip,mapping);
}
};
}
