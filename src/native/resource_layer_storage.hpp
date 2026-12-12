#pragma once

#include "audio_assets.hpp"
#include "gallery_scene.hpp"
#include "image_assets.hpp"
#include "profile_transaction.hpp"
#include "resource_data_codec.hpp"
#include "resource_layer_selections.hpp"
#include "native/domains/assets/asset_resource_paths.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/rendering/image_visual_transform.hpp"
#include <fstream>
#include <set>
#include <stop_token>

namespace hud::resource_layers {
using Json=nlohmann::json;
using Path=std::filesystem::path;
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
inline constexpr bool studioHost=true;
#else
inline constexpr bool studioHost=false;
#endif

inline void require(bool value) { if (!value) throw E_INVALIDARG; }
inline bool segment(std::string_view value) {
    return !value.empty() && value.size()<=128 && value!="." && value!=".." &&
        std::all_of(value.begin(),value.end(),[](unsigned char c) {
            return (c>='a'&&c<='z') || (c>='A'&&c<='Z') || (c>='0'&&c<='9') || c=='-' || c=='_';
        });
}
inline bool hash(std::string_view value) {
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](char c) {
        return (c>='a'&&c<='f') || (c>='0'&&c<='9');
    });
}
inline bool revision(std::string_view value) {
    return value.starts_with("r1.dev.") && value.size()>7 && value.size()<32 &&
        std::all_of(value.begin()+7,value.end(),[](char c){return c>='0'&&c<='9';});
}
inline bool sourceExtension(std::string_view value) {
    return value.size()>1 && value.size()<=16 && value.front()=='.' &&
        std::all_of(value.begin()+1,value.end(),[](char c){return (c>='a'&&c<='z') || (c>='0'&&c<='9');});
}
inline std::string text(const Path& value) { return profile_detail::utf8(value.generic_wstring()); }
inline Path child(const Path& root,const std::string& relative) {
    const auto parsed=profile_detail::path(relative);
    require(!parsed.empty() && !parsed.is_absolute() && parsed.native().find(L'\0')==parsed.native().npos);
    const auto result=profile_detail::normalized(root/parsed);
    profile_detail::ordinaryPath(profile_detail::normalized(root),result);
    return result;
}
inline Json read(const Path& path,const Json& fallback=Json::object()) {
    const auto actual=profileReadPath(path);
    if (!std::filesystem::exists(profile_detail::ioPath(actual))) return fallback;
    require(std::filesystem::is_regular_file(profile_detail::ioPath(actual)) &&
        std::filesystem::file_size(profile_detail::ioPath(actual))<=16u*1024u*1024u);
    std::ifstream input(profile_detail::ioPath(actual),std::ios::binary);
    require(bool(input));Json result;input>>result;return result;
}
inline void write(const Path& target,const Json& value) {
    const auto before=read(target,Json());
    if (before==value) return;
    require(activeProfileTransaction()!=nullptr);
    const auto destination=profileWritePath(target,false);
    std::filesystem::create_directories(profile_detail::ioPath(destination.parent_path()));
    const auto bytes=value.dump(2);
    require(bytes.size()<=16u*1024u*1024u);
    std::ofstream output(profile_detail::ioPath(destination),std::ios::binary|std::ios::trunc);
    output.write(bytes.data(),static_cast<std::streamsize>(bytes.size()));output.flush();
    if (!output) throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
}
inline void copy(const Path& source,const Path& target,const std::string& expected,std::stop_token stop={}) {
    require(hash(expected));
    const auto from=profileReadPath(source);
    const auto held=leaseAudioAsset(from); // Raw-image bytes use the same ordinary-file lease.
    require(audioFileHash(from,stop)==expected);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(target)))) {
        require(audioFileHash(profileReadPath(target),stop)==expected);return;
    }
    const auto destination=profileWritePath(target,true);
    std::filesystem::create_directories(profile_detail::ioPath(destination.parent_path()));
    const auto temporary=Path(destination.wstring()+L".pending-"+profile_detail::path(profile_detail::token()).wstring());
    struct Cleanup {Path path;~Cleanup(){if(!path.empty())DeleteFileW(profile_detail::ioPath(path).c_str());}} cleanup{temporary};
    if (stop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
    if (!CopyFileW(profile_detail::ioPath(from).c_str(),profile_detail::ioPath(temporary).c_str(),TRUE)) throw HRESULT_FROM_WIN32(GetLastError());
    require(audioFileHash(temporary,stop)==expected);
    if (!MoveFileExW(profile_detail::ioPath(temporary).c_str(),profile_detail::ioPath(destination).c_str(),MOVEFILE_WRITE_THROUGH)) {
        const auto code=GetLastError();
        if (code!=ERROR_ALREADY_EXISTS && code!=ERROR_FILE_EXISTS) throw HRESULT_FROM_WIN32(code);
        require(audioFileHash(destination,stop)==expected);
    } else cleanup.path.clear();
}

