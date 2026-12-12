#pragma once
#include "asset_particle.hpp"
#include "playback_event_json.hpp"
#include "particle_emitter_json.hpp"

namespace hud {
inline nlohmann::json assetParticleDefinitionJson(const AssetParticleDefinition& value,bool scoped=true) {
    if (!value.valid()) throw E_INVALIDARG;
    nlohmann::json result{{"id",value.id},{"name",textUtf8(value.name)},{"config",particleEmitterJson(value.config)}};
    if (scoped) { result["assetId"]=value.assetId;result["revisionHash"]=value.revisionHash;result["scriptId"]=value.scriptId; }
    return result;
}
inline AssetParticleDefinition jsonAssetParticleDefinition(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=3u) throw E_INVALIDARG;
    AssetParticleDefinition result;
    result.id=value.at("id").get<std::string>();result.name=textWide(value.at("name").get<std::string>());
    result.config=jsonParticleEmitter(value.at("config"));
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json particlePlaybackJson(const ParticlePlaybackComponent& value) {
    if (!value.valid()) throw E_INVALIDARG;
    return {{"particleId",value.particleId}};
}
inline ParticlePlaybackComponent jsonParticlePlayback(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=1) throw E_INVALIDARG;
    ParticlePlaybackComponent result{value.at("particleId").get<std::string>()};
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json particleEventBindingJson(const ParticleEventBinding& value) {
    return {{"objectId",value.objectId},{"event",playbackEventName(value.event)},{"action","particle.play"}};
}
inline ParticleEventBinding jsonParticleEventBinding(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=3 || value.at("action")!="particle.play") throw E_INVALIDARG;
    if (!value.at("objectId").is_number_integer() || (!value.at("objectId").is_number_unsigned() && value.at("objectId").get<std::int64_t>()<0)) throw E_INVALIDARG;
    const auto id=value.at("objectId").get<std::uint64_t>();if (!id || id>=UINT64_MAX-1) throw E_INVALIDARG;
    return {id,jsonPlaybackEvent(value.at("event"))};
}
}
