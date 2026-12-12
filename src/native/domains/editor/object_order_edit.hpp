#pragma once
#include "core/object_sorting.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "edit_mode_groups.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/scene/managed_object_order.hpp"
#include "native/domains/scene/slot_item_order.hpp"
#include <limits>
#include <new>
#include <span>

namespace hud {
// JSON adapters must not narrow unsigned or floating-point values to int64.
inline std::int64_t objectOrderInput(const nlohmann::json& value) {
    constexpr auto maximum=(std::numeric_limits<std::int64_t>::max)();
    constexpr auto minimum=(std::numeric_limits<std::int64_t>::min)();
    if (value.is_number_unsigned()) {
        const auto number=value.get<std::uint64_t>(); if (number>static_cast<std::uint64_t>(maximum)) throw E_INVALIDARG;
        return static_cast<std::int64_t>(number);
    }
    if (value.is_number_integer()) return value.get<std::int64_t>();
    if (!value.is_string()) throw E_INVALIDARG;
    const auto text=value.get<std::string>(); if (text.empty()) throw E_INVALIDARG;
    const bool negative=text.front()=='-'; const auto start=negative?1u:0u;
    if (start==text.size()) throw E_INVALIDARG;
    const auto limit=static_cast<std::uint64_t>(maximum)+unsigned(negative);
    std::uint64_t magnitude{};
    for (std::size_t index=start;index<text.size();++index) {
        const auto digit=text[index];
        if (digit<'0' || digit>'9' || magnitude>(limit-std::uint64_t(digit-'0'))/10) throw E_INVALIDARG;
        magnitude=magnitude*10+std::uint64_t(digit-'0');
    }
    return negative?(magnitude==limit?minimum:-static_cast<std::int64_t>(magnitude)):static_cast<std::int64_t>(magnitude);
}
inline std::vector<ObjectOrderAssignment> objectOrderAssignments(const nlohmann::json& input) {
    if (!input.is_array() || input.empty() || input.size()>stateLimits::objects) throw E_INVALIDARG;
    std::vector<ObjectOrderAssignment> result; result.reserve(input.size()); std::size_t total{};
    for (const auto& assignment:input) {
        if (!assignment.is_object() || assignment.size()!=2 || !assignment.contains("ids") || !assignment.contains("orderInLayer")) throw E_INVALIDARG;
        const auto& ids=assignment.at("ids");
        if (!ids.is_array() || ids.empty() || ids.size()>stateLimits::objects-total) throw E_INVALIDARG;
        total+=ids.size(); ObjectOrderAssignment parsed; parsed.orderInLayer=objectOrderInput(assignment.at("orderInLayer"));
        parsed.ids.reserve(ids.size()); for (const auto& id:ids) parsed.ids.push_back(stateUnsigned(id));
        result.push_back(std::move(parsed));
    }
    return result;
}
struct ObjectOrderPlan {
    std::map<ObjectId,std::int64_t> orders;
    std::set<ObjectId> affectedIds;
};
struct ObjectOrderEditResult {
    HRESULT code{E_FAIL};
    std::wstring message;
    std::string errorCode;
    ProbeState candidate;
    std::map<ObjectId,std::int64_t> orders;
    std::set<ObjectId> affectedIds,changedIds;
};
// Absolute OIL writes are retired. Keep an explicit rejection for old callers.
inline ObjectOrderEditResult setObjectsOrdersInLayer(const ProbeState& before,std::span<const ObjectOrderAssignment> assignments) {
    (void)before;(void)assignments;
    ObjectOrderEditResult result;result.code=E_ACCESSDENIED;result.errorCode="ORDER_MANAGED";
    result.message=L"Order In Layer는 자동 관리됩니다. 객체 앞뒤 이동 명령을 사용하세요.";
    return result;
}

namespace object_order_detail {
struct Domain {
    SortingLayer layer{};
    unsigned priority{};
    ObjectId content{};
    auto operator<=>(const Domain&) const = default;
};

inline ObjectOrderPlan plan(const ProbeState& before,const ObjectGraph& graph,const detail_scene::Registry& details,
    const edit_mode::EditGroups& groups,const edit_mode::EditGroupIndex& groupIndex,
    std::span<const ObjectId> targetIds,std::optional<ObjectReorderOperation> operation,
    const std::set<ObjectId>* editablePeers=nullptr) {
    if ((operation && static_cast<unsigned>(*operation)>static_cast<unsigned>(ObjectReorderOperation::Back)) ||
        targetIds.empty() || targetIds.size()>stateLimits::objects) throw E_INVALIDARG;
    std::map<ObjectId,std::size_t> indices;
    TransformMap local;
    const auto& objects=before.objects;
    for (std::size_t index=0;index<objects.size();++index) {
        const auto& object=objects[index];
        if (!indices.emplace(object.id,index).second || !graph.contains(object.id)) throw E_INVALIDARG;
        local.emplace(object.id,object.transform);
    }
    const auto world=resolveTransforms(graph,local);if (!world) throw E_INVALIDARG;
    const auto shellObject=[&](ObjectId id) {return details.root && (id==details.root || id==details.backdrop);};
    std::vector<ObjectId> contents(objects.size());
    for (const auto content:details.contents) {
        std::vector<ObjectId> pending{content};
        while (!pending.empty()) {
            const auto id=pending.back();pending.pop_back();
            contents[indices.at(id)]=content;
            const auto children=graph.children(id);
            pending.insert(pending.end(),children.begin(),children.end());
        }
    }
    const auto itemInSlot=[&](ObjectId item,ObjectId parent) {
        return slotItemPaintPair(objects[indices.at(item)],objects[indices.at(parent)]);
    };
    const auto slotParent=[&](ObjectId id) -> std::optional<ObjectId> {
        const auto parent=graph.parent(id);
        return parent && itemInSlot(id,*parent)?parent:std::nullopt;
    };
    std::vector<std::optional<Domain>> domains(objects.size());
    for (std::size_t index=0;index<objects.size();++index) {
        const auto& object=objects[index];
        if (shellObject(object.id) || slotParent(object.id) ||
            (editablePeers && contents[index] && contents[index]==object.id)) continue;
        // All content in one subscene paints in the same presentation band.
        const auto priority=contents[index]?presentationPriority(Object{}):presentationPriority(world->at(object.id));
        domains[index]=Domain{object.transform.sortingLayer,priority,contents[index]};
    }
    const auto inputGroup=[&](ObjectId id) {
        const auto& object=objects[indices.at(id)];
        return object.basic.inputGroup && object.componentEnabled(ComponentType::InputGroup);
    };
    std::map<ObjectId,ObjectId> groupedCells;
    for (const auto& object:objects) {
        const auto& grid=object.custom.objectGroup;
        if (!grid || !object.componentEnabled(ComponentType::ObjectGroup) ||
            (!groupIndex.parent(object.id) && (!grid->publicPrefab || grid->fixedCells))) continue;
        for (const auto& [_,cell]:grid->cells)
            if (graph.parent(cell)==object.id) groupedCells.emplace(cell,object.id);
    }
    const auto gridCellOf=[&](ObjectId child,ObjectId owner) {
        const auto found=groupedCells.find(child);
        return found!=groupedCells.end() && found->second==owner;
    };
    std::set<ObjectId> requested,roots,selected;
    for (const auto id:targetIds) {
        const auto target=indices.find(id);
        if (target==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        if (!requested.insert(id).second) throw E_INVALIDARG;
        auto anchor=id;
        while (const auto parent=slotParent(anchor)) anchor=*parent;
        if (!domains[indices.at(anchor)]) throw E_ACCESSDENIED;
        const auto outer=groupIndex.outer(anchor);
        if (const auto* single=std::get_if<ObjectId>(&outer)) roots.insert(*single);
        else if (!roots.contains(anchor)) {
            const auto members=groupIndex.leaves(groups,outer);
            const auto content=contents[indices.at(anchor)];
            if (std::ranges::any_of(members,[&](ObjectId member) {return contents[indices.at(member)]!=content;}))
                throw E_ACCESSDENIED;
            roots.insert(members.begin(),members.end());
        }
    }
    for (const auto id:roots) {
        if (!indices.contains(id)) throw E_INVALIDARG;
        selected.insert(id);
        auto pending=graph.children(id);
        if (!inputGroup(id)) std::erase_if(pending,[&](ObjectId child) {
            return !gridCellOf(child,id) && (!groupIndex.parent(id) || !itemInSlot(child,id));
        });
        while (!pending.empty()) {
            const auto child=pending.back();pending.pop_back();
            if (!selected.insert(child).second) continue;
            const auto children=graph.children(child);pending.insert(pending.end(),children.begin(),children.end());
        }
    }
    ObjectOrderPlan result;
    result.affectedIds=selected;
    const bool movingEditGroup=std::ranges::any_of(roots,[&](ObjectId id) {
        const auto& object=objects[indices.at(id)];
        const auto& grid=object.custom.objectGroup;
        return groupIndex.parent(id) || (grid && grid->publicPrefab && !grid->fixedCells &&
            object.componentEnabled(ComponentType::ObjectGroup));
    });
    // A stored edit group carries its managed cells, attached Items and input
    // subtrees. Outside it, the nearest InputGroup keeps its normal order unit.
    std::map<ObjectId,edit_mode::GroupMember> units;
    const auto unit=[&](ObjectId id) -> const edit_mode::GroupMember& {
        if (const auto found=units.find(id);found!=units.end()) return found->second;
        std::optional<ObjectId> inputOwner;
        auto previous=id;
        for (std::optional<ObjectId> current=id;current;current=graph.parent(*current)) {
            const bool ownsInput=inputGroup(*current);
            if (gridCellOf(previous,*current) || (groupIndex.parent(*current) &&
                (*current==id || ownsInput || itemInSlot(previous,*current))))
                return units.emplace(id,groupIndex.outer(*current)).first->second;
            if (ownsInput && !inputOwner) inputOwner=*current;
            previous=*current;
        }
        return units.emplace(id,inputOwner.value_or(id)).first->second;
    };
    std::map<Domain,std::set<std::size_t>> targets;
    for (const auto id:selected) {
        // The attached Item follows the Slot visually while reserving its own
        // standalone label in the underlying layer.
        if (slotParent(id)) continue;
        const auto index=indices.at(id);
        if (!domains[index]) throw E_ACCESSDENIED;
        targets[*domains[index]].insert(index);
    }
    auto layerOrders=managed_order_detail::layers(before);
    auto labels=managed_order_detail::labels(before);
    for (const auto& [_,order]:layerOrders)
        if (managed_order_detail::duplicates(order,labels)) managed_order_detail::compact(order,labels);
    for (const auto& [domain,moving]:targets) {
        auto& layer=layerOrders.at(domain.layer);
        const auto reorderable=[&](std::size_t index) {
            return domains[index]==domain && (!editablePeers || moving.contains(index) ||
                (editablePeers->contains(objects[index].id) &&
                    !(objects[index].custom.objectGroup && objects[index].custom.objectGroup->fixedCells)));
        };
        managed_order_detail::Indices ordered;
        for (const auto index:layer) if (reorderable(index)) ordered.push_back(index);
        managed_order_detail::Indices block,remaining;
        std::size_t first=ordered.size(),last{};
        for (std::size_t pos=0;pos<ordered.size();++pos) {
            const auto index=ordered[pos];
            if (moving.contains(index)) {first=std::min(first,pos);last=pos;block.push_back(index);}
            else remaining.push_back(index);
        }
        if (block.empty() || remaining.empty()) continue;
        std::size_t insertion=operation==ObjectReorderOperation::Back || operation==ObjectReorderOperation::Backward?0:remaining.size();
        std::optional<edit_mode::GroupMember> neighbour;
        if (!operation) insertion=last+1-block.size();
        else if (operation==ObjectReorderOperation::Forward) {
            for (auto pos=last+1;pos<ordered.size();++pos)
                if (!moving.contains(ordered[pos])) {neighbour=unit(objects[ordered[pos]].id);break;}
            if (!neighbour && movingEditGroup) continue;
            if (neighbour) for (std::size_t pos=0;pos<remaining.size();++pos)
                if (unit(objects[remaining[pos]].id)==*neighbour) insertion=pos+1;
        } else if (operation==ObjectReorderOperation::Backward) {
            for (auto pos=first;pos>0;) {
                --pos;if (!moving.contains(ordered[pos])) {neighbour=unit(objects[ordered[pos]].id);break;}
            }
            if (!neighbour && movingEditGroup) continue;
            if (neighbour) for (std::size_t pos=0;pos<remaining.size();++pos)
                if (unit(objects[remaining[pos]].id)==*neighbour) {insertion=pos;break;}
        }
        auto desired=remaining;
        desired.insert(desired.begin()+static_cast<std::ptrdiff_t>(insertion),block.begin(),block.end());
        if (desired==ordered) continue;
        // The single-object step is a two-key swap. Other domains between
        // those keys retain their labels and visible ordering.
        if (block.size()==1 && neighbour &&
            (operation==ObjectReorderOperation::Forward || operation==ObjectReorderOperation::Backward)) {
            managed_order_detail::Indices adjacent;
            for (const auto index:remaining)
                if (unit(objects[index].id)==*neighbour) adjacent.push_back(index);
            if (adjacent.size()==1) {
                std::swap(labels[block.front()],labels[adjacent.front()]);
                std::iter_swap(std::find(layer.begin(),layer.end(),block.front()),std::find(layer.begin(),layer.end(),adjacent.front()));
                continue;
            }
        }
        managed_order_detail::Indices globalRemaining;
        for (const auto index:layer) if (!moving.contains(index)) globalRemaining.push_back(index);
        std::size_t globalInsertion{};
        if (insertion>0) {
            const auto anchor=remaining[insertion-1];
            globalInsertion=static_cast<std::size_t>(std::find(globalRemaining.begin(),globalRemaining.end(),anchor)-globalRemaining.begin())+1;
        } else {
            const auto anchor=remaining.front();
            globalInsertion=static_cast<std::size_t>(std::find(globalRemaining.begin(),globalRemaining.end(),anchor)-globalRemaining.begin());
        }
        if (!details.root) {
            managed_order_detail::insertLabels(globalRemaining,globalInsertion,block,labels);
        } else if (!managed_order_detail::tryInsertLabels(globalRemaining,globalInsertion,block,labels)) {
            // At an exhausted gap, reuse this domain's keys and keep the
            // backdrop and other subscenes' labels reserved in the layer.
            managed_order_detail::Labels domainLabels;
            domainLabels.reserve(ordered.size());
            for (const auto index:ordered) domainLabels.push_back(labels[index]);
            std::size_t where=0;
            for (auto& index:layer) {
                if (!reorderable(index)) continue;
                index=desired[where];
                labels[index]=domainLabels[where++];
            }
            continue;
        }
        globalRemaining.insert(globalRemaining.begin()+static_cast<std::ptrdiff_t>(globalInsertion),block.begin(),block.end());
        layer=std::move(globalRemaining);
    }
    for (const auto& [_,order]:layerOrders)
        for (std::size_t index=1;index<order.size();++index)
            if (labels[order[index-1]]>=labels[order[index]]) throw E_UNEXPECTED;
    for (std::size_t index=0;index<objects.size();++index)
        if (objects[index].transform.loadOrder!=labels[index]) result.orders.emplace(objects[index].id,labels[index]);
    return result;
}
}

inline ObjectOrderEditResult reorderObjectUnits(const ProbeState& before,std::span<const ObjectId> targetIds,
    std::optional<ObjectReorderOperation> operation) {
    ObjectOrderEditResult result;
    try {
        if (const auto code=validateSceneContent(before);FAILED(code)) throw code;
        ObjectGraph graph;
        for (const auto& object:before.objects) if (!graph.add(object.id)) throw E_INVALIDARG;
        if (!graph.assignLinks(before.links)) throw E_INVALIDARG;
        const auto metadata=before.libraryMetadata.empty()?nlohmann::json::object():nlohmann::json::parse(before.libraryMetadata);
        const auto groups=edit_mode::readSceneGroupsFromJson(metadata);
        auto plan=object_order_detail::plan(before,graph,detail_scene::readRegistry(metadata),groups,
            edit_mode::EditGroupIndex(groups),targetIds,operation);
        auto candidate=before;
        for (auto& object:candidate.objects)
            if (const auto next=plan.orders.find(object.id);next!=plan.orders.end()) {
                object.transform.loadOrder=next->second;
                result.changedIds.insert(object.id);
            }
        result.orders=std::move(plan.orders);result.affectedIds=std::move(plan.affectedIds);
        result.candidate=std::move(candidate);result.code=S_OK;
        result.message=result.changedIds.empty()?L"이미 요청한 표시 순서입니다.":L"객체 표시 순서를 변경했습니다.";
    } catch (HRESULT code) {
        result.code=code;result.errorCode="ORDER_REORDER_FAILED";
        result.message=L"표시 순서 대상이나 장면이 변경되어 원본을 유지합니다.";
    } catch (const std::bad_alloc&) {
        result.code=E_OUTOFMEMORY;result.errorCode="ORDER_REORDER_FAILED";
        result.message=L"표시 순서 후보를 준비할 메모리가 부족합니다.";
    } catch (...) {
        result.code=E_INVALIDARG;result.errorCode="ORDER_REORDER_FAILED";
        result.message=L"표시 순서를 변경할 수 없어 원본을 유지합니다.";
    }
    return result;
}

inline ObjectOrderEditResult reorderObjects(const ProbeState& before,std::span<const ObjectId> targetIds,
    ObjectReorderOperation operation) {
    return reorderObjectUnits(before,targetIds,operation);
}
}