// Preparation captures bytes before converting them, but never publishes a
// custom/default layer. The immutable capture also survives a later Save or Undo.
inline Json captureImageOriginal(const Path& profileRoot,const Path& supplied,std::stop_token stop={}) {
    const auto root=profile_detail::normalized(profileRoot),source=profile_detail::normalized(supplied);
    require(supplied.is_absolute());
    auto extension=source.extension().wstring();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
    if (extension.empty()) extension=L".bin";
    const bool managed=extension==L".whasset";
    require(sourceExtension(profile_detail::utf8(extension)));
    require(std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(source))) &&
        std::filesystem::file_size(profile_detail::ioPath(profileReadPath(source)))<=256ull*1024*1024);
    if (managed) {
        const auto originalName=imageAssetOriginalName(profileReadPath(source));
        auto originalExtension=Path(originalName).extension().wstring();
        std::transform(originalExtension.begin(),originalExtension.end(),originalExtension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        if (originalExtension.empty()) originalExtension=L".bin";
        const auto key=profile_detail::utf8(source.stem().wstring());require(hash(key));
        if (sourceExtension(profile_detail::utf8(originalExtension))) {
            const auto stashed=child(root,"asset-resources/.imports/images/"+key+profile_detail::utf8(originalExtension));
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(stashed))) && audioFileHash(profileReadPath(stashed),stop)==key) {
                auto result=captureImageOriginal(root,stashed,stop);result["originalName"]=profile_detail::utf8(originalName);
                result["managedFile"]=profile_detail::utf8(source.filename().wstring());return result;
            }
        }
    }
    if (managed) if (const auto original=readImageAssetSource(profileReadPath(source),stop)) {
        auto sourceExtension=Path(original->originalName).extension().wstring();
        std::transform(sourceExtension.begin(),sourceExtension.end(),sourceExtension.begin(),[](wchar_t c){return static_cast<wchar_t>(towlower(c));});
        if (sourceExtension.empty()) sourceExtension=L".bin";
        const auto scratch=child(root,"asset-resources/.imports/unpacked/"+profile_detail::token()+profile_detail::utf8(sourceExtension));
        std::filesystem::create_directories(profile_detail::ioPath(scratch.parent_path()));
        struct Cleanup {Path path;~Cleanup(){DeleteFileW(profile_detail::ioPath(path).c_str());}} cleanup{scratch};
        {
            std::ofstream output(profile_detail::ioPath(scratch),std::ios::binary|std::ios::trunc);
            output.write(reinterpret_cast<const char*>(original->bytes.data()),static_cast<std::streamsize>(original->bytes.size()));output.flush();
            if (!output) throw HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }
        auto result=captureImageOriginal(root,scratch,stop);result["originalName"]=profile_detail::utf8(original->originalName);
        result["managedFile"]=profile_detail::utf8(source.filename().wstring());return result;
    }
    const auto contentHash=audioFileHash(profileReadPath(source),stop);
    const auto relative=std::string("asset-resources/.imports/")+(managed?"managed/":"images/")+
        (managed?profile_detail::utf8(source.filename().wstring()):contentHash+profile_detail::utf8(extension));
    copy(source,child(root,relative),contentHash,stop);
    Json result={{"kind","image"},{"sha256",contentHash},{"extension",profile_detail::utf8(extension)},
        {"originalName",profile_detail::utf8(managed?imageAssetOriginalName(profileReadPath(source)):source.filename().wstring())},
        {"capturedPath",relative}};
    if (managed) {result["sourceUnavailable"]=true;result["managedFile"]=profile_detail::utf8(source.filename().wstring());}
    return result;
}
inline Path capturedImagePath(const Path& root,const Json& source) {
    require(source.is_object() && source.value("kind",std::string{})=="image" && hash(source.at("sha256").get<std::string>()));
    const auto extension=source.at("extension").get<std::string>();
    require(sourceExtension(extension) && (extension!=".whasset" || source.value("sourceUnavailable",false)));
    const auto name=profile_detail::path(source.at("originalName").get<std::string>());
    require(!name.empty() && name==name.filename() && name.native().size()<=255);
    const auto result=child(root,source.at("capturedPath").get<std::string>());
    const auto imports=profile_detail::normalized(root/L"asset-resources/.imports");
    require(profile_detail::within(imports,result));
    return result;
}
inline Path preparationImagePath(const Path& root,const Json& source) {
    const auto captured=capturedImagePath(root,source);
    if (!source.value("sourceUnavailable",false)) return profileReadPath(captured);
    const auto file=profile_detail::path(source.at("managedFile").get<std::string>());
    require(file==file.filename() && file.extension()==L".whasset" && hash(profile_detail::utf8(file.stem().wstring())));
    const auto managed=child(root,"images/"+text(file));
    copy(captured,managed,source.at("sha256").get<std::string>());
    return profileReadPath(managed);
}
inline bool imageField(const UserEditBindingPlan& plan,const Json& command,std::set<ObjectId>& targets) {
    const auto append=[&](const Json& target) {
        const auto key=std::pair(target.at("instanceId").get<std::string>(),target.at("controlId").get<std::string>());
        const auto found=plan.controls.find(key);
        if (found==plan.controls.end() || found->second.field!="image.path") return false;
        targets.insert(found->second.objectId);return true;
    };
    if (command.contains("targets")) {
        require(command.at("targets").is_array());
        for (const auto& target:command.at("targets")) if (!append(target)) return false;
    } else if (!append(command)) return false;
    return !targets.empty();
}
inline Json deferredImageSource(const Path& managed,const std::wstring& originalName={}) {
    const auto file=managed.filename();
    require(file.extension()==L".whasset" && hash(profile_detail::utf8(file.stem().wstring())));
    return {{"kind","image"},{"deferred",true},{"managedFile",text(file)},
        {"originalName",profile_detail::utf8(originalName.empty()?file.wstring():originalName)}};
}
inline void recordProjectImageSource(Json& source,const Path& project,const Path& original) {
    const auto resources=profile_detail::normalized(project/L"@AssetResources");
    const auto selected=profile_detail::normalized(original);
    if (!profile_detail::within(resources,selected)) return;
    profile_detail::ordinaryPath(resources,selected);
    auto part=selected.begin();
    for (auto rootPart=resources.begin();rootPart!=resources.end();++rootPart) ++part;
    Path relative;for (;part!=selected.end();++part) relative/=*part;
    source["assetResourceSource"]=text(relative);
}
inline bool recordImageSelection(Json& metadata,const std::set<ObjectId>& targets,const Json& command,bool studio) {
    require(metadata.is_object() && metadata.contains("instances") && metadata.at("instances").is_array());
    const auto path=command.at("value").get<std::string>();
    require(path.empty() || command.contains("sourceImage"));
    bool priorGallerySelection=false;
    if (const auto gallery=metadata.find(personalGalleryMetadataKey);gallery!=metadata.end()) {
        auto& images=gallery->at("images");
        for (const auto id:targets) priorGallerySelection=(images.erase(std::to_string(id))!=0) || priorGallerySelection;
    }
    auto selection=metadata.value(selectionKey,Json{{"version",1},{"instances",Json::object()}});
    require(selection.is_object() && selection.value("version",0)==1 && selection.at("instances").is_object());
    auto pending=targets;
    for (const auto& instance:metadata.at("instances")) {
        const auto instanceId=instance.at("id").get<std::string>(),assetId=instance.at("assetId").get<std::string>();
        require(segment(instanceId) && segment(assetId));
        for (const auto& mapping:instance.at("elements").items()) {
            if (!pending.erase(mapping.value().get<ObjectId>())) continue;
            auto& owner=selection["instances"][instanceId];
            if (owner.is_null()) owner={{"assetId",assetId},{"devRevision",instance.at("devRevision")},
                {"hash",instance.at("hash")},{"objects",Json::object()}};
            require(owner.at("assetId")==assetId);
            Json value={{"layer",studio?"default-draft":"custom"},{"state",path.empty()?"cleared":"selected"}};
            if (!path.empty()) value["sourceImage"]=command.at("sourceImage");
            owner["objects"][mapping.key()]["image"]=std::move(value);
            if (selection.contains("authoredObjects")) selection["authoredObjects"].erase(std::to_string(mapping.value().get<ObjectId>()));
        }
    }
    // Runtime IDs retain explicit source choices until Save allocates stable IDs.
    if (studio && !pending.empty()) {
        const auto workspace=metadata.value("assetScriptWorkspace",Json::object());
        const auto assetId=workspace.value("assetId",std::string{});
        const auto saveAuthored=[&](ObjectId id,const std::string& owner) {
            Json value={{"layer","default-draft"},{"state",path.empty()?"cleared":"selected"}};
            if (!path.empty()) value["sourceImage"]=command.at("sourceImage");
            selection["authoredObjects"][std::to_string(id)]={{"assetId",owner},{"image",std::move(value)}};
        };
        if (!assetId.empty()) for (const auto& script:workspace.value("scripts",Json::array()))
            for (const auto& object:script.value("objectIds",Json::array()))
                if (pending.erase(object.get<ObjectId>())) saveAuthored(object.get<ObjectId>(),assetId);
        // Edit-mode prefab objects are tracked by runtime ID until they become
        // stable asset objects. Keep their explicit gallery source too.
        const auto editMode=metadata.value("editMode",Json::object());
        const auto origins=editMode.value("objects",Json::object());
        for (const auto id:pending) {
            const auto origin=origins.find(std::to_string(id));
            if (origin==origins.end()) continue;
            const auto& owner=origin->at("assetId").get_ref<const std::string&>();
            require(segment(owner)); saveAuthored(id,owner);
        }
    }
    require(studio || pending.empty()); // USER ownership is never guessed.
    if (metadata.value(selectionKey,Json())==selection) return priorGallerySelection;
    metadata[selectionKey]=std::move(selection);return true;
}
inline bool clearImageSelections(Json& metadata,const std::set<ObjectId>& targets) {
    if (targets.empty()) return false;
    bool changed=false;
    if (const auto gallery=metadata.find(personalGalleryMetadataKey);gallery!=metadata.end()) {
        auto& images=gallery->at("images");
        for (const auto id:targets) changed=(images.erase(std::to_string(id))!=0) || changed;
    }
    return clearResourceImageSelections(metadata,targets) || changed;
}
inline Json difference(const Json& current,const Json& baseline) {
    if (current==baseline) return Json::object();
    if (!current.is_object() || !baseline.is_object()) return current;
    auto result=Json::object();
    for (const auto& entry:current.items()) {
        if (!baseline.contains(entry.key())) result[entry.key()]=entry.value();
        else if (entry.value()!=baseline.at(entry.key())) {
            if (entry.value().is_object() && baseline.at(entry.key()).is_object()) {
                auto part=difference(entry.value(),baseline.at(entry.key()));if (!part.empty()) result[entry.key()]=std::move(part);
            } else result[entry.key()]=entry.value();
        }
    }
    return result;
}
inline Json fullObjectData(const SavedObject& object) {
    return {{"image",object.basic.image?resource_data::fullImageSettings(*object.basic.image):Json(nullptr)}};
}
inline Json fullBaselineData(const Json& object) {
    auto value=resource_data::scriptObject(object);
    if (value.at("image").is_object()) {
        SavedImage image;resource_data::applyImageSettings(image,value.at("image"));
        value["image"]=resource_data::fullImageSettings(image);
    }
    return value;
}
inline std::optional<SavedImage> resetBaselineImage(const Json& saved,const Json& settings) {
    const auto& basic=saved.at("components").at("basic");
    if (!basic.contains("image")) return {};
    const auto path=basic.at("image").at("path").get<std::string>();
    if (path.empty()) return {};
    SavedImage image;
    resource_data::applyImageSettings(image,settings);
    image.path=profile_detail::path(path).wstring();
    return image;
}
inline void recordRefreshedImageReset(Json& metadata,const SavedObject& object,const SavedImage& exactImage,
    const ObjectEditorRefreshedImageDefault& refreshed) {
    auto baseline=object;
    baseline.basic.image=exactImage;
    gallery_scene::record(metadata,std::vector<SavedObject>{object},{object.id},
        Json{{"galleryAssetId",refreshed.assetId},{"galleryKey",refreshed.galleryKey}},
        [&](ObjectId){return &baseline;});
}
inline ProbeState resetImageOverride(const ProbeState& current,const UserEditBindingPlan& plan,const Json& command) {
    std::set<ObjectId> targets;require(imageField(plan,command,targets));
    auto candidate=current;auto metadata=Json::parse(current.libraryMetadata);auto pending=targets;
    const auto snapshot=plan.installedDevelopmentHeads.empty()?SceneSnapshot::Ref{}:SceneSnapshot::fromState(current);
    if (const auto gallery=metadata.find(personalGalleryMetadataKey);gallery!=metadata.end())
        for (const auto id:targets) gallery->at("images").erase(std::to_string(id));
    std::map<std::wstring,ImageVisualTransform> resetVisuals;
    for (auto& instance:metadata.at("instances")) {
        std::map<std::string,Json> baseline;
        for (const auto& object:instance.at("baseline").at("objects")) baseline.emplace(std::to_string(object.at("id").get<ObjectId>()),object);
        for (const auto& mapping:instance.at("elements").items()) {
            const auto id=mapping.value().get<ObjectId>();if (!pending.erase(id)) continue;
            const auto active=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& object){return object.id==id;});
            require(active!=candidate.objects.end() && baseline.contains(mapping.key()));
            const auto& saved=baseline.at(mapping.key());
            const auto settings=fullBaselineData(saved).at("image");
            const auto exact=resetBaselineImage(saved,settings);
            if (!exact) active->basic.image.reset();
            else {
                if (!active->basic.image) active->basic.image=SavedImage{{},active->transform.width,active->transform.height,{}};
                resource_data::applyImageSettings(*active->basic.image,settings);
                active->basic.image->path=exact->path;
                if (snapshot) if (const auto refreshed=objectEditorRefreshedImageDefault(
                    plan,*snapshot,instance.at("id").get_ref<const std::string&>(),id,*exact)) {
                    active->basic.image->path=refreshed->path;
                    active->basic.image->nineSlice=refreshed->nineSlice;
                    recordRefreshedImageReset(metadata,*active,*exact,*refreshed);
                }
                const auto key=imageVisualIdentity(active->basic.image->path);
                auto visual=ImageVisualTransform{};
                const auto values=instance.at("baseline").value("imageVisuals",Json::object());
                const auto baselineKey=profile_detail::utf8(imageVisualIdentity(exact->path));
                if (values.contains(baselineKey)) visual=resource_data::readVisual(values.at(baselineKey));
                const auto [entry,inserted]=resetVisuals.emplace(key,visual);require(inserted || entry->second==visual);
            }
            if (metadata.contains(selectionKey)) {
                auto& owners=metadata[selectionKey]["instances"];const auto instanceId=instance.at("id").get<std::string>();
                if (owners.contains(instanceId)) {
                    auto& objects=owners[instanceId]["objects"];
                    if (objects.contains(mapping.key())) {objects[mapping.key()].erase("image");if (objects[mapping.key()].empty()) objects.erase(mapping.key());}
                    if (objects.empty()) owners.erase(instanceId);
                }
            }
        }
    }
    require(pending.empty());
    for (const auto& [key,visual]:resetVisuals) {
        if (visual.isDefault()) candidate.imageVisuals.erase(key);else candidate.imageVisuals[key]=visual;
    }
    for (auto& instance:metadata.at("instances")) for (const auto& [_,binding]:plan.controls) {
        if (binding.instanceId!=instance.at("id").get<std::string>() || !binding.field.starts_with("image.")) continue;
        bool clear=targets.contains(binding.objectId);
        if (!clear && (binding.field=="image.offsetX" || binding.field=="image.offsetY" || binding.field=="image.scale")) {
            const auto object=std::find_if(candidate.objects.begin(),candidate.objects.end(),[&](const auto& value){return value.id==binding.objectId;});
            clear=object!=candidate.objects.end() && object->basic.image && resetVisuals.contains(imageVisualIdentity(object->basic.image->path));
        }
        if (clear) {
            if (instance.contains("userOverrides")) instance["userOverrides"].erase(binding.controlId);
            if (instance.contains("controlOverrides") && instance["controlOverrides"].contains(binding.controlId)) {
                auto& value=instance["controlOverrides"][binding.controlId];value.erase("defaultValue");
                if (value.empty()) instance["controlOverrides"].erase(binding.controlId);
            }
        }
    }
    if (metadata.contains(selectionKey) && metadata.at(selectionKey).at("instances").empty() &&
        !metadata.at(selectionKey).contains("authoredObjects")) metadata.erase(selectionKey);
    candidate.libraryMetadata=metadata.dump();return candidate;
}
inline bool canResetImageOverride(const SceneSnapshot& snapshot,const UserEditBindingPlan& plan,const Json& command) {
    try {
        std::set<ObjectId> pending;if (!imageField(plan,command,pending)) return false;
        bool changed=false;const auto& root=snapshot.metadataRoot();
        snapshot.forEachInstance([&](const Json& instance) {
            for (const auto& mapping:instance.at("elements").items()) {
                const auto id=mapping.value().get<ObjectId>();if (!pending.erase(id)) continue;
                const auto* active=snapshot.object(id);if (!active) throw E_INVALIDARG;
                const auto& rows=instance.at("baseline").at("objects");
                const auto old=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.at("id").template get<ObjectId>()==static_cast<ObjectId>(std::stoull(mapping.key()));});
                if (old==rows.end()) throw E_INVALIDARG;
                auto base=fullBaselineData(*old);
                const auto& basic=old->at("components").at("basic");
                const auto originalPath=basic.contains("image")?basic.at("image").at("path").get<std::string>():std::string{};
                auto path=originalPath;
                const auto exact=resetBaselineImage(*old,base.at("image"));
                const auto refreshed=exact?objectEditorRefreshedImageDefault(
                    plan,snapshot,instance.at("id").get_ref<const std::string&>(),id,*exact):std::nullopt;
                const auto* selection=gallery_scene::selection(root,id);
                if (refreshed) {
                    auto image=*exact;
                    image.nineSlice=refreshed->nineSlice;
                    base["image"]=resource_data::fullImageSettings(image);
                    path=profile_detail::utf8(refreshed->path);
                    changed=changed || !selection || selection->at("key")!=refreshed->galleryKey ||
                        selection->at("base")!=originalPath || selection->at("applied")!=path;
                } else changed=changed || selection;
                changed=changed || fullObjectData(*active)!=base;
                changed=changed || (active->basic.image?profile_detail::utf8(active->basic.image->path):std::string{})!=path;
                if (active->basic.image && !active->basic.image->path.empty()) {
                    const auto current=imageVisualFor(snapshot.imageVisuals(),active->basic.image->path);
                    const auto values=instance.at("baseline").value("imageVisuals",Json::object());
                    const auto key=refreshed?profile_detail::utf8(imageVisualIdentity(exact->path)):
                        profile_detail::utf8(imageVisualIdentity(active->basic.image->path));
                    const auto baseline=values.contains(key)?resource_data::readVisual(values.at(key)):ImageVisualTransform{};
                    changed=changed || current!=baseline;
                }
                if (root.contains(selectionKey)) {
                    const auto& owners=root.at(selectionKey).at("instances");const auto iid=instance.at("id").get<std::string>();
                    if (owners.contains(iid) && owners.at(iid).at("objects").contains(mapping.key()) &&
                        owners.at(iid).at("objects").at(mapping.key()).contains("image")) changed=true;
                }
            }
        });
        return pending.empty() && changed;
    } catch (...) {return false;}
}
inline std::string resourceId(const Json& index,const std::string& stableId) {
    if (!index.is_object() || !index.contains("bindings")) return {};
    for (const auto& binding:index.at("bindings"))
        if (binding.value("field",std::string{})=="image" && binding.contains("objectId") &&
            std::to_string(binding.at("objectId").get<ObjectId>())==stableId)
            return binding.at("resource").get<std::string>();
    return {};
}
inline std::string sourceFileName(const Json& source) {
    auto name=profile_detail::path(source.at("originalName").get<std::string>()).filename().wstring();
    for (auto& c:name) if (c<L' ' || c==L'<' || c==L'>' || c==L':' || c==L'"' || c==L'/' || c==L'\\' || c==L'|' || c==L'?' || c==L'*') c=L'_';
    while (!name.empty() && (name.back()==L'.' || name.back()==L' ')) name.pop_back();
    if (name.empty()) name=L"image";
    auto stem=Path(name).stem().wstring();if (stem.size()>80) stem.resize(80);
    if (!stem.empty() && stem.back()>=0xd800 && stem.back()<=0xdbff) stem.pop_back();
    return source.at("sha256").get<std::string>().substr(0,16)+"-"+profile_detail::utf8(stem)+source.at("extension").get<std::string>();
}

