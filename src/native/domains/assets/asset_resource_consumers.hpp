#pragma once

#include "asset_resource_repository.hpp"
#include "native/gallery_scene.hpp"
#include "native/resource_layer_custom.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include <algorithm>
#include <charconv>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace hud::resource_consumers {
using Path=std::filesystem::path;
using Json=nlohmann::json;

// A selection either names its supplying asset or reads a verified managed
// payload for a directly imported resource.
struct Selection {
    std::string type,name,assetId,sha256,runtimeFile;
    Path payload;
};

inline constexpr char supplyMetadataKey[]="assetResourceSupply";

inline std::string supplySlot(ObjectId objectId,std::string_view type,std::string_view member) {
    if (!member.empty()) return std::string(member);
    if (objectId) return std::to_string(objectId)+":"+std::string(type);
    return {};
}

inline std::optional<ObjectId> supplyObjectId(std::string_view slot,std::string_view type) {
    const auto separator=slot.find(':');
    if (separator==slot.npos) return {};
    const auto suffix=slot.substr(separator+1);
    if (suffix!=type && !(suffix.size()>type.size() && suffix.starts_with(type) && suffix[type.size()]==':'))
        return {};
    ObjectId id{};
    const auto* end=slot.data()+separator;
    const auto parsed=std::from_chars(slot.data(),end,id);
    if (parsed.ptr!=end || parsed.ec!=std::errc{} || !id) return {};
    return id;
}

// A component or definition owns the live path. Remember provenance only for
// an explicit choice because different suppliers can share the same payload.
inline void recordAssetSource(Json& sceneMetadata,ObjectId objectId,
    const asset_resource_repository::Entry& entry,std::string_view member={}) {
    const auto slot=supplySlot(objectId,entry.kind,member);
    if (slot.empty()) throw E_INVALIDARG;
    sceneMetadata[supplyMetadataKey][slot]={{"source","asset"},{"assetId",entry.assetId},
        {"type",entry.kind},{"name",entry.name},{"sha256",entry.sha256}};
}

inline void recordCustomSource(Json& sceneMetadata,ObjectId objectId,
    const custom_resources::Entry& entry,std::string_view member={}) {
    const auto slot=supplySlot(objectId,entry.type,member);
    if (slot.empty()) throw E_INVALIDARG;
    sceneMetadata[supplyMetadataKey][slot]={{"source","custom"},{"type",entry.type},{"sha256",entry.sha256}};
}

inline void remapObjectSources(Json& sceneMetadata,const std::map<ObjectId,ObjectId>& mapping) {
    const auto supply=sceneMetadata.find(supplyMetadataKey);
    if (supply==sceneMetadata.end()) return;
    auto moved=Json::object();
    for (auto& [key,record]:supply->items()) {
        const auto id=supplyObjectId(key,record.at("type").get_ref<const std::string&>());
        if (!id) {
            moved[key]=std::move(record);
        } else if (const auto target=mapping.find(*id);target!=mapping.end()) {
            moved[std::to_string(target->second)+key.substr(key.find(':'))]=std::move(record);
        }
    }
    if (moved.empty()) sceneMetadata.erase(supply);
    else *supply=std::move(moved);
}

class CaptureIndex {
public:
    explicit CaptureIndex(const Path& profileRoot)
        : root_(profile_detail::normalized(profileRoot)),
          assets_(asset_resource_repository::read(root_)),
          custom_(custom_resources::list(root_)) {}

