#pragma once
#include "scene_object.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace hud {

// Derived, read-only display policy. The scene and its components remain the
// sole stored owners; neither drawing nor input changes Slot -> Item edges.
struct SlotPresentationView {
    std::vector<std::pair<ObjectId,ObjectId>> linkedSlots; // display surface, content source
    std::map<ObjectId,double> itemScales;
    // Only published immutable snapshots prepare this index. Direct mutable
    // fixture views retain the original linkedSlots lookup behavior.
    std::vector<std::pair<ObjectId,ObjectId>> sourceSlotIndex;
    bool sourceSlotIndexPrepared{};

    std::optional<ObjectId> sourceSlot(ObjectId surface) const {
        if (sourceSlotIndexPrepared) {
            const auto found=std::lower_bound(sourceSlotIndex.begin(),sourceSlotIndex.end(),surface,
                [](const auto& link,ObjectId id){return link.first<id;});
            return found==sourceSlotIndex.end() || found->first!=surface?std::nullopt:std::optional(found->second);
        }
        const auto found=std::find_if(linkedSlots.begin(),linkedSlots.end(),
            [surface](const auto& link){return link.first==surface;});
        return found==linkedSlots.end()?std::nullopt:std::optional(found->second);
    }
    void prepareSourceIndex() {
        sourceSlotIndex=linkedSlots;
        std::stable_sort(sourceSlotIndex.begin(),sourceSlotIndex.end(),
            [](const auto& left,const auto& right){return left.first<right.first;});
        const auto end=std::unique(sourceSlotIndex.begin(),sourceSlotIndex.end(),
            [](const auto& left,const auto& right){return left.first==right.first;});
        sourceSlotIndex.erase(end,sourceSlotIndex.end());
        sourceSlotIndexPrepared=true;
    }
    double itemScale(ObjectId surface) const {
        const auto found=itemScales.find(surface);
        return found==itemScales.end()?1.0:found->second;
    }
    bool empty() const { return linkedSlots.empty() && itemScales.empty(); }
};

class SlotPresentationSystem {
public:
    using Indices=std::map<ObjectId,std::size_t>;
    // This is the complete input projection of resolve, without transforms,
    // Items, presentation state or addresses into a mutable scene vector.
    struct Projection {
        struct Group {
            bool exists{},present{},enabled{},ruleEnabled{},candidate{};
            std::map<SlotGridCell,ObjectId> cells;
            std::optional<SlotPresentationComponent> rule;

            bool matches(const SceneObject* object) const {
                if (exists!=(object!=nullptr)) return false;
                if (!object) return true;
                const auto* group=object->slotGroup();
                if (present!=(group!=nullptr) || (group &&
                    (enabled!=object->componentEnabled(ComponentType::ObjectGroup) || cells!=group->cells))) return false;
                const auto& next=object->custom.slotPresentation;
                if (rule.has_value()!=next.has_value()) return false;
                return !rule || (ruleEnabled==object->componentEnabled(ComponentType::SlotPresentation) &&
                    rule->sourceGroupId==next->sourceGroupId && rule->sourceEnabled==next->sourceEnabled &&
                    std::bit_cast<std::uint64_t>(rule->itemScale)==std::bit_cast<std::uint64_t>(next->itemScale));
            }
        };
        struct Slot {
            bool exists{},present{},enabled{};
            std::optional<ObjectId> parent;
            bool operator==(const Slot&) const = default;
        };
        std::map<ObjectId,Group> groups;
        std::map<ObjectId,Slot> referencedSlots;
        std::size_t candidates{};
    };

    static bool projectionMatches(const Projection& projection,std::span<const SceneObject> objects,
        const ObjectGraph& graph,const Indices& indices) {
        std::size_t candidates{};
        for (const auto& object:objects) if (object.custom.slotPresentation) {
            ++candidates;
            const auto found=projection.groups.find(object.id);
            if (found==projection.groups.end() || !found->second.candidate) return false;
        }
        if (candidates!=projection.candidates) return false;
        for (const auto& [id,previous]:projection.groups) {
            const auto found=indices.find(id);
            const auto* object=found!=indices.end() && found->second<objects.size()?&objects[found->second]:nullptr;
            if (!previous.matches(object)) return false;
        }
        // Matching cell maps contain exactly the current referenced IDs. The
        // previous IDs remain checked here until a changed projection commits.
        for (const auto& [id,previous]:projection.referencedSlots)
            if (previous!=slotProjection(objects,graph,indices,id)) return false;
        return true;
    }