inline void materializeProfileDefaults(const Path& profileRoot,const ProbeState& state) {
    if (state.libraryMetadata.empty()) return;
    require(activeProfileTransaction()!=nullptr);
    const auto root=profile_detail::normalized(profileRoot);
    const auto metadata=Json::parse(state.libraryMetadata);
    if (!metadata.contains("instances") || !metadata.at("instances").is_array()) return;
    // Reuse only snapshots verified at their committed paths. A deferred or
    // rolled-back scene transaction cannot validate an earlier on-disk layer.
    static std::mutex cacheMutex;static std::set<std::wstring> verified;
    std::lock_guard lock(cacheMutex);
    std::set<std::wstring> processed;
    for (const auto& instance:metadata.at("instances")) {
        const auto assetId=instance.at("assetId").get<std::string>(),dev=instance.at("devRevision").get<std::string>(),pin=instance.at("hash").get<std::string>();
        require(segment(assetId) && revision(dev) && hash(pin));
        const auto directory=child(root,"asset-resources/"+assetId+"/default/"+dev+"-"+pin);
        const auto cacheKey=directory.wstring();
        const auto indexPath=directory/L"resources.json",dataPath=directory/L"data.json";
        const auto stagedIndex=profileReadPath(indexPath),stagedData=profileReadPath(dataPath);
        const bool indexExists=std::filesystem::is_regular_file(profile_detail::ioPath(stagedIndex));
        const bool dataExists=std::filesystem::is_regular_file(profile_detail::ioPath(stagedData));
        const bool committed=stagedIndex==indexPath && stagedData==dataPath;
        if (verified.contains(cacheKey) && committed && indexExists && dataExists) continue;
        require(instance.contains("packagePath"));
        const auto package=profile_detail::normalized(profile_detail::path(instance.at("packagePath").get<std::string>()));
        profile_detail::ordinaryPath(root,package);
        if (!processed.insert(cacheKey).second) continue;
        const auto manifest=read(package/L"manifest.json");
        require(manifest.is_object() && manifest.at("assetId")==assetId && manifest.at("devRevision")==dev && manifest.at("hash")==pin);
        require(manifest.at("scene")=="scene.bin" && manifest.at("resources").is_array());
        // Instance baselines can contain a selected layout, deleted definitions,
        // and locally added objects. The verified installed package's portable
        // scene gives all instances of this revision the same default layer.
        const auto packageScene=loadProbeState(profileReadPath(child(package,"scene.bin")));
        if (FAILED(packageScene.code)) throw packageScene.code;
        require(packageScene.found);
        const auto& defaults=packageScene.state;
        std::map<std::string,const Json*,std::less<>> descriptors;
        std::set<std::wstring> runtimeFiles;
        for (const auto& descriptor:manifest.at("resources")) {
            const auto relative=descriptor.at("path").get<std::string>();
            const auto source=child(package,relative);
            require(audioFileHash(profileReadPath(source))==descriptor.at("sha256").get<std::string>());
            if (descriptor.contains("runtimeFile")) {
                const auto file=profile_detail::path(descriptor.at("runtimeFile").get<std::string>());
                require(file==file.filename() && runtimeFiles.insert(file.wstring()).second);
                require(descriptors.emplace(relative,&descriptor).second);
            }
        }
        Json index={{"format","WallpaperHUD.AssetResourceSources"},{"version",1},{"assetId",assetId},
            {"devRevision",dev},{"hash",pin},{"resources",Json::array()},{"bindings",Json::array()},{"audioPlaylists",Json::array()}};
        Json data={{"format","WallpaperHUD.AssetResourceData"},{"version",1},{"assetId",assetId},
            {"objects",Json::object()},{"imageVisuals",Json::object()},{"audioPlaylists",Json::object()},{"particleImages",Json::object()}};
        // Publish a new immutable snapshot as one journal entry. Existing
        // directories still use the per-file validation and recovery path.
        if (!std::filesystem::exists(profile_detail::ioPath(profileReadPath(directory))))
            profileWriteDirectory(directory,true);
        std::map<std::wstring,std::string> logicalIds;
        const auto media=[&](const std::wstring& path,const std::string& kind) {
            const auto descriptor=descriptors.find(text(Path(path)));require(descriptor!=descriptors.end());
            const auto& resource=*descriptor->second;
            require(resource.value("kind",std::string("image"))==kind);
            const auto file=profile_detail::path(resource.at("runtimeFile").get<std::string>()).wstring();
            if (const auto found=logicalIds.find(file);found!=logicalIds.end()) return found->second;
            const auto source=child(package,resource.at("path").get<std::string>());
            const auto logical=kind+"-"+profile_detail::utf8(Path(file).stem().wstring());require(segment(logical));
            Json entry;
            if (kind=="image") {
                entry=captureImageOriginal(root,source);
                const auto relative="images/"+logical+entry.at("extension").get<std::string>();
                copy(capturedImagePath(root,entry),child(directory,relative),entry.at("sha256").get<std::string>());
                entry.erase("capturedPath");entry["id"]=logical;entry["source"]=relative;
                entry["managedFile"]=profile_detail::utf8(file);
            } else {
                const auto relative="audio/"+logical+profile_detail::utf8(Path(file).extension().wstring());
                copy(source,child(directory,relative),resource.at("sha256").get<std::string>());
                entry={{"id",logical},{"kind","audio"},{"source",relative},{"sha256",resource.at("sha256")},
                    {"originalName",profile_detail::utf8(file)},{"managedFile",profile_detail::utf8(file)}};
            }
            index["resources"].push_back(std::move(entry));logicalIds.emplace(file,logical);return logical;
        };
        for (const auto& object:defaults.objects) {
            data["objects"][std::to_string(object.id)]=fullObjectData(object);
            const auto binding=[&](const std::string& field,const std::wstring& path,const std::string& kind) {
                if (path.empty()) return;
                const auto logical=media(path,kind);
                index["bindings"].push_back({{"objectId",object.id},{"field",field},{"resource",logical}});
                if (field=="image") data["imageVisuals"][logical]=resource_data::visual(imageVisualFor(defaults.imageVisuals,path));
            };
            if (object.basic.image) binding("image",object.basic.image->path,"image");
            if (object.basic.audioPlayback) binding("audio",object.basic.audioPlayback->path,"audio");
            if (object.custom.indicatorBar) binding("indicator-empty",object.custom.indicatorBar->emptyImagePath,"image");
        }
        for (const auto& definition:defaults.particleDefinitions) {
            const auto& path=definition.config.imagePath;if (path.empty()) continue;
            index["bindings"].push_back({{"scriptId",definition.scriptId},{"particleId",definition.id},
                {"field","particle-definition"},{"resource",media(path,"image")}});
        }
        for (const auto& playlist:defaults.audio.playlists) {
            Json tracks=Json::array();for (const auto& path:playlist.tracks) tracks.push_back(media(path,"audio"));
            index["audioPlaylists"].push_back({{"scriptId",playlist.scriptId},{"id",playlist.id},{"tracks",std::move(tracks)}});
            data["audioPlaylists"][playlist.scriptId+"/"+playlist.id]={{"name",profile_detail::utf8(playlist.name)}};
        }
        const auto previousIndex=indexExists?read(indexPath):Json();
        const auto previousData=dataExists?read(dataPath):Json();
        if (indexExists) {
            require(previousIndex.is_object() && previousIndex.at("format")==index.at("format") &&
                previousIndex.at("version")==1 && previousIndex.at("assetId")==assetId &&
                previousIndex.at("devRevision")==dev && previousIndex.at("hash")==pin);
        }
        if (dataExists) {
            require(previousData.is_object() && previousData.at("format")==data.at("format") &&
                previousData.at("version")==1 && previousData.at("assetId")==assetId);
        }
        if (committed && previousIndex==index && previousData==data) verified.insert(cacheKey);
        else {
            // Replace only the derived indexes for this exact verified revision.
            // Media bytes, installed packages and instance edits stay intact.
            write(indexPath,index);write(dataPath,data);
        }
    }
}

