#pragma once
#include "asset_particle.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "third_party/nlohmann/json.hpp"

namespace hud {
// An object's existing asset provenance selects the particle namespace. Runtime
// registration numbers never become another persisted object reference.
inline AssetParticleScope assetParticleContextFromMetadata(const nlohmann::json& metadata,std::uint64_t objectId) {
    const auto workspace=metadata.find("assetScriptWorkspace");
    const auto hasWorkspace=workspace!=metadata.end() && workspace->is_object();
    const auto authoringAsset=hasWorkspace?workspace->value("assetId",std::string{}):std::string{};
    bool authoredObject=!objectId;
    if (objectId && hasWorkspace) {
        const auto scripts=workspace->find("scripts");
        if (scripts!=workspace->end()) for (const auto& script:*scripts) {
            const auto ids=script.find("objectIds");
            if (ids!=script.end()) for (const auto& id:*ids)
                if (id.get<std::uint64_t>()==objectId) authoredObject=true;
        }
    }
    AssetParticleScope authoredScope;
    const auto edit=metadata.find("editMode");
    const nlohmann::json* origin=nullptr;
    if (objectId && edit!=metadata.end() && edit->contains("objects")) {
        const auto& objects=edit->at("objects");
        const auto candidate=objects.find(std::to_string(objectId));
        if (candidate!=objects.end()) origin=&*candidate;
    }
    const auto instances=metadata.find("instances");
    if (instances!=metadata.end()) for (const auto& instance:*instances) {
        if (authoredObject && !authoringAsset.empty() && instance.value("assetId",std::string{})==authoringAsset)
            authoredScope={authoringAsset,instance.value("hash",std::string{})};
        bool owns=!objectId && !authoringAsset.empty() && instance.value("assetId",std::string{})==authoringAsset;
        if (objectId && instance.contains("elements")) for (const auto& item:instance.at("elements").items()) {
            if (item.value().get<std::uint64_t>()==objectId) { owns=true;break; }
        }
        if (!owns && objectId && instance.contains("attachmentIds"))
            owns=std::ranges::any_of(instance.at("attachmentIds"),[&](const auto& id){return id==objectId;});
        if (!owns && origin)
            owns=origin->at("instanceId")==instance.at("id") && origin->at("assetId")==instance.at("assetId");
        if (owns) return {instance.at("assetId").get<std::string>(),instance.value("hash",std::string{})};
    }
    if (!authoredScope.assetId.empty()) return authoredScope;
    // An unsaved asset workspace may not have a published pin yet.
    return authoredObject && !authoringAsset.empty()?AssetParticleScope{authoringAsset,{}}:AssetParticleScope{};
}
inline AssetParticleScope assetParticleContext(const std::string& encoded,std::uint64_t objectId=0) {
    if (encoded.empty()) return {};
    const auto metadata=nlohmann::json::parse(encoded);
    if (!metadata.is_object()) throw E_INVALIDARG;
    return assetParticleContextFromMetadata(metadata,objectId);
}
inline AssetParticleScope assetParticleContext(const ProbeState& scene,std::uint64_t objectId=0) {
    return assetParticleContext(scene.libraryMetadata,objectId);
}
inline bool particleDefinitionInScope(const AssetParticleDefinition& definition,const AssetParticleScope& scope) {
    return definition.assetId==scope.assetId && definition.revisionHash==scope.revisionHash;
}
}
