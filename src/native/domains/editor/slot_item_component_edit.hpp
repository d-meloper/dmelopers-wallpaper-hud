#pragma once
#include "native/domains/persistence/state_core.hpp"
#include <new>
#include <span>

namespace hud {
struct SlotItemComponentPair {
    ObjectId slotId{},itemId{};
};
struct SlotItemComponentEditResult {
    HRESULT code{E_FAIL};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> slotIds,itemIds,changedSlotIds,changedItemIds;
};
// The supplied pairs must describe every direct child of the container and
// each child's only direct child. Changing components never reallocates an object or
// changes a graph edge; the caller publishes this one candidate transaction.
inline SlotItemComponentEditResult setSlotItemComponents(const ProbeState& before,ObjectId containerId,
    std::span<const SlotItemComponentPair> pairs) {
    SlotItemComponentEditResult result;
    try {
        if (const auto code=validateSceneCandidate(before);FAILED(code)) throw code;
        if (!containerId || pairs.empty() || pairs.size()>stateLimits::objects/2) throw E_INVALIDARG;
        ObjectGraph graph; std::map<ObjectId,std::size_t> indices;
        for (std::size_t index=0;index<before.objects.size();++index) {
            const auto& object=before.objects[index];
            if (!graph.add(object.id) || !indices.emplace(object.id,index).second) throw E_INVALIDARG;
        }
        for (const auto& edge:before.links) if (!graph.connect(edge.parent,edge.child)) throw E_INVALIDARG;
        const auto parent=indices.find(containerId);
        if (parent==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto& container=before.objects[parent->second];
        const auto children=graph.children(containerId);
        if (children.size()!=pairs.size()) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        std::set<ObjectId> expectedChildren(children.begin(),children.end());
        if (expectedChildren.size()!=children.size()) throw E_INVALIDARG;
        std::map<ObjectId,SlotGridCell> managedCells;
        if (const auto* group=container.custom.objectGroup?&*container.custom.objectGroup:nullptr) {
            if (group->cells.size()!=pairs.size()) {
                result.message=L"관리형 컨테이너의 칸 맵과 명시한 슬롯 범위가 다릅니다."; throw E_INVALIDARG;
            }
            for (const auto& [cell,id]:group->cells)
                if (!expectedChildren.contains(id) || !managedCells.emplace(id,cell).second) {
                    result.message=L"관리형 컨테이너의 칸 주소가 중복되었거나 직계 슬롯과 다릅니다."; throw E_INVALIDARG;
                }
        }
        for (const auto& pair:pairs) {
            if (!pair.slotId || !pair.itemId || pair.slotId==pair.itemId ||
                pair.slotId==containerId || pair.itemId==containerId ||
                !expectedChildren.contains(pair.slotId) ||
                !result.slotIds.insert(pair.slotId).second || !result.itemIds.insert(pair.itemId).second)
                throw E_INVALIDARG;
            const auto slot=indices.find(pair.slotId),item=indices.find(pair.itemId);
            if (slot==indices.end() || item==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (graph.parent(pair.slotId)!=containerId || graph.parent(pair.itemId)!=pair.slotId ||
                graph.children(pair.slotId)!=std::vector<ObjectId>{pair.itemId})
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            const auto& slotObject=before.objects[slot->second];
            if (const auto* slotComponent=slotObject.custom.slot?&*slotObject.custom.slot:nullptr)
                if (const auto cell=managedCells.find(pair.slotId);cell!=managedCells.end() &&
                    slotComponent->cell && slotComponent->cell!=cell->second) {
                    result.message=L"슬롯의 기존 칸 주소가 컨테이너의 관리형 칸 맵과 다릅니다."; throw E_INVALIDARG;
                }
        }
        if (result.slotIds!=expectedChildren) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto candidate=before;
        for (const auto& pair:pairs) {
            auto& slot=candidate.objects[indices.at(pair.slotId)];
            auto& item=candidate.objects[indices.at(pair.itemId)];
            if (!slot.custom.slot) {
                SlotComponent component;
                if (const auto cell=managedCells.find(pair.slotId);cell!=managedCells.end()) component.cell=cell->second;
                slot.custom.slot=std::move(component); result.changedSlotIds.insert(pair.slotId);
            } else if (const auto cell=managedCells.find(pair.slotId);cell!=managedCells.end() &&
                !slot.custom.slot->cell) {
                slot.custom.slot->cell=cell->second; result.changedSlotIds.insert(pair.slotId);
            }
            if (!item.custom.item) {
                item.custom.item=ItemComponent{}; result.changedItemIds.insert(pair.itemId);
            }
        }
        if (const auto code=validateSceneCandidate(candidate);FAILED(code)) throw code;
        auto normalized=candidate;
        if (const auto code=prepareSceneCandidate(normalized);FAILED(code)) throw code;
        if (normalized.nextObjectId!=candidate.nextObjectId ||
            !SceneEditTransaction::sameSnapshot(candidate,normalized)) {
            result.message=L"슬롯·실행 객체 컴포넌트 외의 장면 정규화가 필요하여 원래 장면을 유지했습니다."; throw E_INVALIDARG;
        }
        result.candidate=std::move(candidate); result.code=S_OK;
        result.message=result.changedSlotIds.empty() && result.changedItemIds.empty()?
            L"지정한 객체에 슬롯·실행 객체 컴포넌트가 이미 적용되어 있습니다.":
            L"지정한 슬롯·실행 객체 컴포넌트를 한 장면 후보에 적용했습니다.";
    } catch (HRESULT code) {
        result.code=code;
        if (result.message.empty()) result.message=L"컨테이너·직계 슬롯·실행 객체 구조가 요청과 달라 원래 장면을 유지했습니다.";
    } catch (const std::bad_alloc&) {
        result.code=E_OUTOFMEMORY; result.message=L"컴포넌트 후보를 준비할 메모리가 부족합니다.";
    } catch (...) {
        result.code=E_INVALIDARG; result.message=L"컴포넌트 후보를 준비하지 못해 원래 장면을 유지했습니다.";
    }
    return result;
}
}