inline Json retainedImageSource(const Path& root,const Path& custom,const Json& supplied,const SavedImage& current) {
    if (supplied.value("deferred",false)) {
        const Path path=current.path;
        require(supplied.at("kind")=="image" && path.is_absolute() &&
            path.filename()==profile_detail::path(supplied.at("managedFile").get<std::string>()) &&
            (managedImageKey(root/L"images",path) || asset_resource_paths::retainedImageCacheKey(root,path)));
        profile_detail::ordinaryPath(root,path);
        return captureImageOriginal(root,path);
    }
    const auto capture=capturedImagePath(root,supplied);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(capture))) &&
        audioFileHash(profileReadPath(capture))==supplied.at("sha256").get<std::string>()) return supplied;
    const auto index=read(custom/L"resources.json");
    if (index.is_object() && index.contains("resources")) for (const auto& entry:index.at("resources"))
        if (entry.at("sha256")==supplied.at("sha256") && entry.contains("source")) {
            const auto source=child(custom,entry.at("source").get<std::string>());
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(source))) &&
                audioFileHash(profileReadPath(source))==supplied.at("sha256").get<std::string>()) {
                copy(source,capture,supplied.at("sha256").get<std::string>());return supplied;
            }
        }
    if (!current.path.empty() && std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(current.path)))) {
        auto recovered=captureImageOriginal(root,current.path);
        recovered["managedFile"]=profile_detail::utf8(Path(current.path).filename().wstring());
        recovered["originalName"]=supplied.value("originalName",recovered.at("originalName").get<std::string>());
        if (recovered.value("sourceUnavailable",false)) recovered["originalSourceSha256"]=supplied.at("sha256");
        return recovered;
    }
    auto unavailable=supplied;unavailable["sourceUnavailable"]=true;unavailable.erase("capturedPath");return unavailable;
}
inline bool sameMediaPath(const std::wstring& left,const std::wstring& right) {
    if (left.empty() || right.empty()) return left.empty() && right.empty();
    const auto a=Path(left),b=Path(right);
    if (hash(profile_detail::utf8(a.stem().wstring())) && hash(profile_detail::utf8(b.stem().wstring())))
        return _wcsicmp(a.filename().c_str(),b.filename().c_str())==0;
    return _wcsicmp(a.c_str(),b.c_str())==0;
}
inline Json imageSourceForPath(const Path& root,const std::wstring& path) {
    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path)))) {
        auto source=captureImageOriginal(root,path);source["managedFile"]=profile_detail::utf8(Path(path).filename().wstring());return source;
    }
    const auto file=Path(path).filename();const auto key=profile_detail::utf8(file.stem().wstring());require(hash(key));
    return {{"kind","image"},{"sha256",key},{"extension",".whasset"},{"sourceUnavailable",true},
        {"originalName",profile_detail::utf8(file.wstring())},{"managedFile",profile_detail::utf8(file.wstring())},
        {"capturedPath","asset-resources/.imports/managed/"+profile_detail::utf8(file.wstring())}};
}
inline std::string retainCustomImage(const Path& root,const Path& directory,Json& resources,const std::wstring& path) {
    SavedImage current;current.path=path;
    const auto source=retainedImageSource(root,directory,imageSourceForPath(root,path),current);
    const auto logical="custom-image-"+source.at("sha256").get<std::string>();
    for (const auto& entry:resources) if (entry.at("id")==logical) {
        require(entry.at("kind")=="image" && entry.at("sha256")==source.at("sha256"));return logical;
    }
    auto entry=source;entry.erase("capturedPath");entry["id"]=logical;
    if (source.contains("capturedPath")) {
        const auto relative="images/"+sourceFileName(source);entry["source"]=relative;
        copy(capturedImagePath(root,source),child(directory,relative),source.at("sha256").get<std::string>());
    }
    resources.push_back(std::move(entry));return logical;
}
inline std::string retainCustomAudio(const Path& root,const Path& directory,Json& resources,const std::wstring& path) {
    const auto managed=managedAudioKey(root,path);require(managed.has_value());
    const auto logical="custom-audio-"+*managed;
    for (const auto& entry:resources) if (entry.at("id")==logical) {
        require(entry.at("kind")=="audio" && entry.at("sha256")==*managed);return logical;
    }
    const auto file=Path(path).filename();
    Json entry={{"id",logical},{"kind","audio"},{"sha256",*managed},{"managedFile",text(file)},{"originalName",text(file)}};
    const auto actual=profileReadPath(path);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(actual))) {
        require(verifyAudioAsset(actual,*managed));const auto relative="audio/"+text(file);
        copy(path,child(directory,relative),*managed);entry["source"]=relative;
    } else entry["sourceUnavailable"]=true;
    resources.push_back(std::move(entry));return logical;
}

