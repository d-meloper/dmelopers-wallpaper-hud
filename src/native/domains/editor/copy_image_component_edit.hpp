#pragma once
#include "native/domains/persistence/state_core.hpp"
#include <new>
#include <span>

namespace hud {
struct CopyImageComponentEditResult {
    HRESULT code{E_FAIL};
    std::wstring message;
    ProbeState candidate;
    std::set<ObjectId> targetIds,changedIds;
};

inline bool sameImageComponent(const SavedImage& a,const SavedImage& b) {
    return a.path==b.path && a.animationSpeed==b.animationSpeed &&
        a.cropTop==b.cropTop && a.cropBottom==b.cropBottom &&
        a.cropLeft==b.cropLeft && a.cropRight==b.cropRight &&
        a.pixelGrid==b.pixelGrid && a.shadow==b.shadow && a.colorFill==b.colorFill &&
        a.filterMode==b.filterMode && a.nineSlice==b.nineSlice && a.flipX==b.flipX && a.flipY==b.flipY;
}

// Copies an existing image resource to explicit image-bearing objects. The
// optional scope guard can require full direct-child coverage for batch work.
// Each target keeps its common size, transform, graph and other components.
inline CopyImageComponentEditResult copyImageComponent(const ProbeState& before,
    ObjectId sourceId,std::span<const ObjectId> targetIds,
    std::optional<ObjectId> containerId={},bool requireCompleteSiblingScope=false,
    bool includeCommonSize=false) {
    CopyImageComponentEditResult result;
    try {
        if (const auto code=validateSceneCandidate(before);FAILED(code)) throw code;
        if (!sourceId || targetIds.empty() || targetIds.size()>stateLimits::objects-1 ||
            (containerId && (!*containerId || *containerId==sourceId)) ||
            (requireCompleteSiblingScope && !containerId)) throw E_INVALIDARG;
        ObjectGraph graph; std::map<ObjectId,std::size_t> indices;
        for (std::size_t index=0;index<before.objects.size();++index) {
            const auto& object=before.objects[index];
            if (!graph.add(object.id) || !indices.emplace(object.id,index).second) throw E_INVALIDARG;
        }
        for (const auto& edge:before.links) if (!graph.connect(edge.parent,edge.child)) throw E_INVALIDARG;
        const auto source=indices.find(sourceId);
        if (source==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        const auto& sourceObject=before.objects[source->second];
        if (!sourceObject.basic.image || sourceObject.basic.image->path.empty())
            throw E_INVALIDARG;
        std::set<ObjectId> expected;
        if (containerId) {
            const auto container=indices.find(*containerId);
            if (container==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            if (graph.parent(sourceId)!=*containerId) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            if (requireCompleteSiblingScope) {
                const auto children=graph.children(*containerId);
                expected.insert(children.begin(),children.end());
                if (expected.size()!=children.size() || !expected.contains(sourceId) ||
                    children.size()!=targetIds.size()+1) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                if (const auto* group=before.objects[container->second].custom.objectGroup?
                    &*before.objects[container->second].custom.objectGroup:nullptr;
                    group && !group->cells.empty()) {
                    std::set<ObjectId> mapped;
                    for (const auto& [cell,id]:group->cells) {
                        if (!expected.contains(id) || !mapped.insert(id).second) throw E_INVALIDARG;
                        const auto* slot=before.objects[indices.at(id)].custom.slot?
                            &*before.objects[indices.at(id)].custom.slot:nullptr;
                        if (!slot || (slot->cell && slot->cell!=cell)) throw E_INVALIDARG;
                    }
                    if (mapped!=expected) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
                }
                expected.erase(sourceId);
            }
        }
        for (const auto id:targetIds) {
            if (!id || id==sourceId || (containerId && id==*containerId) ||
                !result.targetIds.insert(id).second) throw E_INVALIDARG;
            const auto found=indices.find(id);
            if (found==indices.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            const auto& object=before.objects[found->second];
            if ((containerId && graph.parent(id)!=*containerId) || !object.basic.image)
                throw E_INVALIDARG;
        }
        if (requireCompleteSiblingScope && result.targetIds!=expected)
            throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        auto candidate=before;
        for (const auto id:targetIds) {
            auto& object=candidate.objects[indices.at(id)];
            auto& visual=*object.basic.image;
            const bool sizeChanged=includeCommonSize &&
                (object.transform.width!=sourceObject.transform.width ||
                 object.transform.height!=sourceObject.transform.height || !object.transform.sizeExplicit);
            if (sameImageComponent(visual,*sourceObject.basic.image) && !sizeChanged) continue;
            const double width=visual.width,height=visual.height;
            visual=*sourceObject.basic.image;
            if (includeCommonSize) {
                if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Automatic) throw E_ACCESSDENIED;
                if (childSizeBlocksResize(object,object.transform,sourceObject.transform.width,sourceObject.transform.height))
                    throw E_ACCESSDENIED;
                if (!adjustCentreForResize(object.transform,object.transform.width,object.transform.height,
                    sourceObject.transform.width,sourceObject.transform.height)) throw E_INVALIDARG;
                object.transform.width=sourceObject.transform.width;
                object.transform.height=sourceObject.transform.height;
                object.transform.sizeExplicit=true;
                if (object.basic.rectangle) {
                    object.basic.rectangle->width=object.transform.width;
                    object.basic.rectangle->height=object.transform.height;
                }
                if (object.basic.text && object.basic.text->sizeMode==TextSizeMode::Fixed) {
                    object.basic.text->width=object.transform.width;
                    object.basic.text->height=object.transform.height;
                }
            } else { visual.width=width; visual.height=height; }
            result.changedIds.insert(id);
        }
        if (const auto code=validateSceneCandidate(candidate);FAILED(code)) throw code;
        auto normalized=candidate;
        if (const auto code=prepareSceneCandidate(normalized);FAILED(code)) throw code;
        const bool linkedSizeChange=includeCommonSize && !result.changedIds.empty() &&
            std::any_of(candidate.objects.begin(),candidate.objects.end(),
                [](const SavedObject& object){return object.basic.childSize.has_value();});
        if (!linkedSizeChange && (normalized.nextObjectId!=candidate.nextObjectId ||
            !SceneEditTransaction::sameSnapshot(candidate,normalized))) {
            result.message=L"이미지 설정 외의 장면 정규화가 필요하여 원래 장면을 유지했습니다.";
            throw E_INVALIDARG;
        }
        candidate=std::move(normalized);
        for (const auto& object:candidate.objects) {
            const auto prior=indices.find(object.id);
            if (prior!=indices.end() && (before.objects[prior->second].transform!=object.transform ||
                before.objects[prior->second].basic.childSize!=object.basic.childSize)) result.changedIds.insert(object.id);
        }
        result.candidate=std::move(candidate); result.code=S_OK;
        result.message=result.changedIds.empty()?L"대상 객체의 이미지 설정이 이미 원본과 같습니다.":
            L"원본 이미지 설정을 대상 객체에 한 장면 후보로 복사했습니다.";
    } catch (HRESULT code) {
        result.code=code;
        if (result.message.empty()) result.message=L"이미지 객체 또는 명시한 대상 범위가 요청과 달라 원래 장면을 유지했습니다.";
    } catch (const std::bad_alloc&) {
        result.code=E_OUTOFMEMORY; result.message=L"이미지 복사 후보를 준비할 메모리가 부족합니다.";
    } catch (...) {
        result.code=E_INVALIDARG; result.message=L"이미지 복사 후보를 준비하지 못해 원래 장면을 유지했습니다.";
    }
    return result;
}
}
