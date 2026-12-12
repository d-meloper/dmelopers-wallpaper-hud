#pragma once
#include "audio_playback_component.hpp"
#include "native/playback_event.hpp"
#include <algorithm>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace hud {
inline bool validAudioId(const std::string& id) {
    return !id.empty() && id.size()<=128 && std::all_of(id.begin(),id.end(),[](unsigned char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
    });
}
struct AssetAudioPlaylist {
    std::string assetId,revisionHash,id,scriptId;
    std::wstring name;
    std::vector<std::wstring> tracks;
    bool valid() const {
        if (!validAudioId(id) || (!assetId.empty() && !validAudioId(assetId)) ||
            (!scriptId.empty() && !validAudioId(scriptId)) ||
            (!revisionHash.empty() && (revisionHash.size()!=64 || !std::all_of(revisionHash.begin(),revisionHash.end(),[](char c) {
                return (c>='0' && c<='9') || (c>='a' && c<='f');
            }))) || name.empty() || name.size()>120 || !AudioPlaybackComponent{name}.valid() || tracks.empty() || tracks.size()>256) return false;
        std::set<std::wstring> unique;
        for (const auto& path:tracks)
            if (path.empty() || !AudioPlaybackComponent{path}.valid() || !unique.insert(path).second) return false;
        return true;
    }
    std::string key() const { return assetId+"/"+revisionHash+"/"+id; }
    bool operator==(const AssetAudioPlaylist&) const=default;
};
struct AudioEventBinding {
    std::uint64_t objectId{};
    PlaybackEvent event{PlaybackEvent::Click};
    bool operator==(const AudioEventBinding&) const=default;
};
struct AudioSceneState {
    std::vector<AssetAudioPlaylist> playlists;
    std::vector<AudioEventBinding> events;
    bool empty() const { return playlists.empty() && events.empty(); }
    bool valid(std::size_t limit) const {
        if (playlists.size()>limit || events.size()>limit) return false;
        std::set<std::string> keys;
        std::set<std::pair<std::uint64_t,PlaybackEvent>> bindings;
        for (const auto& value:playlists) if (!value.valid() || !keys.insert(value.key()).second) return false;
        for (const auto& value:events)
            if (!value.objectId || value.objectId>=UINT64_MAX-1 || value.event>PlaybackEvent::DetailSceneOpen ||
                !bindings.emplace(value.objectId,value.event).second) return false;
        return true;
    }
    bool hasDetailSceneOpenEvents() const {
        return std::ranges::any_of(events,[](const auto& value){return value.event==PlaybackEvent::DetailSceneOpen;});
    }
    std::size_t encodedBytes() const {
        if (empty()) return 0;
        std::size_t bytes=4*sizeof(std::uint32_t)+events.size()*sizeof(std::uint64_t);
        if (hasDetailSceneOpenEvents()) bytes+=events.size()*sizeof(PlaybackEvent);
        for (const auto& value:playlists) {
            bytes+=6*sizeof(std::uint32_t)+sizeof(wchar_t)*(value.assetId.size()+value.revisionHash.size()+
                value.id.size()+value.scriptId.size()+value.name.size());
            for (const auto& path:value.tracks) bytes+=sizeof(std::uint32_t)+sizeof(wchar_t)*path.size();
        }
        return bytes;
    }
    bool operator==(const AudioSceneState&) const=default;
};
}
