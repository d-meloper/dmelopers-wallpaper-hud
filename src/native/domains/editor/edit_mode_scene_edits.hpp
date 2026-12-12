#pragma once

#include "native/domains/assets/asset_script_state.hpp"
#include "edit_mode_groups.hpp"
#include "edit_mode_source.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/domains/persistence/state_core.hpp"

namespace hud::edit_mode {

struct SceneEdits {
    std::map<ObjectId,ObjectOrigin> objects;
    EditGroups groups;
};

inline bool validOrigin(const ObjectOrigin& origin) {
    const auto& source=origin.source;
    return asset_script::safeId(origin.instanceId) && asset_script::safeId(source.assetId) &&
        source.revision>0 && source.revision<=stateLimits::revisions && asset_script::safeId(source.prefabId);
}

namespace scene_detail {
using Json=nlohmann::json;

inline Json emptySceneEditsMetadata() {
    return {{"version",2},{"instances",Json::array()}};
}

inline Json readEditableSceneMetadata(std::string_view encoded) {
    if (encoded.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
    return encoded.empty()?emptySceneEditsMetadata():parseSceneLibraryMetadata(encoded);
}

inline ObjectId checkedId(const Json& value) {
    const auto id=stateUnsigned(value);
    if (id>=UINT64_MAX-1) throw E_INVALIDARG;
    return id;
}

inline SceneEdits read(const Json& metadata) {
    SceneEdits result;
    if (!metadata.contains("editMode")) return result;
    const auto& section=metadata.at("editMode");
    if (!section.is_object() || section.size()!=3 || !section.at("objects").is_object() ||
        section.at("objects").size()>stateLimits::objects)
        throw E_INVALIDARG;
    const auto version=stateUnsigned(section.at("version"));
    if (version==1) {
        const auto& locked=section.at("locked");
        if (!locked.is_array() || locked.size()>stateLimits::objects) throw E_INVALIDARG;
        std::set<ObjectId> ids;
        for (const auto& value:locked) if (!ids.insert(checkedId(value)).second) throw E_INVALIDARG;
    } else if (version==2) result.groups=readEditGroups(section.at("groups"));
    else throw E_INVALIDARG;
    for (const auto& [key,value]:section.at("objects").items()) {
        const auto id=checkedId(key);
        if (key!=std::to_string(id) || !value.is_object() || value.size()!=4) throw E_INVALIDARG;
        const auto revision=stateUnsigned(value.at("revision"));
        if (revision>stateLimits::revisions) throw E_INVALIDARG;
        auto origin=ObjectOrigin{value.at("instanceId").get<std::string>(),
            {value.at("assetId").get<std::string>(),static_cast<unsigned>(revision),value.at("prefabId").get<std::string>()}};
        if (!validOrigin(origin) || !result.objects.emplace(id,std::move(origin)).second) throw E_INVALIDARG;
    }
    return result;
}
}

inline SceneEdits readSceneEditsFromJson(const nlohmann::json& metadata) {
    if (!metadata.is_object()) throw E_INVALIDARG;
    return scene_detail::read(metadata);
}

inline SceneEdits readSceneEdits(std::string_view metadata,const nlohmann::json* parsedMetadata=nullptr) {
    if (metadata.empty()) return {};
    if (metadata.size()>stateLimits::metadataBytes) throw E_INVALIDARG;
    if (parsedMetadata) return readSceneEditsFromJson(*parsedMetadata);
    return readSceneEditsFromJson(parseSceneLibraryMetadata(metadata));
}

inline bool writeSceneEditsToJson(nlohmann::json& metadata,const SceneEdits& edits) {
    using scene_detail::Json;
    if (edits.objects.size()>stateLimits::objects)
        throw E_INVALIDARG;
    if (!metadata.is_object() || metadata.value("version",0)!=2 || !metadata.at("instances").is_array())
        throw E_INVALIDARG;
    if (edits.objects.empty() && edits.groups.empty()) return metadata.erase("editMode")!=0;
    Json objects=Json::object();
    for (const auto& [id,origin]:edits.objects) {
        if (id>=UINT64_MAX-1 || !validOrigin(origin)) throw E_INVALIDARG;
        objects[std::to_string(id)]={{"instanceId",origin.instanceId},{"assetId",origin.source.assetId},
            {"revision",origin.source.revision},{"prefabId",origin.source.prefabId}};
    }
    metadata["editMode"]=edits.groups.empty()?
        Json{{"version",1},{"objects",std::move(objects)},{"locked",Json::array()}}:
        Json{{"version",2},{"objects",std::move(objects)},{"groups",editGroupsJson(edits.groups)}};
    return true;
}

inline std::string encodeSceneEditsMetadata(const nlohmann::json& metadata) {
    auto encoded=metadata.dump();
    if (encoded.size()>stateLimits::metadataBytes) throw HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    return encoded;
}

// The optional JSON belongs to the current candidate and reflects its write on success.
inline void writeSceneEdits(ProbeState& state,const SceneEdits& edits,nlohmann::json* parsedMetadata=nullptr) {
    using scene_detail::Json;
    if (edits.objects.size()>stateLimits::objects) throw E_INVALIDARG;
    if (state.libraryMetadata.empty() && edits.objects.empty() && edits.groups.empty()) return;
    Json localMetadata;
    auto& metadata=parsedMetadata?*parsedMetadata:localMetadata;
    if (state.libraryMetadata.empty()) metadata=scene_detail::emptySceneEditsMetadata();
    else if (!parsedMetadata) metadata=parseSceneLibraryMetadata(state.libraryMetadata);
    if (writeSceneEditsToJson(metadata,edits))
        state.libraryMetadata=encodeSceneEditsMetadata(metadata);
}

// Only copied nodes own origins or group memberships in a remapped scene. Omitted runtime
// IDs are dropped, while the asset and its recipe identities remain unchanged.
inline void remapSceneEdits(ProbeState& state,const std::map<ObjectId,ObjectId>& mapping) {
    const auto original=readSceneEdits(state.libraryMetadata);
    if (original.objects.empty() && original.groups.empty()) return;
    SceneEdits remapped;
    for (const auto& [id,source]:original.objects) {
        const auto found=mapping.find(id);
        if (found!=mapping.end() && !remapped.objects.emplace(found->second,source).second) throw E_INVALIDARG;
    }
    remapped.groups=remapEditGroups(original.groups,mapping);
    writeSceneEdits(state,remapped);
}

inline void pruneSceneEdits(ProbeState& state,nlohmann::json* parsedMetadata=nullptr) {
    auto edits=readSceneEdits(state.libraryMetadata,parsedMetadata);
    if (edits.objects.empty() && edits.groups.empty()) return;
    std::map<ObjectId,ObjectId> live;
    for (const auto& object:state.objects) live.emplace(object.id,object.id);
    const auto objects=std::erase_if(edits.objects,[&](const auto& entry){return !live.contains(entry.first);});
    auto groups=remapEditGroups(edits.groups,live);
    if (objects || groups!=edits.groups) {
        edits.groups=std::move(groups);
        writeSceneEdits(state,edits,parsedMetadata);
    }
}

namespace scene_detail {
inline void reconcileRemoval(ProbeState& candidate,const SceneEdits& edits,const std::set<ObjectId>& removed,
    Json* parsedMetadata=nullptr) {
    if (candidate.libraryMetadata.empty() || edits.objects.empty()) {
        reconcileSceneOwnership(candidate,removed,parsedMetadata);
        return;
    }
    Json localMetadata;
    auto& metadata=parsedMetadata?*parsedMetadata:localMetadata;
    if (!parsedMetadata) metadata=Json::parse(candidate.libraryMetadata);
    const Json previous=metadata.at("instances");
    reconcileSceneOwnership(candidate,removed,&metadata);
    auto& instances=metadata.at("instances");
    if (instances.size()==previous.size()) return;
    std::set<std::string> retained,remaining;
    for (const auto& [_,origin]:edits.objects) retained.insert(origin.instanceId);
    for (const auto& instance:instances) remaining.insert(instance.at("id").get<std::string>());
    for (auto instance:previous) {
        const auto id=instance.at("id").get<std::string>();
        if (!retained.contains(id) || remaining.contains(id)) continue;
        // The old exact members are still tombstones. Keep their instance for
        // the surviving scene-owned additions without expanding its baseline.
        auto tombstones=instance.value("tombstones",Json::array());
        for (const auto& [stable,runtime]:instance.at("elements").items()) {
            if (!removed.contains(checkedId(runtime))) continue;
            const auto stableId=stateUnsigned(stable);
            if (std::find(tombstones.begin(),tombstones.end(),Json(stableId))==tombstones.end())
                tombstones.push_back(stableId);
        }
        instance["tombstones"]=std::move(tombstones);
        instances.push_back(std::move(instance));
    }
    candidate.libraryMetadata=metadata.dump();
}
} // namespace scene_detail

} // namespace hud::edit_mode