    static Projection project(std::span<const SceneObject> objects,const ObjectGraph& graph,const Indices& indices) {
        Projection projection;
        // A source ID remains a dependency while missing. Groups without a
        // declaration or a source reference cannot affect this policy.
        for (const auto& object:objects) if (object.custom.slotPresentation) {
            projection.groups[object.id].candidate=true;
            ++projection.candidates;
            if (const auto source=object.custom.slotPresentation->sourceGroupId) projection.groups.try_emplace(*source);
        }
        for (auto& [id,value]:projection.groups) {
            const auto found=indices.find(id);
            if (found==indices.end() || found->second>=objects.size()) continue;
            const auto& object=objects[found->second];value.exists=true;
            if (const auto* group=object.slotGroup()) {
                value.present=true;value.enabled=object.componentEnabled(ComponentType::ObjectGroup);
                value.cells=group->cells;
                for (const auto& [cell,slotId]:group->cells)
                    projection.referencedSlots.try_emplace(slotId,slotProjection(objects,graph,indices,slotId));
            }
            value.rule=object.custom.slotPresentation;
            value.ruleEnabled=value.rule && object.componentEnabled(ComponentType::SlotPresentation);
        }
        return projection;
    }

    static SlotPresentationView resolve(std::span<const SceneObject> objects,const ObjectGraph& graph) {
        if (firstRule(objects)==objects.end()) return {};
        Indices indices;
        for (std::size_t index=0;index<objects.size();++index) indices.emplace(objects[index].id,index);
        return resolve(objects,graph,indices);
    }

    static SlotPresentationView resolve(std::span<const SceneObject> objects,const ObjectGraph& graph,const Indices& indices) {
        SlotPresentationView view;
        const auto first=firstRule(objects);
        if (first==objects.end()) return view;
        const auto find=[&](ObjectId id) -> const SceneObject* {
            const auto found=indices.find(id);
            return found!=indices.end() && found->second<objects.size()?&objects[found->second]:nullptr;
        };
        const auto validCell=[&](ObjectId group,ObjectId cell) {
            const auto* found=find(cell);
            return found && graph.parent(cell)==group && found->slot() && found->componentEnabled(ComponentType::Slot);
        };
        for (auto current=first;current!=objects.end();++current) {
            const auto& object=*current;
            const auto* group=object.slotGroup();
            const auto& rule=object.custom.slotPresentation;
            if (!group || !rule || !rule->valid() ||
                !object.componentEnabled(ComponentType::ObjectGroup) ||
                !object.componentEnabled(ComponentType::SlotPresentation)) continue;
            for (const auto& [cell,id]:group->cells) if (validCell(object.id,id) && rule->itemScale!=1.0)
                view.itemScales[id]=rule->itemScale;
            if (!rule->sourceEnabled || !rule->sourceGroupId || *rule->sourceGroupId==object.id) continue;
            const auto* source=find(*rule->sourceGroupId);
            if (!source || !source->slotGroup() || !source->componentEnabled(ComponentType::ObjectGroup)) continue;
            const auto* sourceGroup=source->slotGroup();
            std::vector<std::pair<ObjectId,ObjectId>> links;
            bool complete=!group->cells.empty();
            for (const auto& [cell,id]:group->cells) {
                const auto sourceCell=sourceGroup->cells.find(cell);
                if (sourceCell==sourceGroup->cells.end() || !validCell(object.id,id) ||
                    !validCell(source->id,sourceCell->second)) { complete=false;break; }
                links.emplace_back(id,sourceCell->second);
            }
            if (complete) view.linkedSlots.insert(view.linkedSlots.end(),links.begin(),links.end());
        }
        return view;
    }

private:
    static std::span<const SceneObject>::iterator firstRule(std::span<const SceneObject> objects) {
        return std::find_if(objects.begin(),objects.end(),[](const auto& object) {
            const auto& rule=object.custom.slotPresentation;
            return object.slotGroup() && rule && rule->valid() &&
                object.componentEnabled(ComponentType::ObjectGroup) &&
                object.componentEnabled(ComponentType::SlotPresentation);
        });
    }
    static Projection::Slot slotProjection(std::span<const SceneObject> objects,const ObjectGraph& graph,
        const Indices& indices,ObjectId id) {
        Projection::Slot value;
        value.parent=graph.parent(id);
        const auto found=indices.find(id);
        if (found!=indices.end() && found->second<objects.size()) {
            const auto& object=objects[found->second];
            value.exists=true;value.present=object.slot()!=nullptr;
            value.enabled=value.present && object.componentEnabled(ComponentType::Slot);
        }
        return value;
    }
};

} // namespace hud