    std::optional<Selection> capture(const Json& sceneMetadata,ObjectId objectId,
        std::string_view type,const Path& path,std::string_view preferredAsset={},
        std::string_view member={}) const {
        if (!path.is_absolute()) return {};
        const auto current=profile_detail::normalized(path);
        const auto candidates=assets_.identify(type,current);
        bool importedGalleryImage=false;
        if (type=="image" && objectId && member.empty()) {
            const auto* choice=gallery_scene::selection(sceneMetadata,objectId);
            if (choice && !choice->value("missing",false) &&
                samePath(current,profile_detail::path(choice->value("applied",std::string{})))) {
                const auto& source=choice->at("assetId").get_ref<const std::string&>();
                const auto& key=choice->at("key").get_ref<const std::string&>();
                const auto explicitSource=std::ranges::find_if(candidates,[&](const auto& entry) {
                    return entry.assetId==source && !entry.galleryImageId.empty() &&
                        entry.assetId+":"+entry.galleryImageId==key;
                });
                if (explicitSource!=candidates.end()) return assetSelection(*explicitSource);
                importedGalleryImage=source=="custom" || key.starts_with(source+":custom/");
            }
        }

        const auto retained=std::ranges::find_if(custom_,[&](const auto& entry) {
            return entry.type==type && samePath(current,entry.path);
        });
        if (!importedGalleryImage) {
            const auto supply=sceneMetadata.find(supplyMetadataKey);
            if (supply!=sceneMetadata.end()) {
                const auto choice=supply->find(supplySlot(objectId,type,member));
                if (choice!=supply->end() && choice->at("type").get_ref<const std::string&>()==type) {
                    const auto& source=choice->at("source").get_ref<const std::string&>();
                    if (source=="custom" && retained!=custom_.end() && choice->at("sha256")==retained->sha256)
                        return customSelection(*retained);
                    if (source=="asset") {
                        const auto name=asset_resource_repository::normalizeName(choice->at("name").get_ref<const std::string&>());
                        const auto provider=std::ranges::find_if(candidates,[&](const auto& entry) {
                            return choice->at("assetId")==entry.assetId && choice->at("sha256")==entry.sha256 &&
                                name==entry.normalizedName;
                        });
                        if (provider!=candidates.end()) return assetSelection(*provider);
                    }
                }
            }
        }
        if (!importedGalleryImage) {
            const auto preferred=std::ranges::find_if(candidates,[&](const auto& entry) {
                return entry.assetId==preferredAsset;
            });
            if (preferred!=candidates.end()) return assetSelection(*preferred);
        }
        if (retained!=custom_.end()) return customSelection(*retained);
        if (!importedGalleryImage && !candidates.empty()) {
            const auto& first=candidates.front();
            if (std::ranges::all_of(candidates,[&](const auto& entry) {
                return entry.assetId==first.assetId && entry.normalizedName==first.normalizedName;
            })) return assetSelection(first);
            // A shared filename alone cannot establish which asset supplied it.
            return {};
        }
        return captureManaged(type,current);
    }

private:
    static bool samePath(const Path& left,const Path& right) {
        return right.is_absolute() && profile_detail::same(left,profile_detail::normalized(right));
    }
    static Selection assetSelection(const asset_resource_repository::Entry& entry) {
        return {entry.kind,entry.name,entry.assetId,entry.sha256,resource_layers::text(entry.path.filename()),{}};
    }
    static Selection customSelection(const custom_resources::Entry& entry) {
        return {entry.type,entry.name,{},entry.sha256,entry.runtimeFile,entry.payload};
    }
    std::optional<Selection> captureManaged(std::string_view type,const Path& path) const {
        const auto file=resource_layers::text(path.filename());
        if (type=="image") {
            if (!managedImageKey(root_/L"images",path)) return {};
        } else if (type=="audio") {
            const auto hash=managedAudioKey(root_,path);
            if (!hash || !verifyAudioAsset(profileReadPath(path),*hash)) return {};
        } else if (type=="font") {
            const auto hash=resource_layers::text(path.stem());
            if (!profile_detail::same(root_/L"fonts",path.parent_path()) ||
                !verifyTextFont(path,hash)) return {};
        } else return {};

        profile_detail::ordinaryPath(root_,path);
        const auto readable=profileReadPath(path);
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(readable))) return {};
        auto name=type=="image"?imageAssetOriginalName(readable):std::wstring{};
        if (name.empty()) name=path.filename().wstring();
        return Selection{std::string(type),profile_detail::utf8(name),{},audioFileHash(readable),file,path};
    }

    Path root_;
    asset_resource_repository::Index assets_;
    std::vector<custom_resources::Entry> custom_;
};

inline std::wstring_view objectResource(const SavedObject& object,std::string_view type) {
    if (type=="image" && object.basic.image) return object.basic.image->path;
    if (type=="audio" && object.basic.audioPlayback) return object.basic.audioPlayback->path;
    if (type=="font" && object.basic.text) return object.basic.text->font.path;
    return {};
}

