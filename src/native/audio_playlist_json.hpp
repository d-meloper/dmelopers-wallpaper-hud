#pragma once
#include "native/domains/audio/audio_playlist.hpp"
#include "playback_event_json.hpp"
#include "text_codec.hpp"
#include <tuple>

namespace hud {
inline nlohmann::json audioPlaybackJson(const AudioPlaybackComponent& value) {
    if (!value.valid()) throw E_INVALIDARG;
    return value.playlistId.empty()?nlohmann::json{{"path",textUtf8(value.path)}}:
        nlohmann::json{{"playlistId",value.playlistId}};
}
inline AudioPlaybackComponent jsonAudioPlayback(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=1) throw E_INVALIDARG;
    AudioPlaybackComponent result;
    if (value.contains("path")) result.path=textWide(value.at("path").get<std::string>());
    else result.playlistId=value.at("playlistId").get<std::string>();
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json audioPlaylistJson(const AssetAudioPlaylist& value,bool scoped=true) {
    if (!value.valid()) throw E_INVALIDARG;
    auto tracks=nlohmann::json::array();for (const auto& path:value.tracks) tracks.push_back(textUtf8(path));
    nlohmann::json result{{"id",value.id},{"name",textUtf8(value.name)},{"tracks",std::move(tracks)}};
    if (scoped) {result["assetId"]=value.assetId;result["revisionHash"]=value.revisionHash;result["scriptId"]=value.scriptId;}
    return result;
}
inline AssetAudioPlaylist jsonAudioPlaylist(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=3u) throw E_INVALIDARG;
    AssetAudioPlaylist result;
    result.id=value.at("id").get<std::string>();result.name=textWide(value.at("name").get<std::string>());
    const auto& tracks=value.at("tracks");if (!tracks.is_array() || tracks.empty() || tracks.size()>256) throw E_INVALIDARG;
    for (const auto& path:tracks) result.tracks.push_back(textWide(path.get<std::string>()));
    if (!result.valid()) throw E_INVALIDARG;
    return result;
}
inline nlohmann::json audioEventJson(const AudioEventBinding& value) {
    return {{"objectId",value.objectId},{"event",playbackEventName(value.event)},{"action","audio.play"}};
}
inline AudioEventBinding jsonAudioEvent(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=3 || value.at("action")!="audio.play" ||
        !value.at("objectId").is_number_integer() ||
        (!value.at("objectId").is_number_unsigned() && value.at("objectId").get<std::int64_t>()<0)) throw E_INVALIDARG;
    const auto id=value.at("objectId").get<std::uint64_t>();if (!id || id>=UINT64_MAX-1) throw E_INVALIDARG;
    return {id,jsonPlaybackEvent(value.at("event"))};
}
inline void appendAudioSceneJson(nlohmann::json& value,const AudioSceneState& audio) {
    if (!audio.playlists.empty()) {
        value["audioPlaylists"]=nlohmann::json::array();
        for (const auto& playlist:audio.playlists) value["audioPlaylists"].push_back(audioPlaylistJson(playlist));
    }
    for (const auto& event:audio.events) {
        if (!value.contains("eventBindings")) value["eventBindings"]=nlohmann::json::array();
        value["eventBindings"].push_back(audioEventJson(event));
    }
}
inline nlohmann::json audioSceneContent(const nlohmann::json& scene) {
    auto playlists=scene.value("audioPlaylists",nlohmann::json::array()),events=nlohmann::json::array();
    for (auto& value:playlists) {value.erase("assetId");value.erase("revisionHash");value.erase("scriptId");}
    for (const auto& value:scene.value("eventBindings",nlohmann::json::array()))
        if (value.value("action",std::string{})=="audio.play") events.push_back(value);
    std::sort(playlists.begin(),playlists.end(),[](const auto& a,const auto& b){return a.at("id")<b.at("id");});
    std::sort(events.begin(),events.end(),[](const auto& a,const auto& b){
        return std::tie(a.at("objectId"),a.at("event"))<std::tie(b.at("objectId"),b.at("event"));
    });
    return {{"playlists",std::move(playlists)},{"events",std::move(events)}};
}
}
