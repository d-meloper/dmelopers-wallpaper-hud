#pragma once

#include "native/domains/assets/asset_resource_consumers.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "resource_layer_selections.hpp"

namespace hud {

struct SceneOpeningChanges {
    std::size_t removed{},renamed{};
    bool changed() const { return removed || renamed; }
};

namespace scene_opening {

inline bool emptyObject(const SavedObject& object) {
    const auto& pose=object.transform;
    if (!object.name.empty() || !object.disabledComponents.empty() || pose.leftClickAllowed || pose.rightClickAllowed ||
        pose.dragAllowed || pose.blockEditInput || pose.updateMs!=-1) return false;
    if (object.basic.image && (!object.basic.image->path.empty() || object.basic.image->animationSpeed)) return false;
    if (object.basic.text && (!object.basic.text->content.empty() || !object.basic.text->font.path.empty())) return false;
    return std::ranges::none_of(componentDescriptors,[&](const auto& component) {
        return component.type!=ComponentType::Image && component.type!=ComponentType::Text &&
            hasComponent(object,component.type);
    });
}

inline void protectOwnedObjects(const nlohmann::json& metadata,std::set<ObjectId>& candidates) {
    using nlohmann::json;
    if (!metadata.is_object() || metadata.value("version",0)!=2 || !metadata.at("instances").is_array())
        throw E_INVALIDARG;
    // Every non-structural object in an asset workspace belongs to a source script.
    if (const auto workspace=metadata.find(asset_script::workspaceKey);
        workspace!=metadata.end() && !workspace->is_null()) {
        candidates.clear();
        return;
    }
    for (const auto& instance:metadata.at("instances"))
        for (const auto& id:instance.at("elements")) candidates.erase(stateUnsigned(id));
    const auto edits=edit_mode::readSceneEditsFromJson(metadata);
    for (const auto& [id,_]:edits.objects) candidates.erase(id);
    for (const auto& [_,group]:edits.groups) for (const auto& member:group.members)
        if (const auto* id=std::get_if<ObjectId>(&member)) candidates.erase(*id);
    if (const auto section=metadata.find("editMode");section!=metadata.end() && section->contains("locked"))
        for (const auto& id:section->at("locked")) candidates.erase(stateUnsigned(id));

    const auto protectKeys=[&](const json& map) {
        if (!map.is_object()) throw E_INVALIDARG;
        for (const auto& [id,_]:map.items()) candidates.erase(stateUnsigned(json(id)));
    };
    if (const auto gallery=metadata.find(personalGalleryMetadataKey);gallery!=metadata.end()) {
        protectKeys(gallery->at("images"));
        protectKeys(gallery->at("geometry"));
    }
    if (const auto layers=metadata.find(resource_layers::selectionKey);layers!=metadata.end())
        if (const auto authored=layers->find("authoredObjects");authored!=layers->end()) protectKeys(*authored);
    if (const auto supplies=metadata.find(resource_consumers::supplyMetadataKey);supplies!=metadata.end()) {
        if (!supplies->is_object()) throw E_INVALIDARG;
        for (const auto& [slot,record]:supplies->items())
            if (const auto id=resource_consumers::supplyObjectId(slot,record.at("type").get_ref<const std::string&>()))
                candidates.erase(*id);
    }
}

inline void protectReferencedObjects(const ProbeState& scene,std::set<ObjectId>& candidates) {
    if (candidates.empty()) return;
    for (const auto& link:scene.links) {
        candidates.erase(link.parent);
        candidates.erase(link.child);
    }
    if (scene.selectedHighlight) candidates.erase(*scene.selectedHighlight);
    for (const auto& event:scene.audio.events) candidates.erase(event.objectId);
    for (const auto& event:scene.eventBindings) candidates.erase(event.objectId);
    for (const auto& object:scene.objects) {
        if (candidates.empty()) return;
        // Continue past every match to protect all targets of the same object.
        edit_mode::scene_detail::removalReferenceMatching(object,[&](ObjectId id) {
            candidates.erase(id);
            return false;
        });
        if (object.custom.slot && object.custom.slot->itemSizeLink)
            candidates.erase(object.custom.slot->itemSizeLink->itemId);
        if (object.custom.objectGroup && object.custom.objectGroup->publicPrefab)
            for (const auto& [_,baseline]:object.custom.objectGroup->publicPrefab->appliedDefaults)
                candidates.erase(baseline.itemId);
    }
}

} // namespace scene_opening

// Only use on an opening scene candidate. Keep the original for recovery if
// ownership or the remaining scene cannot be verified.
inline SceneOpeningChanges prepareSceneOpening(ProbeState& scene) {
    using namespace scene_opening;
    constexpr std::wstring_view oldRoot=L"세부 장면",oldBackdrop=L"세부 장면 배경";
    try {
        std::set<ObjectId> candidates;
        bool mayRename=false;
        for (const auto& object:scene.objects) {
            if (emptyObject(object)) candidates.insert(object.id);
            mayRename=mayRename || object.name==oldRoot || object.name==oldBackdrop;
        }
        if (candidates.empty() && !mayRename) return {};

        protectReferencedObjects(scene,candidates);
        detail_scene::Registry detail;
        if (!scene.libraryMetadata.empty() && (mayRename || !candidates.empty())) {
            const auto metadata=nlohmann::json::parse(scene.libraryMetadata);
            detail=detail_scene::readRegistry(metadata);
            candidates.erase(detail.root);
            candidates.erase(detail.backdrop);
            for (const auto id:detail.contents) candidates.erase(id);
            if (!candidates.empty()) protectOwnedObjects(metadata,candidates);
        }

        const auto replacementName=[&](const SavedObject& object) -> const wchar_t* {
            if (detail.root && object.id==detail.root && object.name==oldRoot) return detail_scene::rootDisplayName;
            if (detail.backdrop && object.id==detail.backdrop && object.name==oldBackdrop) return detail_scene::backdropDisplayName;
            return nullptr;
        };
        if (candidates.empty() && (!detail.root || std::ranges::none_of(scene.objects,replacementName))) return {};

        auto updated=scene;
        SceneOpeningChanges changes;
        for (auto& object:updated.objects) if (const auto* name=replacementName(object)) {
            object.name=name;
            ++changes.renamed;
        }
        for (const auto id:candidates) observeSceneId(updated.nextObjectId,id);
        if (candidates.contains(updated.selectedId)) updated.selectedId=UINT64_MAX;
        changes.removed=std::erase_if(updated.objects,[&](const auto& object) {return candidates.contains(object.id);});
        if (FAILED(validateSceneContent(updated))) return {};
        scene=std::move(updated);
        return changes;
    } catch (...) {
        return {};
    }
}

} // namespace hud