// An empty result selects the verified native default supplied by the caller.
// A missing default leaves the image/audio empty or uses the default TextFont.
inline bool projectObjectResource(SavedObject& object,std::string_view type,const Path& resolved,
    std::string_view sha256,const SavedObject* fallback=nullptr) {
    if (!resolved.empty() && !resolved.is_absolute()) return false;
    if (type=="image" && object.basic.image) {
        auto& image=*object.basic.image;
        if (!resolved.empty()) image.path=resolved.wstring();
        else if (fallback && fallback->basic.image) {
            image.path=fallback->basic.image->path;
            image.nineSlice=fallback->basic.image->nineSlice;
        } else {
            image.path.clear();
            image.nineSlice={};
        }
        return true;
    }
    if (type=="audio" && object.basic.audioPlayback) {
        auto& source=*object.basic.audioPlayback;
        if (!resolved.empty()) source={resolved.wstring(),{}};
        else source=fallback && fallback->basic.audioPlayback?*fallback->basic.audioPlayback:AudioPlaybackComponent{};
        return true;
    }
    if (type=="font" && object.basic.text) {
        auto& font=object.basic.text->font;
        if (!resolved.empty()) {
            if (!resource_layers::hash(sha256)) return false;
            try {
                const auto faces=textFontFileFaces(resolved);
                const auto found=std::ranges::find_if(faces,[&](const auto& face) {
                    return face.font.faceIndex==font.faceIndex && face.font.hash==sha256;
                });
                if (found==faces.end()) return false;
                font=found->font;
            } catch (HRESULT code) {
                if (code==E_OUTOFMEMORY || code==HRESULT_FROM_WIN32(ERROR_CANCELLED)) throw;
                return false;
            }
        } else font=fallback && fallback->basic.text?fallback->basic.text->font:TextFont{};
        return true;
    }
    return false;
}

inline bool projectPlaylistTrack(AssetAudioPlaylist& playlist,std::size_t index,const Path& resolved,
    const AssetAudioPlaylist* fallback=nullptr) {
    if (index>=playlist.tracks.size() || (!resolved.empty() && !resolved.is_absolute())) return false;
    if (!resolved.empty()) playlist.tracks[index]=resolved.wstring();
    else if (fallback && index<fallback->tracks.size()) playlist.tracks[index]=fallback->tracks[index];
    else playlist.tracks[index].clear();
    return true;
}

// Call after applying all original track positions, which must stay stable
// until the last selection has been projected.
inline bool finishPlaylistTracks(AssetAudioPlaylist& playlist) {
    std::set<std::wstring> seen;
    std::erase_if(playlist.tracks,[&](const auto& track) {
        return track.empty() || !seen.insert(track).second;
    });
    return !playlist.tracks.empty();
}

inline std::wstring_view indicatorEmptyImage(const SavedObject& object) {
    if (object.custom.indicatorBar) return object.custom.indicatorBar->emptyImagePath;
    return {};
}

inline bool projectIndicatorEmptyImage(SavedObject& object,const Path& resolved,const SavedObject* fallback=nullptr) {
    if (!object.custom.indicatorBar || (!resolved.empty() && !resolved.is_absolute())) return false;
    if (!resolved.empty()) object.custom.indicatorBar->emptyImagePath=resolved.wstring();
    else if (fallback && fallback->custom.indicatorBar)
        object.custom.indicatorBar->emptyImagePath=fallback->custom.indicatorBar->emptyImagePath;
    else object.custom.indicatorBar->emptyImagePath.clear();
    return true;
}

inline bool projectParticleImage(AssetParticleDefinition& definition,const Path& resolved,
    const AssetParticleDefinition* fallback=nullptr) {
    if (!resolved.empty() && !resolved.is_absolute()) return false;
    if (!resolved.empty()) definition.config.imagePath=resolved.wstring();
    else if (fallback) definition.config.imagePath=fallback->config.imagePath;
    else definition.config.imagePath.clear();
    return true;
}
} // namespace hud::resource_consumers

