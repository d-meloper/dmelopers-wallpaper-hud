#pragma once
#include "asset_particle.hpp"
#include <set>
#include <span>
#include <utility>

namespace hud {
inline constexpr std::uint32_t assetParticleStateTag=0x54525041;

inline bool hasDetailSceneOpenEvents(std::span<const ParticleEventBinding> bindings) {
    return std::ranges::any_of(bindings,[](const auto& binding){return binding.event==PlaybackEvent::DetailSceneOpen;});
}

inline bool validAssetParticleState(std::span<const AssetParticleDefinition> definitions,
    std::span<const ParticleEventBinding> bindings,std::size_t limit) {
    if (definitions.size()>limit || bindings.size()>limit) return false;
    std::set<std::string> keys;
    for (const auto& definition:definitions)
        if (!definition.valid() || !keys.insert(particleDefinitionKey(definition)).second) return false;
    std::set<std::pair<std::uint64_t,PlaybackEvent>> targets;
    for (const auto& binding:bindings)
        if (!binding.objectId || binding.objectId>=UINT64_MAX-1 || binding.event>PlaybackEvent::DetailSceneOpen ||
            !targets.emplace(binding.objectId,binding.event).second) return false;
    return true;
}

// Exact size of the optional scene tail. ASCII identifiers use the same UTF-16
// string record as names/paths; no serialization or scene copy is needed here.
inline std::size_t assetParticleStateEncodedBytes(std::span<const AssetParticleDefinition> definitions,
    std::span<const ParticleEventBinding> bindings) {
    if (definitions.empty() && bindings.empty()) return 0;
    std::size_t bytes=4*sizeof(std::uint32_t)+bindings.size()*sizeof(std::uint64_t);
    if (hasDetailSceneOpenEvents(bindings)) bytes+=bindings.size()*sizeof(PlaybackEvent);
    for (const auto& definition:definitions) {
        const auto& config=definition.config;
        bytes+=6*sizeof(std::uint32_t)+sizeof(wchar_t)*(definition.assetId.size()+definition.revisionHash.size()+
            definition.id.size()+definition.scriptId.size()+definition.name.size()+config.imagePath.size());
        bytes+=6*sizeof(std::uint32_t)+2*sizeof(double)+sizeof(std::int64_t)+
            config.tuning.values.size()*sizeof(double);
    }
    return bytes;
}
}
