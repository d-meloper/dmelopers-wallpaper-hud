#pragma once

#include "object_group_edit.hpp"
#include "native/resource_fallback.hpp"
#include "native/domains/scene/scene_layout_system.hpp"

namespace hud {

// This composition belongs only to the editor's paint pass. The graph, object
// IDs and prepared resources of the accepted scene remain owned by SceneManager.
struct ObjectGroupCountPreview {
    ObjectId groupId{};
    std::uint64_t epoch{},generation{};
    std::string owner;
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneLayoutSystem layout;
    std::set<ObjectId> changed;

    void prepare(const ProbeState& before,const PublicObjectGroupSession& session,std::span<const SceneObject> live,
        unsigned countX,unsigned countY,const std::map<ObjectId,edit_mode::ObjectOrigin>& originAdditions={}) {
        const auto source=std::ranges::find(before.objects,groupId,&SavedObject::id);
        if (source==before.objects.end() || !source->custom.objectGroup) throw E_ACCESSDENIED;
        const auto& group=*source->custom.objectGroup;
        auto candidate=before;
        addPublicObjectGroupCandidateOrigins(candidate,originAdditions);
        auto staged=session;
        auto change=resizePublicObjectGroup(candidate,groupId,countX,countY,group.spaceX,group.spaceY,&staged);
        reconcilePublicObjectGroupStructure(before,candidate,groupId,change);
        const auto code=prepareSceneCandidate(candidate,{},nullptr,SceneInputPolicy::Normalize,SceneCandidateEncoding::DeferToCommit);
        if (FAILED(code)) throw code;

        auto images=session.images;
        std::map<ObjectId,const SceneObject*> originals;
        for (const auto& object:live) {
            originals.emplace(object.id,&object);
            if (object.basic.image && !object.basic.image->path.empty() && object.image())
                images.insert_or_assign(object.basic.image->path,object.image());
        }
        const auto missing=gallery_scene::missingObjects(candidate.libraryMetadata);
        objects.reserve(candidate.objects.size());
        for (const auto& saved:candidate.objects) {
            if (!graph.add(saved.id)) throw E_INVALIDARG;
            auto& object=objects.emplace_back(restoreObject(saved));
            if (auto& image=object.basic.image;image && !image->path.empty()) {
                if (const auto found=images.find(image->path);found!=images.end()) image->image=found->second;
                if (const auto found=originals.find(saved.id);found!=originals.end()) {
                    const auto& previous=found->second->basic.image;
                    if (previous && previous->image==image->image) image->animation=previous->animation;
                }
            } else if (image && missing.contains(saved.id)) image->image=missingResourceImage();
        }
        if (!graph.assignLinks(candidate.links)) throw E_INVALIDARG;
        change.includeAffected(changed);
        layout.setTooltipRuntimeEnabled(false);
    }
};

} // namespace hud
