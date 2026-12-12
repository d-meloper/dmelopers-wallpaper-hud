#pragma once
#include "asset_particle_context.hpp"
#include "asset_particle_json.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "native/domains/persistence/profile_journal.hpp"

namespace hud {
inline const AssetParticleDefinition* findAssetParticleDefinition(const ProbeState& scene,
    const AssetParticleScope& scope,const std::string& id) {
    const auto found=std::find_if(scene.particleDefinitions.begin(),scene.particleDefinitions.end(),[&](const auto& value) {
        return particleDefinitionInScope(value,scope) && value.id==id;
    });
    return found==scene.particleDefinitions.end()?nullptr:&*found;
}
inline void setParticleClickBinding(ProbeState& scene,ObjectId id,bool enabled) {
    std::erase_if(scene.eventBindings,[&](const auto& binding) {
        return binding.objectId==id && binding.event==PlaybackEvent::Click;
    });
    if (enabled) scene.eventBindings.push_back({id});
}
inline ProbeState editAssetParticleDefinition(const ProbeState& current,const nlohmann::json& command) {
    auto candidate=current;
    const auto workspace=asset_script::readWorkspace(current);
    if (workspace.is_null()) throw E_ACCESSDENIED;
    const auto scope=assetParticleContext(current);
    if (scope.assetId.empty()) throw E_ACCESSDENIED;
    const auto operation=command.at("operation").get<std::string>();
    auto id=command.value("id",std::string{});
    if (operation=="remove") {
        if (!validParticleId(id)) throw E_INVALIDARG;
        std::erase_if(candidate.particleDefinitions,[&](const auto& definition) {
            return particleDefinitionInScope(definition,scope) && definition.id==id;
        });
        // Saved references intentionally remain; failed runtime requests log a warning.
        return candidate;
    }
    if (operation!="save") throw E_INVALIDARG;
    if (id.empty()) id=profile_detail::token();
    const auto* previous=findAssetParticleDefinition(current,scope,id);
    auto scriptId=command.value("scriptId",previous?previous->scriptId:std::string{});
    if (scriptId.empty() && command.contains("objectId"))
        scriptId=asset_script::objectOwner(workspace,stateUnsigned(command.at("objectId")));
    if (scriptId.empty()) for (const auto& script:workspace.at("scripts"))
        if (!script.contains("componentControls")) {scriptId=script.at("id").get<std::string>();break;}
    if (scriptId.empty() || !asset_script::descriptor(workspace,scriptId)) throw E_INVALIDARG;
    AssetParticleDefinition definition{scope.assetId,scope.revisionHash,id,scriptId,
        textWide(command.at("name").get<std::string>()),jsonParticleEmitter(command.at("config"))};
    if (!definition.valid()) throw E_INVALIDARG;
    const auto found=std::find_if(candidate.particleDefinitions.begin(),candidate.particleDefinitions.end(),[&](const auto& value) {
        return particleDefinitionInScope(value,scope) && value.id==id;
    });
    if (found==candidate.particleDefinitions.end()) candidate.particleDefinitions.push_back(std::move(definition));
    else *found=std::move(definition);
    return candidate;
}
inline ProbeState editParticlePlayback(const ProbeState& current,const nlohmann::json& command) {
    auto candidate=current;
    const auto objectId=stateUnsigned(command.at("objectId"));
    const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& object) { return object.id==objectId; });
    if (found==candidate.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    ParticlePlaybackComponent playback{command.at("particleId").get<std::string>()};
    if (!playback.valid() || !command.at("playOnClick").is_boolean()) throw E_INVALIDARG;
    if (assetParticleContext(current,objectId).assetId.empty()) throw E_ACCESSDENIED;
    found->basic.particlePlayback=std::move(playback);
    setParticleClickBinding(candidate,objectId,command.at("playOnClick").get<bool>());
    return candidate;
}
inline void mergeAssetParticleState(ProbeState& target,const ProbeState& source) {
    for (const auto& definition:source.particleDefinitions) {
        const auto key=particleDefinitionKey(definition);
        const auto found=std::find_if(target.particleDefinitions.begin(),target.particleDefinitions.end(),[&](const auto& value) {
            return particleDefinitionKey(value)==key;
        });
        if (found==target.particleDefinitions.end()) target.particleDefinitions.push_back(definition);
        else if (*found!=definition) throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    for (const auto& binding:source.eventBindings)
        if (std::find(target.eventBindings.begin(),target.eventBindings.end(),binding)==target.eventBindings.end())
            target.eventBindings.push_back(binding);
}
inline void rebaseAuthoringParticleScope(ProbeState& scene,const std::string& nextMetadata) {
    const auto before=assetParticleContext(scene);
    const auto after=assetParticleContext(nextMetadata);
    if (before.assetId.empty() || before.assetId!=after.assetId || before==after) return;
    for (auto& definition:scene.particleDefinitions) if (particleDefinitionInScope(definition,before)) {
        definition.assetId=after.assetId;definition.revisionHash=after.revisionHash;
    }
    std::map<std::string,AssetParticleDefinition> seen;
    std::erase_if(scene.particleDefinitions,[&](const auto& definition) {
        const auto [at,inserted]=seen.emplace(particleDefinitionKey(definition),definition);
        if (!inserted && at->second!=definition) throw HRESULT_FROM_WIN32(ERROR_CRC);
        return !inserted;
    });
}
inline void pruneAssetParticleScopes(ProbeState& scene) {
    if (scene.libraryMetadata.empty()) return;
    const auto metadata=nlohmann::json::parse(scene.libraryMetadata);
    std::vector<AssetParticleScope> scopes;
    for (const auto& instance:metadata.value("instances",nlohmann::json::array()))
        scopes.push_back({instance.at("assetId").get<std::string>(),instance.value("hash",std::string{})});
    std::erase_if(scene.particleDefinitions,[&](const auto& definition) {
        return !definition.assetId.empty() && std::find(scopes.begin(),scopes.end(),definition.scope())==scopes.end();
    });
    std::erase_if(scene.eventBindings,[&](const auto& binding) {
        return std::none_of(scene.objects.begin(),scene.objects.end(),[&](const auto& object) { return object.id==binding.objectId; });
    });
}
inline void selectAssetParticleState(ProbeState& target,const ProbeState& source,const std::set<ObjectId>& selected) {
    for (const auto& binding:source.eventBindings) if (selected.contains(binding.objectId)) target.eventBindings.push_back(binding);
    for (auto& object:target.objects) if (object.basic.particlePlayback) {
        const auto scope=assetParticleContext(source,object.id);
        const auto* definition=findAssetParticleDefinition(source,scope,object.basic.particlePlayback->particleId);
        if (!definition) continue; // Missing runtime targets are preserved as references.
        auto value=*definition;
        const auto sameId=std::find_if(target.particleDefinitions.begin(),target.particleDefinitions.end(),[&](const auto& entry) { return entry.id==value.id; });
        if (sameId!=target.particleDefinitions.end()) {
            if (sameId->config==value.config) {object.basic.particlePlayback->particleId=sameId->id;continue;}
            value.id=profile_detail::token();object.basic.particlePlayback->particleId=value.id;
        }
        target.particleDefinitions.push_back(std::move(value));
    }
}
inline void makeAssetParticleStatePortable(ProbeState& scene,const nlohmann::json& descriptors) {
    std::set<std::string> scriptIds;
    for (const auto& script:descriptors) scriptIds.insert(script.at("id").get<std::string>());
    if (scriptIds.empty()) throw E_INVALIDARG;
    const auto fallback=descriptors.at(0).at("id").get<std::string>();
    for (auto& definition:scene.particleDefinitions) {
        if (!scriptIds.contains(definition.scriptId)) definition.scriptId=fallback;
        definition.assetId.clear();definition.revisionHash.clear();
    }
}
}
