#pragma once
#include "native/asset_particle_context.hpp"
#include "audio_playlist.hpp"

namespace hud {
// Both systems resolve the existing asset provenance; playlist IDs are local to that exact pin.
inline bool audioPlaylistInScope(const AssetAudioPlaylist& value,const AssetParticleScope& scope) {
    return value.assetId==scope.assetId && value.revisionHash==scope.revisionHash;
}
inline const AssetAudioPlaylist* findAudioPlaylist(const AudioSceneState& audio,const AssetParticleScope& scope,const std::string& id) {
    const auto found=std::find_if(audio.playlists.begin(),audio.playlists.end(),[&](const auto& value) {
        return value.id==id && audioPlaylistInScope(value,scope);
    });
    return found==audio.playlists.end()?nullptr:&*found;
}
}
