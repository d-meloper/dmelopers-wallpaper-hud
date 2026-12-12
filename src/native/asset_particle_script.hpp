#pragma once
#include "asset_particle_json.hpp"
#include "audio_playlist_json.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include <set>
#include <tuple>

namespace hud {
inline nlohmann::json assetParticleContent(const nlohmann::json& scene) {
    auto definitions=scene.value("particleDefinitions",nlohmann::json::array());
    auto events=scene.value("eventBindings",nlohmann::json::array());
    events.erase(std::remove_if(events.begin(),events.end(),[](const auto& event){return event.value("action",std::string{})=="audio.play";}),events.end());
    for (auto& definition:definitions) {definition.erase("assetId");definition.erase("revisionHash");}
    std::sort(definitions.begin(),definitions.end(),[](const auto& a,const auto& b) { return a.at("id").template get<std::string>()<b.at("id").template get<std::string>(); });
    std::sort(events.begin(),events.end(),[](const auto& a,const auto& b) {
        return std::tie(a.at("objectId"),a.at("event"))<std::tie(b.at("objectId"),b.at("event"));
    });
    return {{"definitions",std::move(definitions)},{"events",std::move(events)}};
}
inline nlohmann::json assetParticleContent(const ProbeState& scene) {
    auto value=nlohmann::json{{"particleDefinitions",nlohmann::json::array()},{"eventBindings",nlohmann::json::array()}};
    for (const auto& definition:scene.particleDefinitions) value["particleDefinitions"].push_back(assetParticleDefinitionJson(definition));
    for (const auto& event:scene.eventBindings) value["eventBindings"].push_back(particleEventBindingJson(event));
    return assetParticleContent(value);
}
inline const nlohmann::json& assetParticleDeclarations(const nlohmann::json& script) {
    static const auto empty=nlohmann::json::array();
    return script.contains("particleDefinitions")?script.at("particleDefinitions"):empty;
}
inline const nlohmann::json& assetParticleEventDeclarations(const nlohmann::json& script) {
    static const auto empty=nlohmann::json::array();
    return script.contains("eventBindings")?script.at("eventBindings"):empty;
}
inline void readAssetParticleDeclarations(ProbeState& scene,const nlohmann::json& document,
    const std::string& scriptId,const std::set<ObjectId>& owned) {
    const auto& definitions=assetParticleDeclarations(document);
    const auto& events=assetParticleEventDeclarations(document);
    if (!definitions.is_array() || !events.is_array() ||
        definitions.size()>stateLimits::objects || events.size()>stateLimits::objects) throw E_INVALIDARG;
    for (const auto& entry:definitions) {
        auto value=jsonAssetParticleDefinition(entry);value.scriptId=scriptId;
        if (scene.particleDefinitions.size()>=stateLimits::objects ||
            std::any_of(scene.particleDefinitions.begin(),scene.particleDefinitions.end(),[&](const auto& definition) { return definition.id==value.id; }))
            throw E_INVALIDARG;
        scene.particleDefinitions.push_back(std::move(value));
    }
    const auto playlists=document.value("audioPlaylists",nlohmann::json::array());
    if (!playlists.is_array() || playlists.size()>stateLimits::objects) throw E_INVALIDARG;
    for (const auto& entry:playlists) {
        auto value=jsonAudioPlaylist(entry);value.scriptId=scriptId;
        if (scene.audio.playlists.size()>=stateLimits::objects || std::any_of(scene.audio.playlists.begin(),scene.audio.playlists.end(),[&](const auto& p){return p.id==value.id;})) throw E_INVALIDARG;
        scene.audio.playlists.push_back(std::move(value));
    }
    for (const auto& entry:events) {
        if (entry.value("action",std::string{})=="audio.play") {
            const auto value=jsonAudioEvent(entry);
            if (!owned.contains(value.objectId) || scene.audio.events.size()>=stateLimits::objects ||
                std::find(scene.audio.events.begin(),scene.audio.events.end(),value)!=scene.audio.events.end()) throw E_INVALIDARG;
            scene.audio.events.push_back(value);continue;
        }
        const auto value=jsonParticleEventBinding(entry);
        if (!owned.contains(value.objectId) || scene.eventBindings.size()>=stateLimits::objects ||
            std::find(scene.eventBindings.begin(),scene.eventBindings.end(),value)!=scene.eventBindings.end()) throw E_INVALIDARG;
        scene.eventBindings.push_back(value);
    }
}
inline void writeAssetParticleDeclarations(nlohmann::json& document,const ProbeState& scene,
    const std::string& scriptId,const std::set<ObjectId>& owned) {
    auto definitions=nlohmann::json::array(),events=nlohmann::json::array();
    for (const auto& definition:scene.particleDefinitions) if (definition.scriptId==scriptId)
        definitions.push_back(assetParticleDefinitionJson(definition,false));
    for (const auto& event:scene.eventBindings) if (owned.contains(event.objectId)) events.push_back(particleEventBindingJson(event));
    if (!definitions.empty()) document["particleDefinitions"]=std::move(definitions);
    auto playlists=nlohmann::json::array();
    for (const auto& value:scene.audio.playlists) if (value.scriptId==scriptId) playlists.push_back(audioPlaylistJson(value,false));
    for (const auto& value:scene.audio.events) if (owned.contains(value.objectId)) events.push_back(audioEventJson(value));
    if (!playlists.empty()) document["audioPlaylists"]=std::move(playlists);
    if (!events.empty()) document["eventBindings"]=std::move(events);
}
}