// A scene commit is the only custom-layer publication point. Studio drafts do
// not call this writer; its explicit asset Save owns the default-layer boundary.
inline void persistCustom(const Path& profileRoot,const ProbeState& state) {
    materializeProfileDefaults(profileRoot,state);
#if defined(WALLPAPER_HUD_STUDIO) && WALLPAPER_HUD_STUDIO
    (void)profileRoot;(void)state;
#else
    if (state.libraryMetadata.empty()) return;
    require(activeProfileTransaction()!=nullptr);
    const auto root=profile_detail::normalized(profileRoot);
    const auto metadata=Json::parse(state.libraryMetadata);
    if (!metadata.contains("instances") || !metadata.at("instances").is_array()) return;
    const auto selections=metadata.value(selectionKey,Json{{"version",1},{"instances",Json::object()}});
    require(selections.is_object() && selections.value("version",0)==1 && selections.at("instances").is_object());
    std::map<ObjectId,const SavedObject*> objects;
    for (const auto& object:state.objects) objects.emplace(object.id,&object);
    struct Layer {Json resources,data;Path root;bool changed{};};
    std::map<std::string,Layer> layers;
    for (const auto& instance:metadata.at("instances")) {
        const auto instanceId=instance.at("id").get<std::string>(),assetId=instance.at("assetId").get<std::string>();
        require(segment(instanceId) && segment(assetId));
        const auto dev=instance.at("devRevision").get<std::string>(),pin=instance.at("hash").get<std::string>();
        require(hash(pin) && revision(dev));
        auto found=layers.find(assetId);
        if (found==layers.end()) {
            auto directory=child(root,"asset-resources/"+assetId+"/custom");
            auto resources=read(directory/L"resources.json",Json{{"format","WallpaperHUD.CustomAssetResources"},{"version",1},
                {"assetId",assetId},{"resources",Json::array()},{"instances",Json::object()}});
            auto data=read(directory/L"data.json",Json{{"format","WallpaperHUD.AssetResourceData"},{"version",1},
                {"assetId",assetId},{"instances",Json::object()}});
            require(resources.value("format",std::string{})=="WallpaperHUD.CustomAssetResources" && resources.value("version",0)==1 &&
                resources.at("assetId")==assetId && resources.at("resources").is_array() && resources.at("instances").is_object());
            require(data.value("format",std::string{})=="WallpaperHUD.AssetResourceData" && data.value("version",0)==1 &&
                data.at("assetId")==assetId && data.at("instances").is_object());
            found=layers.emplace(assetId,Layer{std::move(resources),std::move(data),std::move(directory),false}).first;
        }
        auto& layer=found->second;
        Json selected=Json::object();
        if (selections.at("instances").contains(instanceId)) {
            const auto& owner=selections.at("instances").at(instanceId);
            require(owner.at("assetId")==assetId && owner.at("objects").is_object());selected=owner.at("objects");
        }
        Json output={{"objects",Json::object()},{"imageVisuals",Json::object()},{"audioPlaylists",Json::object()}};
        Json bindings=Json::object();
        Json playlistBindings=Json::object(),particleBindings=Json::object();
        const auto defaultRoot=child(root,"asset-resources/"+assetId+"/default/"+dev+"-"+pin);
        const auto defaultIndex=read(defaultRoot/L"resources.json");
        const auto defaultData=read(defaultRoot/L"data.json");
        std::map<std::string,Json> baseline;
        for (const auto& object:instance.at("baseline").at("objects")) baseline.emplace(std::to_string(object.at("id").get<ObjectId>()),object);
        const auto retain=[&](const std::wstring& path,const std::string& kind) {
            require(!path.empty());
            return kind=="audio"?retainCustomAudio(root,layer.root,layer.resources["resources"],path):
                retainCustomImage(root,layer.root,layer.resources["resources"],path);
        };
        for (const auto& mapping:instance.at("elements").items()) {
            const auto active=objects.find(mapping.value().get<ObjectId>());
            if (active==objects.end()) continue;
            const auto& current=*active->second;
            auto currentData=fullObjectData(current);
            Json base=Json::object();
            if (const auto old=baseline.find(mapping.key());old!=baseline.end()) base=fullBaselineData(old->second);
            auto delta=difference(currentData,base);
            std::string logical=resourceId(defaultIndex,mapping.key());
            const Json* chosen=nullptr;
            Json migratedChoice;
            if (selected.contains(mapping.key()) && selected.at(mapping.key()).contains("image")) {
                const auto& value=selected.at(mapping.key()).at("image");
                if (value.value("layer",std::string{})=="custom") chosen=&value;
            }
            if (!chosen) {
                const auto prior=baseline.find(mapping.key());
                const auto& oldBasic=prior==baseline.end()?Json::object():prior->second.at("components").at("basic");
                const auto oldPath=oldBasic.contains("image")?profile_detail::path(oldBasic.at("image").at("path").get<std::string>()).wstring():std::wstring{};
                const auto path=current.basic.image?current.basic.image->path:std::wstring{};
                if (path.empty() && !oldPath.empty()) {
                    migratedChoice={{"layer","custom"},{"state","cleared"}};chosen=&migratedChoice;
                } else if (!path.empty() && imageVisualIdentity(path)!=imageVisualIdentity(oldPath)) {
                    Json source;
                    if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path)))) source=captureImageOriginal(root,path);
                    else {
                        const auto file=Path(path).filename();const auto key=profile_detail::utf8(file.stem().wstring());require(hash(key));
                        source={{"kind","image"},{"sha256",key},{"extension",".whasset"},{"sourceUnavailable",true},
                            {"originalName",profile_detail::utf8(file.wstring())},{"managedFile",profile_detail::utf8(file.wstring())},
                            {"capturedPath","asset-resources/.imports/managed/"+profile_detail::utf8(file.wstring())}};
                    }
                    source["managedFile"]=profile_detail::utf8(Path(path).filename().wstring());
                    migratedChoice={{"layer","custom"},{"state","selected"},{"sourceImage",std::move(source)}};chosen=&migratedChoice;
                }
            }
            if (chosen) {
                const auto selection=chosen->at("state").get<std::string>();
                if (selection=="cleared") {delta["image"]=nullptr;bindings[mapping.key()]={{"image",nullptr}};logical.clear();}
                else {
                    require(selection=="selected" && current.basic.image.has_value());
                    const auto source=retainedImageSource(root,layer.root,chosen->at("sourceImage"),*current.basic.image);
                    logical="custom-image-"+source.at("sha256").get<std::string>();
                    const auto relative="images/"+sourceFileName(source);
                    auto descriptor=source;descriptor.erase("capturedPath");descriptor["id"]=logical;
                    if (source.contains("capturedPath")) descriptor["source"]=relative;
                    bool exists=false;
                    for (const auto& saved:layer.resources.at("resources")) if (saved.at("id")==logical) {
                        require(saved.at("sha256")==source.at("sha256"));exists=true;break;
                    }
                    if (!exists) {
                        if (source.contains("capturedPath")) copy(capturedImagePath(root,source),child(layer.root,relative),source.at("sha256").get<std::string>());
                        layer.resources["resources"].push_back(std::move(descriptor));
                    }
                    bindings[mapping.key()]={{"image",logical}};delta=currentData;
                }
            }
            if (!delta.empty()) output["objects"][mapping.key()]=std::move(delta);
            if (current.basic.image && !current.basic.image->path.empty() && !logical.empty()) {
                const auto visual=imageVisualFor(state.imageVisuals,current.basic.image->path);
                const auto value=resource_data::visual(visual);
                auto previous=resource_data::visual(ImageVisualTransform{});
                if (defaultData.contains("imageVisuals") && defaultData.at("imageVisuals").contains(logical)) previous=defaultData.at("imageVisuals").at(logical);
                if (chosen || value!=previous) output["imageVisuals"][logical]=value;
            }
            const auto old=baseline.find(mapping.key());
            const auto oldBasic=old==baseline.end()?Json::object():old->second.at("components").at("basic");
            const auto oldCustom=old==baseline.end()?Json::object():old->second.at("components").at("custom");
            const auto mediaOverride=[&](const std::string& field,const std::wstring& path,const std::wstring& prior,const std::string& kind) {
                if (sameMediaPath(path,prior)) return;
                bindings[mapping.key()][field]=path.empty()?Json(nullptr):Json(retain(path,kind));
            };
            const auto oldAudio=oldBasic.contains("audioPlayback")?profile_detail::path(oldBasic.at("audioPlayback").value("path",std::string{})).wstring():std::wstring{};
            mediaOverride("audio",current.basic.audioPlayback?current.basic.audioPlayback->path:std::wstring{},oldAudio,"audio");
            const auto oldEmpty=oldCustom.contains("indicatorBar")?profile_detail::path(oldCustom.at("indicatorBar").value("emptyImagePath",std::string{})).wstring():std::wstring{};
            mediaOverride("indicator-empty",current.custom.indicatorBar?current.custom.indicatorBar->emptyImagePath:std::wstring{},oldEmpty,"image");
        }
        const auto scopedKey=[](const auto& value) {return value.scriptId+"/"+value.id;};
        const auto baselineKey=[](const Json& value) {return value.at("scriptId").get<std::string>()+"/"+value.at("id").get<std::string>();};
        std::map<std::string,Json> oldPlaylists,oldParticles;
        Json previousOrder=Json::array(),currentOrder=Json::array();
        for (const auto& value:instance.at("baseline").value("audioPlaylists",Json::array())) {
            const auto key=baselineKey(value);require(oldPlaylists.emplace(key,value).second);previousOrder.push_back(key);
        }
        std::set<std::string> seenPlaylists;
        for (const auto& value:state.audio.playlists) if (value.assetId==assetId && value.revisionHash==pin) {
            const auto key=scopedKey(value);require(seenPlaylists.insert(key).second);currentOrder.push_back(key);
            const auto previous=oldPlaylists.find(key);bool changed=previous==oldPlaylists.end();
            if (!changed) {
                const auto& tracks=previous->second.at("tracks");changed=tracks.size()!=value.tracks.size();
                if (!changed) for (std::size_t index=0;index<value.tracks.size();++index)
                    if (!sameMediaPath(value.tracks[index],profile_detail::path(tracks.at(index).get<std::string>()).wstring())) {changed=true;break;}
            }
            if (changed) {
                Json tracks=Json::array();for (const auto& path:value.tracks) tracks.push_back(retain(path,"audio"));
                playlistBindings[key]={{"tracks",std::move(tracks)}};
            }
            if (previous==oldPlaylists.end() || profile_detail::utf8(value.name)!=previous->second.at("name").get<std::string>())
                output["audioPlaylists"][key]={{"name",profile_detail::utf8(value.name)}};
        }
        for (const auto& [key,_]:oldPlaylists) if (!seenPlaylists.contains(key)) {
            playlistBindings[key]=nullptr;output["audioPlaylists"][key]=nullptr;
        }
        if (currentOrder!=previousOrder) output["audioPlaylistOrder"]=currentOrder;
        for (const auto& value:instance.at("baseline").value("particleDefinitions",Json::array())) require(oldParticles.emplace(baselineKey(value),value).second);
        std::set<std::string> seenParticles;
        for (const auto& value:state.particleDefinitions) if (value.assetId==assetId && value.revisionHash==pin) {
            const auto key=scopedKey(value);require(seenParticles.insert(key).second);
            const auto previous=oldParticles.find(key);
            const auto path=previous==oldParticles.end()?std::wstring{}:
                profile_detail::path(previous->second.at("config").value("imagePath",std::string{})).wstring();
            if (!sameMediaPath(value.config.imagePath,path)) particleBindings[key]=
                value.config.imagePath.empty()?Json(nullptr):Json(retain(value.config.imagePath,"image"));
        }
        for (const auto& [key,_]:oldParticles) if (!seenParticles.contains(key)) particleBindings[key]=nullptr;
        if (output.at("objects").empty() && output.at("imageVisuals").empty() && output.at("audioPlaylists").empty() && !output.contains("audioPlaylistOrder"))
            layer.data["instances"].erase(instanceId);
        else layer.data["instances"][instanceId]=std::move(output);
        if (bindings.empty() && playlistBindings.empty() && particleBindings.empty()) layer.resources["instances"].erase(instanceId);
        else {
            Json references=Json::object();
            if (!bindings.empty()) references["objects"]=std::move(bindings);
            if (!playlistBindings.empty()) references["audioPlaylists"]=std::move(playlistBindings);
            if (!particleBindings.empty()) references["particleImages"]=std::move(particleBindings);
            layer.resources["instances"][instanceId]=std::move(references);
        }
    }
    for (auto& [assetId,layer]:layers) {
        if (layer.data.at("instances").empty() && layer.resources.at("instances").empty() &&
            !std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(layer.root/L"data.json")))) continue;
        write(layer.root/L"resources.json",layer.resources);write(layer.root/L"data.json",layer.data);
    }
#endif
}
} // namespace hud::resource_layers
