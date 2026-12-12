#pragma once
#include "particle_emitter_component.hpp"
#include "playback_event.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace hud {
inline std::optional<std::string> narrowParticleId(std::wstring_view value) {
    if (std::any_of(value.begin(),value.end(),[](wchar_t character){return character<=0 || character>127;}))
        return std::nullopt;
    std::string result;
    result.reserve(value.size());
    for (const auto character:value) result.push_back(static_cast<char>(character));
    return result;
}
inline bool validParticleId(const std::string& value) noexcept {
    return !value.empty() && value.size()<=128 && std::all_of(value.begin(),value.end(),[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.';
    });
}
struct AssetParticleScope {
    std::string assetId,revisionHash;
    bool operator==(const AssetParticleScope&) const=default;
};
struct AssetParticleDefinition {
    std::string assetId,revisionHash,id,scriptId;
    std::wstring name;
    ParticleEmitterComponent config;
    bool valid() const noexcept {
        return validParticleId(id) && (assetId.empty() || validParticleId(assetId)) &&
            (scriptId.empty() || validParticleId(scriptId)) &&
            (revisionHash.empty() || (revisionHash.size()==64 && std::all_of(revisionHash.begin(),revisionHash.end(),[](unsigned char c) {
                return (c>='0' && c<='9') || (c>='a' && c<='f');
            }))) && !name.empty() && name.size()<=120 && name.find(L'\0')==name.npos && config.valid();
    }
    AssetParticleScope scope() const { return {assetId,revisionHash}; }
    bool operator==(const AssetParticleDefinition&) const=default;
};
inline std::string particleDefinitionKey(const AssetParticleDefinition& value) {
    return value.assetId+"/"+value.revisionHash+"/"+value.id;
}
struct ParticlePlaybackComponent {
    std::string particleId;
    bool valid() const noexcept { return particleId.empty() || validParticleId(particleId); }
    bool operator==(const ParticlePlaybackComponent&) const=default;
};
struct ParticleEventBinding {
    std::uint64_t objectId{};
    PlaybackEvent event{PlaybackEvent::Click};
    bool operator==(const ParticleEventBinding&) const=default;
};
}
