#pragma once

#include "native/domains/scene/child_size.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "profile_transaction.hpp"
#include "resource_data_codec.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string_view>

namespace hud::gallery_scene {
using Json=nlohmann::json;
inline constexpr auto& metadataKey=personalGalleryMetadataKey;

inline Json metadata(const ProbeState& state) {
    return state.libraryMetadata.empty()?Json::object():Json::parse(state.libraryMetadata);
}
inline Json shape(const SavedObject& object) {
    const auto& value=object.transform;
    Json result={{"width",value.width},{"height",value.height},{"explicit",value.sizeExplicit}};
    if (object.basic.text) result["textMode"]=static_cast<unsigned>(object.basic.text->sizeMode);
    return result;
}
enum class GeometryLayer { Base, Applied };

inline void restoreGeometry(SavedObject& object,const Json& entry,GeometryLayer layer) {
    const bool applied=layer==GeometryLayer::Applied;
    const auto& size=entry.at(applied?"applied":"base");
    const auto width=size.at("width").get<double>(),height=size.at("height").get<double>();
    if (object.basic.text && size.contains("textMode"))
        object.basic.text->sizeMode=static_cast<TextSizeMode>(size.at("textMode").get<unsigned>());
    if (entry.value("preserveLinkedItemSize",false) && object.custom.slot && object.custom.slot->itemSizeLink &&
        object.custom.slot->itemSizeLink->sizeEnabled)
        rebaseSlotItemSizeLink(*object.custom.slot->itemSizeLink,object.transform,width,height);
    object.transform.sizeExplicit=size.at("explicit").get<bool>();
    setObjectSizeFields(object.transform,object.basic,width,height,false,false);
    const auto direction=applied?1.0:-1.0;
    object.transform.x+=direction*entry.at("dx").get<double>();
    object.transform.y+=direction*entry.at("dy").get<double>();
}

inline void restoreLinkedItemGeometry(ProbeState& scene,const std::set<ObjectId>& restoredGeometry) {
    if (restoredGeometry.empty()) return;
    std::map<ObjectId,SavedObject*> objects;
    for (auto& object:scene.objects) objects.emplace(object.id,&object);
    const std::set<ObjectLink> links(scene.links.begin(),scene.links.end());
    for (auto& slot:scene.objects) {
        if (!slot.custom.slot || !slot.componentEnabled(ComponentType::Slot)) continue;
        auto& link=slot.custom.slot->itemSizeLink;
        if (!link || !links.contains({slot.id,link->itemId})) continue;
        // An area-preserving Item image only needs an Item geometry record.
        if (!restoredGeometry.contains(slot.id) && !(link->sizeEnabled && restoredGeometry.contains(link->itemId))) continue;
        const auto found=objects.find(link->itemId);
        if (found==objects.end()) continue;
        auto& item=*found->second;
        if (!item.custom.item || !item.componentEnabled(ComponentType::Item)) continue;
        if (link->sizeEnabled && !updateSlotItemSizeRatios(*link,slot.transform,item.transform)) throw E_INVALIDARG;
        if (link->positionRatios && !applySlotItemPosition(*link->positionRatios,slot.transform,item.transform)) throw E_INVALIDARG;
    }
}
inline std::string imagePath(const SavedObject& object) {
    return object.basic.image?profile_detail::utf8(object.basic.image->path):std::string{};
}
inline void setImageUnderlay(Json& choice,const SavedObject& object) {
    choice["base"]=imagePath(object);
    if (object.basic.image) choice.erase("baseHasImage");
    else choice["baseHasImage"]=false;
    if (choice.contains("appliedNineSlice"))
        choice["baseNineSlice"]=resource_data::nineSlice(object.basic.image?object.basic.image->nineSlice:ImageNineSlice{});
}
inline void restoreImageUnderlay(SavedObject& object,const Json& choice) {
    if (choice.value("baseHasImage",true)) {
        object.basic.image->path=profile_detail::path(choice.at("base").get_ref<const std::string&>()).wstring();
        if (const auto applied=choice.find("appliedNineSlice");applied!=choice.end() &&
            resource_data::readNineSlice(*applied)==object.basic.image->nineSlice)
            object.basic.image->nineSlice=resource_data::readNineSlice(choice.at("baseNineSlice"));
    } else {
        object.basic.image.reset();
        object.disabledComponents.erase(ComponentType::Image);
    }
}
inline void restoreImageOverlay(SavedObject& object,const SavedImage& image,const Json& choice) {
    if (!object.basic.image) object.basic.image=image;
    else {
        object.basic.image->path=image.path;
        if (choice.contains("appliedNineSlice")) object.basic.image->nineSlice=image.nineSlice;
    }
}

inline bool visualKeyRecorded(const Json& root,const std::string& entry,const std::string& digest) {
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return false;
    const auto keys=layer->find("visualKeys");
    if (keys==layer->end()) return false;
    const auto current=keys->find(entry);
    return current!=keys->end() && *current==digest;
}

inline bool recordVisualKey(Json& root,const std::string& entry,const std::string& digest,bool retain) {
    if (retain) {
        auto& layer=root[metadataKey];
        if (layer.is_null()) layer={{"images",Json::object()},{"geometry",Json::object()}};
        auto& current=layer["visualKeys"][entry];
        if (current==digest) return false;
        current=digest;
        return true;
    } else if (const auto layer=root.find(metadataKey);layer!=root.end()) {
        const auto keys=layer->find("visualKeys");
        if (keys==layer->end()) return false;
        const auto size=keys->size();
        for (auto item=keys->begin();item!=keys->end();)
            if (*item==digest) item=keys->erase(item);
            else ++item;
        if (keys->size()==size) return false;
        if (keys->empty()) layer->erase(keys);
        return true;
    }
    return false;
}

// V1 imports recorded their source as a Studio draft. Only selections with
// the gallery's explicit custom marker can be distinguished from authoring.
inline bool migrateLegacy(ProbeState& scene) {
    if (scene.libraryMetadata.find("\"galleryCustom\"")==std::string::npos) return false;
    auto root=metadata(scene);
    const auto selections=root.find("resourceLayerSelections");
    if (selections==root.end()) return false;
    bool changed=false;
    const auto migrate=[&](ObjectId id,const std::string& asset,Json& chosen,const Json* baseline) {
        if (!chosen.contains("sourceImage")) return false;
        const auto& source=chosen.at("sourceImage");
        if (!source.value("galleryCustom",false)) return false;
        const auto found=std::ranges::find(scene.objects,id,&SavedObject::id);
        if (found==scene.objects.end() || !found->basic.image || found->basic.image->path.empty() ||
            profile_detail::utf8(std::filesystem::path(found->basic.image->path).filename().wstring())!=
                source.value("managedFile",std::string{})) return false;
        auto& layer=root[metadataKey];
        if (layer.is_null()) layer={{"images",Json::object()},{"geometry",Json::object()}};
        const auto key=std::to_string(id);
        if (!layer.at("images").contains(key)) {
            std::string basePath;
            if (baseline) {
                const auto& basic=baseline->at("components").at("basic");
                if (basic.contains("image")) basePath=basic.at("image").value("path",std::string{});
                const auto& pose=baseline->at("transform");
                const auto width=pose.at("width").get<double>(),height=pose.at("height").get<double>();
                const auto area=width*height,displayed=found->transform.width*found->transform.height;
                if (area>0 && std::abs(area-displayed)<=area*1e-8 &&
                    (width!=found->transform.width || height!=found->transform.height)) {
                    const auto applied=shape(*found);
                    auto base=applied;
                    base["width"]=width;base["height"]=height;base["explicit"]=pose.at("sizeExplicit");
                    auto centered=found->transform;
                    if (adjustCentreForResize(centered,width,height,found->transform.width,found->transform.height))
                        layer.at("geometry")[key]={{"base",base},{"applied",applied},
                            {"dx",centered.x-found->transform.x},{"dy",centered.y-found->transform.y}};
                }
            }
            layer.at("images")[key]={{"assetId",asset},{"key",asset+":custom/images/"+source.at("managedFile").get<std::string>()},
                {"base",basePath},{"applied",imagePath(*found)},{"missing",false}};
            if (baseline && !baseline->at("components").at("basic").contains("image"))
                layer.at("images").at(key)["baseHasImage"]=false;
        }
        changed=true;return true;
    };
    auto& owners=selections->at("instances");
    const auto instances=root.value("instances",Json::array());
    for (const auto& instance:instances) {
        const auto owner=owners.find(instance.at("id").get_ref<const std::string&>());
        if (owner==owners.end()) continue;
        auto& objects=owner->at("objects");
        const auto defaults=instance.at("baseline").value("objects",Json::array());
        const auto& asset=instance.at("assetId").get_ref<const std::string&>();
        for (const auto& [stable,runtime]:instance.at("elements").items()) {
            const auto object=objects.find(stable);
            if (object==objects.end() || !object->contains("image")) continue;
            const auto id=stateUnsigned(Json(stable));
            const auto base=std::ranges::find_if(defaults,[id](const Json& value){return stateUnsigned(value.at("id"))==id;});
            if (migrate(stateUnsigned(runtime),asset,object->at("image"),base==defaults.end()?nullptr:&*base)) {
                object->erase("image");if (object->empty()) objects.erase(object);
            }
        }
        if (objects.empty()) owners.erase(owner);
    }
    if (const auto authored=selections->find("authoredObjects");authored!=selections->end()) {
        for (auto item=authored->begin();item!=authored->end();) {
            if (migrate(stateUnsigned(Json(item.key())),item->at("assetId").get_ref<const std::string&>(),item->at("image"),nullptr))
                item=authored->erase(item);
            else ++item;
        }
        if (authored->empty()) selections->erase(authored);
    }
    if (owners.empty() && !selections->contains("authoredObjects")) root.erase(selections);
    if (changed) scene.libraryMetadata=root.dump();
    return changed;
}

// These are the only fields the gallery can change. Keep their underlay so a
// later authoring save can preserve unrelated edits and invert the resize pivot.
template<class Find>
inline void recordLayer(Json& layer,const std::vector<SavedObject>& changes,const std::set<ObjectId>& targets,
    const Json& source,Find find) {
    if (layer.is_null()) layer={{"images",Json::object()},{"geometry",Json::object()}};
    if (!layer.is_object() || !layer.at("images").is_object() || !layer.at("geometry").is_object()) throw E_INVALIDARG;
    auto& images=layer.at("images");auto& geometry=layer.at("geometry");
    for (const auto& object:changes) {
        const auto* before=find(object.id);
        if (!before) throw E_INVALIDARG;
        const auto id=std::to_string(object.id);
        if (targets.contains(object.id)) {
            const auto prior=imagePath(*before);
            const auto found=images.find(id);
            Json choice=found!=images.end() && before->basic.image &&
                prior==found->at("applied").get_ref<const std::string&>()?*found:Json::object();
            if (choice.empty()) setImageUnderlay(choice,*before);
            if (object.basic.image) {
                const auto oldSlice=before->basic.image?before->basic.image->nineSlice:ImageNineSlice{};
                const auto& newSlice=object.basic.image->nineSlice;
                if (newSlice!=oldSlice) {
                    const auto applied=choice.find("appliedNineSlice");
                    if (applied==choice.end() || resource_data::readNineSlice(*applied)!=oldSlice)
                        choice["baseNineSlice"]=resource_data::nineSlice(oldSlice);
                    choice["appliedNineSlice"]=resource_data::nineSlice(newSlice);
                }
            }
            choice["key"]=source.at("galleryKey");
            choice["assetId"]=source.at("galleryAssetId");
            choice["applied"]=imagePath(object);
            choice["missing"]=false;
            images[id]=std::move(choice);
        }
        const auto from=shape(*before),to=shape(object);
        if (from==to) continue;
        const auto previous=geometry.find(id);
        const bool haveBase=previous!=geometry.end() && previous->at("applied")==from;
        const auto dx=object.transform.x-before->transform.x+(haveBase?previous->at("dx").get<double>():0.0);
        const auto dy=object.transform.y-before->transform.y+(haveBase?previous->at("dy").get<double>():0.0);
        const Json base=haveBase?previous->at("base"):from;
        geometry[id]={{"base",base},{"applied",to},{"dx",dx},{"dy",dy}};
        if (targets.contains(object.id) && object.custom.slot && object.componentEnabled(ComponentType::Slot))
            geometry.at(id)["preserveLinkedItemSize"]=true;
    }
}

template<class Find>
inline void record(Json& metadata,const std::vector<SavedObject>& changes,const std::set<ObjectId>& targets,
    const Json& source,Find find) {
    recordLayer(metadata[metadataKey],changes,targets,source,std::move(find));
}

inline const Json* selection(const Json& root,ObjectId id) {
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return nullptr;
    const auto& images=layer->at("images");
    const auto found=images.find(std::to_string(id));
    return found==images.end()?nullptr:&*found;
}
template<class Snapshot>
inline std::optional<std::string> libraryMetadataWithUpdatedNineSlice(const Snapshot& snapshot,
    const SavedObject& before,const ImageNineSlice& next) {
    const auto& root=snapshot.metadataRoot();
    const auto* choice=selection(root,before.id);
    if (!choice || !before.basic.image || choice->at("applied")!=imagePath(before) ||
        !choice->contains("appliedNineSlice") ||
        resource_data::readNineSlice(choice->at("appliedNineSlice"))!=before.basic.image->nineSlice) return {};
    auto updated=root;
    updated.at(metadataKey).at("images").at(std::to_string(before.id))["appliedNineSlice"]=resource_data::nineSlice(next);
    return snapshot.serializeLibraryMetadata(std::move(updated));
}

inline void remapResourceKeys(ProbeState& scene,const std::map<std::string,std::string>& remapped,
    std::string_view owner) {
    auto root=metadata(scene);
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return;
    bool changed=false;
    for (auto& entry:layer->at("images")) {
        const auto found=remapped.find(entry.at("key").get_ref<const std::string&>());
        if (found==remapped.end() || found->first==found->second) continue;
        entry["key"]=found->second;
        entry["assetId"]=owner;
        changed=true;
    }
    if (const auto keys=layer->find("visualKeys");keys!=layer->end()) {
        auto values=*keys;
        for (const auto& [previous,current]:remapped) {
            const auto old=keys->find(previous);
            if (previous==current || old==keys->end()) continue;
            if (!values.contains(current)) values[current]=*old;
            values.erase(previous);
            changed=true;
        }
        if (changed) *keys=std::move(values);
    }
    if (changed) scene.libraryMetadata=root.dump();
}

inline void remapObjects(Json& root,const std::map<ObjectId,ObjectId>& mapping) {
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return;
    for (const auto* field:{"images","geometry"}) {
        auto moved=Json::object();
        for (auto& [id,entry]:layer->at(field).items()) {
            const auto found=mapping.find(stateUnsigned(Json(id)));
            if (found!=mapping.end()) moved[std::to_string(found->second)]=std::move(entry);
        }
        (*layer)[field]=std::move(moved);
    }
}
inline Json copyObjectLayer(const Json& root,const SavedObject& object) {
    Json result;
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return result;
    if (const auto* image=selection(root,object.id);image && object.basic.image &&
        imagePath(object)==image->at("applied").get_ref<const std::string&>())
        result["image"]=*image;
    const auto& geometry=layer->at("geometry");
    if (const auto size=geometry.find(std::to_string(object.id));size!=geometry.end() && shape(object)==size->at("applied"))
        result["geometry"]=*size;
    return result;
}
inline void assignObjectLayer(Json& root,const SavedObject& object,const Json& copy) {
    if (copy.empty()) return;
    const auto image=copy.find("image"),geometry=copy.find("geometry");
    const bool copyImage=image!=copy.end() && object.basic.image &&
        imagePath(object)==image->at("applied").get_ref<const std::string&>();
    const bool copyGeometry=geometry!=copy.end() && shape(object)==geometry->at("applied");
    if (!copyImage && !copyGeometry) return;
    auto& layer=root[metadataKey];
    if (layer.is_null()) layer={{"images",Json::object()},{"geometry",Json::object()}};
    const auto id=std::to_string(object.id);
    if (copyImage) layer.at("images")[id]=*image;
    if (copyGeometry) layer.at("geometry")[id]=*geometry;
}
inline std::set<ObjectId> missingObjects(std::string_view encoded) {
    std::set<ObjectId> result;
    if (encoded.find(metadataKey)==std::string_view::npos) return result;
    const auto root=Json::parse(encoded);
    const auto layer=root.find(metadataKey);
    if (layer!=root.end()) for (const auto& [id,entry]:layer->at("images").items())
        if (entry.value("missing",false)) result.insert(stateUnsigned(Json(id)));
    return result;
}

inline bool usesImage(const SavedObject& object,const Json& entry,std::string_view asset,std::string_view key) {
    return object.basic.image && entry.at("assetId").get_ref<const std::string&>()==asset &&
        entry.at("key").get_ref<const std::string&>()==key && !entry.value("missing",false) &&
        imagePath(object)==entry.at("applied").get_ref<const std::string&>();
}
using ImageKeys=std::set<std::string,std::less<>>;
using ImageUsers=std::map<std::string,std::set<ObjectId>>;

inline ImageUsers imageUsers(const ProbeState& state,std::string_view asset,const ImageKeys& keys) {
    ImageUsers users;
    if (state.libraryMetadata.find(metadataKey)==std::string::npos) return users;
    const auto info=metadata(state);
    for (const auto& object:state.objects) {
        const auto* entry=selection(info,object.id);
        if (!entry) continue;
        const auto& key=entry->at("key").get_ref<const std::string&>();
        if (keys.contains(key) && usesImage(object,*entry,asset,key)) users[key].insert(object.id);
    }
    return users;
}
inline bool referencesImages(const Json& info,const ImageKeys& keys) {
    const auto layer=info.find(metadataKey);
    if (layer==info.end()) return false;
    const auto visualKeys=layer->find("visualKeys");
    return (visualKeys!=layer->end() && std::ranges::any_of(keys,[&](const auto& key) { return visualKeys->contains(key); })) ||
        std::ranges::any_of(layer->at("images"),[&](const auto& value) {
            return keys.contains(value.at("key").template get_ref<const std::string&>());
        });
}
inline bool deleteImages(ProbeState& state,std::string_view asset,const ImageKeys& removed) {
    auto info=metadata(state);
    const auto layer=info.find(metadataKey);
    if (layer==info.end()) return false;
    bool changed=false;
    std::set<std::wstring> retiredVisuals;
    auto& images=layer->at("images");
    if (const auto keys=layer->find("visualKeys");keys!=layer->end()) {
        for (const auto& key:removed) {
            const auto entry=keys->find(key);
            if (entry==keys->end()) continue;
            retiredVisuals.insert(profile_detail::path(entry->get_ref<const std::string&>()).wstring());
            keys->erase(entry);
            changed=true;
        }
        for (const auto& remaining:*keys)
            retiredVisuals.erase(profile_detail::path(remaining.get_ref<const std::string&>()).wstring());
        if (keys->empty()) layer->erase(keys);
    }
    for (auto& object:state.objects) {
        const auto entry=images.find(std::to_string(object.id));
        if (entry!=images.end()) {
            const auto& key=entry->at("key").get_ref<const std::string&>();
            if (removed.contains(key) && usesImage(object,*entry,asset,key)) {
                object.basic.image->path.clear();
                (*entry)["applied"]="";(*entry)["missing"]=true;
                changed=true;
            }
        }
        if (!retiredVisuals.empty() && object.basic.image && !object.basic.image->path.empty())
            retiredVisuals.erase(imageVisualIdentity(object.basic.image->path));
    }
    for (const auto& visual:retiredVisuals) state.imageVisuals.erase(visual);
    if (changed) state.libraryMetadata=info.dump();
    return changed;
}
inline bool deleteImage(ProbeState& state,std::string_view asset,std::string_view key) {
    return deleteImages(state,asset,{std::string(key)});
}

inline bool hasLayer(const ProbeState& state) {
    return state.libraryMetadata.find(metadataKey)!=std::string::npos ||
        state.libraryMetadata.find("\"galleryCustom\"")!=std::string::npos;
}
inline ProbeState authoring(const ProbeState& scene) {
    auto result=scene;
    if (!hasLayer(scene)) return result;
    migrateLegacy(result);
    auto root=metadata(result);
    const auto layer=root.find(metadataKey);
    if (layer==root.end()) return result;
    const auto& geometry=layer->at("geometry");
    std::set<ObjectId> restoredGeometry;
    for (auto& object:result.objects) {
        if (const auto* choice=selection(root,object.id);choice && object.basic.image &&
            imagePath(object)==choice->at("applied").get_ref<const std::string&>())
            restoreImageUnderlay(object,*choice);
        if (const auto found=geometry.find(std::to_string(object.id));found!=geometry.end() && shape(object)==found->at("applied")) {
            restoreGeometry(object,*found,GeometryLayer::Base);
            restoredGeometry.insert(object.id);
        }
    }
    restoreLinkedItemGeometry(result,restoredGeometry);
    // Per-image presentation adjustments belonging only to a private image are
    // not a resource of the authoring scene.
    std::set<std::wstring> authoredImages;
    for (const auto& object:result.objects) {
        if (object.basic.image) authoredImages.insert(imageVisualIdentity(object.basic.image->path));
        if (object.custom.indicatorBar) authoredImages.insert(imageVisualIdentity(object.custom.indicatorBar->emptyImagePath));
    }
    for (const auto& definition:result.particleDefinitions) authoredImages.insert(imageVisualIdentity(definition.config.imagePath));
    for (const auto& original:scene.objects) {
        if (!original.basic.image || original.basic.image->path.empty()) continue;
        const auto key=imageVisualIdentity(original.basic.image->path);
        if (!authoredImages.contains(key)) result.imageVisuals.erase(key);
    }
    if (const auto keys=layer->find("visualKeys");keys!=layer->end()) for (const auto& value:*keys) {
        const auto key=profile_detail::path(value.get_ref<const std::string&>()).wstring();
        if (!authoredImages.contains(key)) result.imageVisuals.erase(key);
    }
    root.erase(layer);result.libraryMetadata=root.dump();
    return result;
}

inline bool exportsScene(std::string_view action) {
    return action=="studio.saveCurrent" || action=="asset.saveSelection" || action=="asset.saveSceneRevision" ||
        action=="asset.saveRevision" || action=="asset.saveLayout" || action=="preset.save" ||
        action=="preset.update" || action=="preset.exportBundle" || action=="asset.refreshResources";
}

inline void restoreAfterAuthoringSave(ProbeState& result,const ProbeState& effective,const ProbeState& authored,
    const std::map<ObjectId,ImageNineSliceBorderMode>& borderModes={}) {
    if (!hasLayer(effective) || result.sceneId!=effective.sceneId) return;
    auto root=metadata(result);
    auto previous=metadata(effective);
    if (!previous.contains(metadataKey)) {
        auto migrated=effective;
        if (migrateLegacy(migrated)) previous=metadata(migrated);
    }
    if (!previous.contains(metadataKey)) return;
    auto layer=previous.at(metadataKey);
    const auto index=[](const ProbeState& scene) {
        std::map<ObjectId,const SavedObject*> values;
        for (const auto& object:scene.objects) values.emplace(object.id,&object);
        return values;
    };
    const auto live=index(effective),base=index(authored);
    std::set<ObjectId> restoredGeometry;
    for (auto& object:result.objects) {
        const auto before=live.find(object.id),lower=base.find(object.id);
        if (before==live.end() || lower==base.end()) continue;
        const auto id=std::to_string(object.id);
        auto& images=layer.at("images");
        if (const auto entry=images.find(id);entry!=images.end() && before->second->basic.image &&
            imagePath(*before->second)==entry->at("applied").get_ref<const std::string&>()) {
            auto image=*before->second->basic.image;
            if (const auto mode=borderModes.find(object.id);mode!=borderModes.end()) {
                image.nineSlice.borderMode=mode->second;
                (*entry)["appliedNineSlice"]=resource_data::nineSlice(image.nineSlice);
            }
            setImageUnderlay(*entry,object);
            restoreImageOverlay(object,image,*entry);
        }
        auto& geometry=layer.at("geometry");
        if (const auto entry=geometry.find(id);entry!=geometry.end() && shape(*before->second)==entry->at("applied")) {
            (*entry)["base"]=shape(object);
            restoreGeometry(object,*entry,GeometryLayer::Applied);
            restoredGeometry.insert(object.id);
        }
    }
    restoreLinkedItemGeometry(result,restoredGeometry);
    for (const auto& [key,visual]:effective.imageVisuals) result.imageVisuals.try_emplace(key,visual);
    root[metadataKey]=std::move(layer);result.libraryMetadata=root.dump();
}
}
