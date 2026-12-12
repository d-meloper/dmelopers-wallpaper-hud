#pragma once
#include "native/domains/audio/audio_playlist_context.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "audio_playlist_json.hpp"
#include "native/domains/persistence/profile_journal.hpp"
#include <map>
#include <set>

namespace hud {
inline ProbeState editAudioPlaylist(const ProbeState& current,const nlohmann::json& command) {
    auto candidate=current;
    const auto workspace=asset_script::readWorkspace(current);
    const auto scope=assetParticleContext(current);
    if (workspace.is_null() || scope.assetId.empty()) throw E_ACCESSDENIED;
    const auto id=command.at("id").get<std::string>();if (!validAudioId(id)) throw E_INVALIDARG;
    const auto operation=command.at("operation").get<std::string>();
    if (operation=="remove") {
        for (const auto& object:current.objects)
            if (object.basic.audioPlayback && object.basic.audioPlayback->playlistId==id &&
                assetParticleContext(current,object.id)==scope) throw HRESULT_FROM_WIN32(ERROR_BUSY);
        std::erase_if(candidate.audio.playlists,[&](const auto& value){return value.id==id && audioPlaylistInScope(value,scope);});
        return candidate;
    }
    if (operation!="save") throw E_INVALIDARG;
    const auto* previous=findAudioPlaylist(current.audio,scope,id);
    const auto scriptId=command.value("scriptId",previous?previous->scriptId:std::string{});
    if (scriptId.empty() || !asset_script::descriptor(workspace,scriptId)) throw E_INVALIDARG;
    auto value=jsonAudioPlaylist(nlohmann::json{{"id",id},{"name",command.at("name")},{"tracks",command.at("tracks")}});
    value.assetId=scope.assetId;value.revisionHash=scope.revisionHash;value.scriptId=scriptId;
    const auto found=std::find_if(candidate.audio.playlists.begin(),candidate.audio.playlists.end(),[&](const auto& entry) {
        return entry.id==id && audioPlaylistInScope(entry,scope);
    });
    if (found==candidate.audio.playlists.end()) candidate.audio.playlists.push_back(std::move(value));else *found=std::move(value);
    return candidate;
}
inline ProbeState editAudioPlayback(const ProbeState& current,const nlohmann::json& command) {
    auto candidate=current;const auto id=stateUnsigned(command.at("objectId"));
    const auto found=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& object){return object.id==id;});
    if (found==candidate.objects.end()) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    const auto scope=assetParticleContext(current,id);
    const auto playlistId=command.at("playlistId").get<std::string>();
    if (scope.assetId.empty() || !validAudioId(playlistId) || !command.at("playOnClick").is_boolean()) throw E_INVALIDARG;
    if (!findAudioPlaylist(current.audio,scope,playlistId)) throw HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    AudioPlaybackComponent playback;playback.playlistId=playlistId;found->basic.audioPlayback=std::move(playback);
    std::erase_if(candidate.audio.events,[&](const auto& binding){
        return binding.objectId==id && binding.event==PlaybackEvent::Click;
    });
    if (command.at("playOnClick").get<bool>()) candidate.audio.events.push_back({id});
    return candidate;
}
inline void mergeAssetAudioState(ProbeState& target,const ProbeState& source) {
    for (const auto& value:source.audio.playlists) {
        const auto found=std::find_if(target.audio.playlists.begin(),target.audio.playlists.end(),[&](const auto& entry){return entry.key()==value.key();});
        if (found==target.audio.playlists.end()) target.audio.playlists.push_back(value);
        else if (*found!=value) throw HRESULT_FROM_WIN32(ERROR_CRC);
    }
    for (const auto& event:source.audio.events)
        if (std::find(target.audio.events.begin(),target.audio.events.end(),event)==target.audio.events.end()) target.audio.events.push_back(event);
}
inline void rebaseAuthoringAudioScope(ProbeState& scene,const std::string& nextMetadata) {
    const auto before=assetParticleContext(scene),after=assetParticleContext(nextMetadata);
    if (before.assetId.empty() || before.assetId!=after.assetId || before==after) return;
    for (auto& value:scene.audio.playlists) if (audioPlaylistInScope(value,before)) {
        value.assetId=after.assetId;value.revisionHash=after.revisionHash;
    }
    std::map<std::string,AssetAudioPlaylist> seen;
    std::erase_if(scene.audio.playlists,[&](const auto& value) {
        const auto [at,inserted]=seen.emplace(value.key(),value);
        if (!inserted && at->second!=value) throw HRESULT_FROM_WIN32(ERROR_CRC);
        return !inserted;
    });
}
inline void pruneAssetAudioScopes(ProbeState& scene) {
    if (scene.libraryMetadata.empty()) return;
    const auto metadata=nlohmann::json::parse(scene.libraryMetadata);
    std::set<std::pair<std::string,std::string>> scopes;
    for (const auto& instance:metadata.value("instances",nlohmann::json::array()))
        scopes.emplace(instance.at("assetId").get<std::string>(),instance.value("hash",std::string{}));
    std::erase_if(scene.audio.playlists,[&](const auto& value){return !value.assetId.empty() && !scopes.contains({value.assetId,value.revisionHash});});
    std::erase_if(scene.audio.events,[&](const auto& event){return std::none_of(scene.objects.begin(),scene.objects.end(),[&](const auto& object){return object.id==event.objectId;});});
}
enum class SelectedAudioScopes { Preserve, MergeIntoAsset };
inline void selectAssetAudioState(ProbeState& target,const ProbeState& source,const std::set<ObjectId>& selected,
    SelectedAudioScopes scopes) {
    for (const auto& event:source.audio.events) if (selected.contains(event.objectId)) target.audio.events.push_back(event);
    std::map<std::string,std::string> selectedIds;
    std::set<std::string> usedLocalIds;
    for (auto& object:target.objects) if (object.basic.audioPlayback && !object.basic.audioPlayback->playlistId.empty()) {
        const auto* value=findAudioPlaylist(source.audio,assetParticleContext(source,object.id),object.basic.audioPlayback->playlistId);
        if (!value) continue;
        const auto [mapping,inserted]=selectedIds.try_emplace(value->key(),value->id);
        if (inserted) {
            auto copy=*value;
            if (scopes==SelectedAudioScopes::MergeIntoAsset && !usedLocalIds.insert(copy.id).second) {
                do {copy.id=profile_detail::token();} while (!usedLocalIds.insert(copy.id).second);
                mapping->second=copy.id;
            }
            target.audio.playlists.push_back(std::move(copy));
        }
        object.basic.audioPlayback->playlistId=mapping->second;
    }
}
inline void makeAssetAudioStatePortable(ProbeState& scene,const nlohmann::json& descriptors) {
    std::set<std::string> scripts;for (const auto& value:descriptors) scripts.insert(value.at("id").get<std::string>());
    if (scripts.empty()) throw E_INVALIDARG;
    for (auto& value:scene.audio.playlists) {
        if (!scripts.contains(value.scriptId)) value.scriptId=descriptors.at(0).at("id").get<std::string>();
        value.assetId.clear();value.revisionHash.clear();
    }
}
}
