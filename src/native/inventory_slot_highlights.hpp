#pragma once
#include "native/domains/persistence/state_core.hpp"

namespace hud {
struct InventorySlotHighlightsResult {
    HRESULT code{E_FAIL};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> affectedSlotIds,createdObjectIds;
};
// One scoped candidate. Only managed cells of the identified group receive a
// Slot component/reference; resource preparation and durable publication remain
// with LibraryService, not with a separate scene writer.
inline InventorySlotHighlightsResult configureInventorySlotHighlights(const ProbeState& before,
    ObjectId groupId,ObjectId highlightId,bool ensureSlotComponents) {
    InventorySlotHighlightsResult result;
    try {
        if (const auto code=validateSceneCandidate(before);FAILED(code)) throw code;
        ObjectGraph originalGraph; std::map<ObjectId,std::size_t> indices;
        for (std::size_t index=0;index<before.objects.size();++index) {
            const auto& object=before.objects[index];
            if (!originalGraph.add(object.id)) throw E_INVALIDARG;
            indices.emplace(object.id,index);
        }
        for (const auto& link:before.links) if (!originalGraph.connect(link.parent,link.child)) throw E_INVALIDARG;
        if (!indices.contains(groupId) || !indices.contains(highlightId)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto* group=before.objects[indices.at(groupId)].custom.objectGroup?
            &*before.objects[indices.at(groupId)].custom.objectGroup:nullptr;
        if (!group || !before.objects[indices.at(highlightId)].basic.hoverReceive ||
            before.objects[indices.at(highlightId)].basic.hoverReceive->kind!=HoverReceiveKind::HoverDisplay) throw E_INVALIDARG;
        const auto& cells=group->cells;
        if (cells.empty()) throw E_INVALIDARG;
        for (const auto& [cell,id]:cells) {
            if (!indices.contains(id) || originalGraph.parent(id)!=groupId || !result.affectedSlotIds.insert(id).second) throw E_INVALIDARG;
        }
        auto next=before;
        auto& config=*next.objects[indices.at(groupId)].custom.objectGroup;
        if (!config.templateId) config.templateId=cells.at({0,0});
        const auto templateId=config.templateId;
        for (const auto id:result.affectedSlotIds) {
            auto found=std::find_if(next.objects.begin(),next.objects.end(),[&](const auto& object) { return object.id==id; });
            if (found==next.objects.end()) throw E_INVALIDARG;
            if (!found->custom.slot) {
                if (!ensureSlotComponents) {
                    result.message=L"슬롯 컴포넌트가 없는 칸이 있습니다. 명시적으로 슬롯 준비를 요청하세요."; throw E_INVALIDARG;
                }
                found->custom.slot.emplace();
            }
            if (found==next.objects.end()) throw E_INVALIDARG;
            if (!found->basic.hoverSend) found->basic.hoverSend.emplace();
            auto& targets=found->basic.hoverSend->targetIds;
            if (std::find(targets.begin(),targets.end(),highlightId)==targets.end()) targets.push_back(highlightId);
            found->transform.hoverEnabled=true;
        }
        if (const auto code=prepareSceneCandidate(next);FAILED(code)) throw code;
        ObjectGraph finalGraph; std::map<ObjectId,const SavedObject*> finalObjects;
        for (const auto& object:next.objects) {
            if (!finalGraph.add(object.id)) throw E_INVALIDARG;
            finalObjects.emplace(object.id,&object);
        }
        for (const auto& link:next.links) if (!finalGraph.connect(link.parent,link.child)) throw E_INVALIDARG;
        // Assignment is not a resize, replacement, reparent or deletion command.
        for (const auto& object:before.objects)
            if (!finalObjects.contains(object.id) || finalGraph.parent(object.id)!=originalGraph.parent(object.id)) throw E_INVALIDARG;
        const auto* finalGroup=finalObjects.at(groupId)->custom.objectGroup?
            &*finalObjects.at(groupId)->custom.objectGroup:nullptr;
        if (!finalGroup || finalGroup->cells!=cells || finalGroup->templateId!=templateId ||
            finalGroup->countX!=group->countX || finalGroup->countY!=group->countY ||
            finalGroup->spaceX!=group->spaceX || finalGroup->spaceY!=group->spaceY ||
            finalGroup->cellWidth!=group->cellWidth || finalGroup->cellHeight!=group->cellHeight) throw E_INVALIDARG;
        for (const auto id:result.affectedSlotIds) {
            const auto& object=*finalObjects.at(id);
            const auto* send=object.basic.hoverSend?&*object.basic.hoverSend:nullptr;
            if (!object.custom.slot || !send ||
                std::find(send->targetIds.begin(),send->targetIds.end(),highlightId)==send->targetIds.end() ||
                !object.transform.hoverEnabled) throw E_INVALIDARG;
        }
        for (const auto& object:next.objects) if (!indices.contains(object.id)) throw E_INVALIDARG;
        result.candidate=std::move(next); result.code=S_OK;
        result.message=L"지정한 묶음의 슬롯 칸에 공유 하이라이트와 hover를 설정했습니다.";
    } catch (HRESULT code) {
        result.code=code;
        if (result.message.empty()) result.message=L"묶음·칸·하이라이트·Item 소유 구조 또는 저장 예산이 올바르지 않아 장면을 유지했습니다.";
    } catch (...) {
        result.code=E_FAIL; result.message=L"슬롯 하이라이트 후보를 준비하지 못해 원래 장면을 유지했습니다.";
    }
    return result;
}
}
