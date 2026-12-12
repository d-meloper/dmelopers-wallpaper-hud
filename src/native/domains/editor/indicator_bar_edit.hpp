#pragma once
#include "native/domains/persistence/state_core.hpp"

namespace hud {
struct AirIndicatorAssignment {
    HRESULT code{E_INVALIDARG};
    std::wstring message;
    ProbeState candidate;
    bool changed{};
    std::vector<ObjectId> removedIds;
};

// Adopt an existing ten-cell empty/filled image bar without replacing its root or
// cell IDs. The command is deliberately structural: its caller supplies the ID,
// while the native candidate checks every managed relationship before removing
// the now-redundant image children.
inline AirIndicatorAssignment assignAirIndicator(const ProbeState& before,ObjectId rootId) {
    AirIndicatorAssignment result;
    try {
        auto next=before;
        const auto find=[&](ObjectId id)->SavedObject* {
            const auto it=std::find_if(next.objects.begin(),next.objects.end(),
                [id](const SavedObject& object){return object.id==id;});
            return it==next.objects.end()?nullptr:&*it;
        };
        auto* root=find(rootId);
        if (!root || !root->custom.objectGroup) {
            result.message=L"대상은 열 칸짜리 공기 표시 막대 묶음이어야 합니다.";return result;
        }
        const auto previousBar=root->custom.indicatorBar;
        if (previousBar) {
            if (previousBar->kind==IndicatorBarKind::Experience) {
                result.message=L"이미 다른 종류의 표시 막대로 지정되어 있습니다.";return result;
            }
            if (previousBar->kind==IndicatorBarKind::Air) {
                result.candidate=std::move(next);result.code=S_OK;
                result.message=L"이미 공기 표시 막대로 지정되어 있습니다.";return result;
            }
            if (previousBar->kind!=IndicatorBarKind::Standard || !previousBar->valid() ||
                previousBar->cells.size()!=10) {
                result.message=L"기존 표시 막대 설정이 공기 종류 전환 조건과 일치하지 않습니다.";return result;
            }
        }
        auto* group=&*root->custom.objectGroup;
        if (!group || group->countX!=10 || group->countY!=1 ||
            group->cells.size()!=10 || group->templateId!=group->cells.at({0,0})) {
            result.message=L"공기 표시 막대의 열 칸 구조가 일치하지 않습니다.";return result;
        }
        std::set<ObjectId> removed;
        std::wstring emptyPath;
        IndicatorBarComponent bar=previousBar.value_or(IndicatorBarComponent{});
        bar.kind=IndicatorBarKind::Air;
        if (!previousBar) bar.manualPercent=100;
        bar.cells.clear();
        for (unsigned x=0;x<10;++x) {
            const auto member=group->cells.find({x,0});
            if (member==group->cells.end()) throw E_INVALIDARG;
            auto* cell=find(member->second);
            if (!cell || cell->basic.image || cell->custom.indicatorBar ||
                cell->custom.clock || cell->basic.rectangle || cell->basic.text) throw E_INVALIDARG;
            const auto direct=std::count_if(next.links.begin(),next.links.end(),
                [&](const ObjectLink& link){return link.parent==rootId && link.child==cell->id;});
            if (direct!=1) throw E_INVALIDARG;
            std::vector<SavedObject*> children;
            for (const auto& link:next.links) if (link.parent==cell->id) {
                auto* child=find(link.child);
                if (!child || !child->basic.image ||
                    child->custom.indicatorBar || child->custom.clock || child->basic.rectangle || child->basic.text ||
                    child->basic.clickAction || child->basic.outline || child->basic.editExposure)
                    throw E_INVALIDARG;
                if (std::any_of(next.links.begin(),next.links.end(),
                    [&](const ObjectLink& edge){return edge.parent==child->id;})) throw E_INVALIDARG;
                if (child->transform.x!=0 || child->transform.y!=0 || child->transform.scale!=1 ||
                    !child->transform.active ||
                    (child->basic.animation && child->basic.animation->show.animated())) throw E_INVALIDARG;
                children.push_back(child);
            }
            if (children.size()!=2 || children[0]->transform.loadOrder==children[1]->transform.loadOrder)
                throw E_INVALIDARG;
            const auto byOrder=[](const SavedObject* a,const SavedObject* b){return a->transform.loadOrder<b->transform.loadOrder;};
            std::sort(children.begin(),children.end(),byOrder);
            auto* empty=children[0],*filled=children[1];
            if (previousBar) {
                const auto& old=previousBar->cells[x];
                if (old.cellId!=cell->id || old.emptyImageId!=empty->id ||
                    old.filledImageId!=filled->id) throw E_INVALIDARG;
            }
            if (empty->basic.image->path.empty() || filled->basic.image->path.empty() ||
                empty->basic.image->cropTop!=0 || empty->basic.image->cropBottom!=0 ||
                empty->basic.image->cropLeft!=0 || empty->basic.image->cropRight!=0 ||
                empty->basic.image->animationSpeed || filled->basic.image->animationSpeed ||
                empty->basic.image->pixelGrid!=filled->basic.image->pixelGrid ||
                savedObjectSize(*cell)!=savedObjectSize(*filled) ||
                savedObjectSize(*empty)!=savedObjectSize(*filled)) throw E_INVALIDARG;
            if (emptyPath.empty()) emptyPath=empty->basic.image->path;
            else if (emptyPath!=empty->basic.image->path) throw E_INVALIDARG;
            cell->basic.image=*filled->basic.image;
            cell->transform.sortingLayer=filled->transform.sortingLayer;
            cell->transform.loadOrder=filled->transform.loadOrder;
            cell->transform.leftClickAllowed=false;cell->transform.dragAllowed=false;cell->transform.rightClickAllowed=false;
            cell->transform.dragEnabled=false;
            bar.cells.push_back({cell->id,0,cell->id});
            removed.insert(empty->id);removed.insert(filled->id);
        }
        // Do not erase image nodes that are also used as another object's
        // component target, action destination, or library instance element.
        for (const auto& object:next.objects) {
            if (const auto* other=object.custom.objectGroup?&*object.custom.objectGroup:nullptr) {
                if (removed.contains(other->templateId)) throw E_INVALIDARG;
                for (const auto& [_,id]:other->cells) if (removed.contains(id)) throw E_INVALIDARG;
            }
            if (object.id!=rootId && object.custom.indicatorBar) for (const auto& entry:object.custom.indicatorBar->cells)
                if (removed.contains(entry.cellId) || removed.contains(entry.emptyImageId) ||
                    removed.contains(entry.filledImageId)) throw E_INVALIDARG;
            const auto referenced=[&](const LaunchAction& action) {
                if (!isObjectAction(action)) return false;
                const auto target=parseObjectAction(action.path);
                return target && removed.contains(target->id);
            };
            if (object.basic.clickAction && referenced(*object.basic.clickAction)) throw E_INVALIDARG;
        }
        if (!next.libraryMetadata.empty()) {
            const auto meta=nlohmann::json::parse(next.libraryMetadata);
            for (const auto& instance:meta.at("instances")) for (const auto& [_,runtime]:instance.at("elements").items())
                if (removed.contains(runtime.get<ObjectId>())) throw E_INVALIDARG;
        }
        if (next.selectedHighlight && removed.contains(*next.selectedHighlight)) throw E_INVALIDARG;
        if (removed.contains(next.selectedId)) next.selectedId=rootId;
        root->custom.indicatorBar=std::move(bar);
        root->custom.indicatorBar->emptyImagePath=std::move(emptyPath);
        if (root->basic.animation) root->basic.animation->value.ease=Ease::Off;
        if (!root->custom.indicatorBar->valid() || before.generation==UINT64_MAX) throw E_INVALIDARG;
        std::erase_if(next.links,[&](const ObjectLink& link){return removed.contains(link.child);});
        std::erase_if(next.objects,[&](const SavedObject& object){return removed.contains(object.id);});
        next.generation=before.generation+1;
        if (const auto hr=prepareSceneCandidate(next);FAILED(hr)) throw hr;
        result.removedIds.assign(removed.begin(),removed.end());
        result.candidate=std::move(next);result.changed=true;result.code=S_OK;
        result.message=L"기존 표시 막대를 공기 종류로 지정했습니다.";
    } catch (HRESULT hr) {result.code=hr;}
      catch (...) {result.code=E_INVALIDARG;}
    if (FAILED(result.code) && result.message.empty())
        result.message=L"기존 막대 구조나 참조가 공기 종류 전환 조건과 일치하지 않습니다.";
    return result;
}
}
