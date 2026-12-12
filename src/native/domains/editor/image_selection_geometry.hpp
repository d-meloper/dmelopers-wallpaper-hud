#pragma once

#include "batch_component_edit.hpp"
#include "native/domains/scene/child_size.hpp"
#include "resize_geometry.hpp"
#include <cmath>
#include <limits>
#include <optional>
#include <string_view>

namespace hud {
inline std::optional<resize_geometry::Size> imageAspectSize(const Object& current,unsigned imageWidth,
    unsigned imageHeight,const ChildSizeComponent* childSize) {
    const resize_geometry::Size size{current.width,current.height},source{imageWidth,imageHeight};
    if (!resize_geometry::valid(size) || !resize_geometry::valid(source)) return {};
    const auto aspect=source.first/source.second;
    if (std::abs(size.first/size.second-aspect)<=aspect*(8*std::numeric_limits<double>::epsilon())) return size;
    const bool widthLinked=childSize && childSize->widthEnabled;
    const bool heightLinked=childSize && childSize->heightEnabled;
    if (widthLinked && heightLinked) return {};
    if (widthLinked) return resize_geometry::scaledSize(source,source,size.first/source.first);
    if (heightLinked) return resize_geometry::scaledSize(source,source,size.second/source.second);
    return resize_geometry::sizeForArea(size,source);
}

template<class Entry,class FindObject>
std::optional<resize_geometry::Size> imageSelectionSize(const ObjectGraph& graph,const Entry& before,
    const Object& pose,const FindObject& find,std::wstring_view selected,unsigned width,unsigned height) {
    if (selected.empty()) return {};
    if (before.basic.image && (before.basic.image->path==selected ||
        imageVisualIdentity(before.basic.image->path)==imageVisualIdentity(selected))) return {};
    const auto parent=before.custom.item?graph.parent(before.id):std::nullopt;
    const auto* slot=parent?find(*parent):nullptr;
    if ((slot && slot->custom.slot) || hasSlotLinkedSize(graph,before.id,find) ||
        batchManagedIndicatorChild(graph,before.id,find)) return {};
    const auto* childSize=activeChildSizeBinding(before);
    if (childSize && childSize->widthEnabled && childSize->heightEnabled) return {};
    const auto size=imageAspectSize(pose,width,height,childSize);
    if (!size) throw E_INVALIDARG;
    const resize_geometry::Size rounded{wholeObjectSize(size->first),wholeObjectSize(size->second)};
    if (rounded==resize_geometry::Size{pose.width,pose.height}) return {};
    return rounded;
}

inline void fitSavedImageSelection(const ProbeState& before,ProbeState& candidate,const std::set<ObjectId>& targets,
    unsigned width,unsigned height) {
    const auto graph=batchGraph(before);
    std::map<ObjectId,const SavedObject*> originals;
    for (const auto& object:before.objects) originals.emplace(object.id,&object);
    const auto find=[&](ObjectId id) -> const SavedObject* {
        const auto found=originals.find(id);
        return found==originals.end()?nullptr:found->second;
    };
    bool resized=false;
    for (auto& object:candidate.objects) {
        if (!object.basic.image || !targets.contains(object.id)) continue;
        const auto* original=find(object.id);
        if (!original) throw E_INVALIDARG;
        const auto size=imageSelectionSize(graph,*original,original->transform,find,object.basic.image->path,width,height);
        if (!size) continue;
        const auto position=Point{object.transform.x,object.transform.y};
        batchSetSize(object,size->first,size->second);
        if (objectGroupOwnsChild(graph,object.id,find)) {
            object.transform.x=position.x;
            object.transform.y=position.y;
        }
        resized=true;
    }
    if (resized) {
        const auto code=prepareSceneCandidate(candidate,{},nullptr,SceneInputPolicy::PreservePointerPolicy,
            SceneCandidateEncoding::DeferToCommit);
        if (FAILED(code)) throw code;
    }
}
}
