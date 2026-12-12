#pragma once

#include "gallery_profile.hpp"
#include "setting_fields.hpp"

namespace hud::gallery_profile {
namespace legacy_migration {
inline constexpr auto migratedField="legacyAssetGalleriesMigrated";

inline std::optional<Json> retireEnvironmentFavorites(const Path& root,const Json& original) {
    if (!validObjectEditorGalleryFavorites(original)) return {};
    try {
        const auto path=resource_layers::child(root,"environment.json");
        if (!std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(path))) ||
            std::filesystem::file_size(profile_detail::ioPath(profileReadPath(path)))>1024*1024) return {};
        auto environment=resource_layers::read(path);
        if (!hasCurrentEnvironmentVersion(environment) ||
            !environment.contains("settings") || !environment.at("settings").is_object() ||
            !environment.value("navigation",Json::object()).is_object()) return {};
        auto& settings=environment.at("settings");
        const auto field=settings.find(objectEditorGalleryFavoritesField);
        if (field==settings.end() || *field!=original || !validObjectEditorGalleryFavorites(*field)) return {};
        settings.erase(field);
        return environment;
    } catch (...) { return {}; }
}

struct Registry {
    std::string asset;
    Path path;
    Json state;
};

inline std::vector<Registry> registries(const Path& root) {
    const auto parent=resource_layers::child(root,"asset-resources");
    std::vector<Registry> result;
    if (!std::filesystem::exists(profile_detail::ioPath(parent))) return result;
    for (const auto& item:std::filesystem::directory_iterator(profile_detail::ioPath(parent))) {
        const auto asset=resource_layers::text(item.path().filename());
        if (!resource_layers::segment(asset) || !item.is_directory()) continue;
        const auto path=resource_layers::child(parent,asset+"/custom/image-gallery.json");
        if (!std::filesystem::exists(profile_detail::ioPath(path))) continue;
        auto old=resource_layers::read(path);
        const auto version=old.value("version",0);
        if (old.value("format",std::string{})!="WallpaperHUD.ObjectEditorCustomImages" ||
            (version!=1 && version!=2) || !old.at("images").is_object() || old.at("images").size()>limit)
            throw E_INVALIDARG;
        if (version==1) for (auto& [hash,name]:old.at("images").items()) {
            if (!resource_layers::hash(hash) || !name.is_string()) throw E_INVALIDARG;
            name=Json{{"name",name},{"id","custom/images/"+hash+".whasset"}};
        }
        const auto empty=custom_resources::emptyImageLayout();
        for (const auto* field:layoutFields) {
            if (!old.contains(field)) old[field]=empty.at(field);
            if (old.at(field).type()!=empty.at(field).type() || old.at(field).size()>2*limit) throw E_INVALIDARG;
        }
        result.push_back({asset,path,std::move(old)});
    }
    std::ranges::sort(result,{},&Registry::asset);
    return result;
}

inline void mergeRegistryLayout(Json& layout,const Registry& record,
    const std::map<std::string,std::string>& remapped,const std::set<std::string>& previouslyRegistered) {
    const auto& old=record.state;
    const auto keyMap=[&](const std::string& key)->std::string {
        if (const auto found=remapped.find(key);found!=remapped.end()) return found->second;
        if (key.starts_with(qualify(record.asset,"")) && !key.starts_with(qualify(record.asset,"custom/"))) return key;
        return {};
    };
    std::map<std::string,std::string> folders;
    for (const auto& [id,label]:old.at("customFolders").items()) {
        const auto& name=label.get_ref<const std::string&>();
        if (!renameableFolderId(id) || !validFolderName(name)) throw E_INVALIDARG;
        auto& current=layout.at("customFolders");
        auto target=id;
        if (current.contains(target) && current.at(target)!=label) {
            const auto suffix="-"+record.asset;
            if (suffix.size()>=64) throw E_INVALIDARG;
            target=id.substr(0,64-suffix.size())+suffix;
            if (!renameableFolderId(target) || (current.contains(target) && current.at(target)!=label)) throw E_INVALIDARG;
        }
        if (!current.contains(target)) {
            if (current.size()>=folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            current[target]=label;
        }
        folders.emplace(id,target);
    }
    const auto folderMap=[&](const std::string& id) {
        const auto found=folders.find(id);
        return found==folders.end()?id:found->second;
    };
    for (const auto& [id,label]:old.at("folderNames").items()) {
        const auto target=folderMap(id);
        if (!renameableFolderId(target) || !validFolderName(label.get_ref<const std::string&>())) throw E_INVALIDARG;
        auto& names=layout.at("folderNames");
        if (!names.contains(target)) {
            if (names.size()>=2*folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            names[target]=label;
        }
    }
    for (const auto& value:old.at("folderOrder")) {
        const auto id=folderMap(value.get<std::string>());
        if (renameableFolderId(id)) custom_resources::appendOnce(layout.at("folderOrder"),id,2*folderLimit);
    }
    for (const auto& [id,folder]:old.at("folders").items()) {
        const auto key=keyMap(id),target=folderMap(folder.get<std::string>());
        auto& placements=layout.at("folders");
        if (key.empty() || previouslyRegistered.contains(key) || !imageMoveDestination(target) || placements.contains(key)) continue;
        if (placements.size()>=2*limit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        placements[key]=target;
    }
    for (const auto& id:old.at("favorites")) {
        const auto key=keyMap(id.get<std::string>());
        if (!key.empty()) custom_resources::appendOnce(layout.at("favorites"),key);
    }
    for (const auto& [id,order]:old.at("imageOrder").items()) {
        const auto target=folderMap(id);
        if (!asset_gallery::folderId(target) || !order.is_array() || order.size()>2*limit) throw E_INVALIDARG;
        auto& orders=layout.at("imageOrder");
        if (!orders.contains(target) && orders.size()>=2*folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        auto& saved=orders[target];
        if (saved.is_null()) saved=Json::array();
        for (const auto& member:order) {
            const auto key=keyMap(member.get<std::string>());
            if (!key.empty() && (target=="favorites" || !previouslyRegistered.contains(key)))
                custom_resources::appendOnce(saved,key);
        }
    }
}
} // namespace legacy_migration

inline bool migrateLegacyProfile(const Path& suppliedStateFile,ProbeState& loaded,const Json& legacyFavorites,
    std::stop_token stop={}) {
    using namespace legacy_migration;
    const auto stateFile=profile_detail::normalized(suppliedStateFile),root=stateFile.parent_path();
    auto layout=custom_resources::readImageLayout(root);
    if (layout.value(migratedField,false)) return false;
    const auto previous=registries(root);
    if (!legacyFavorites.is_null() && !validObjectEditorGalleryFavorites(legacyFavorites)) throw E_INVALIDARG;
    const bool migrateProfile=!previous.empty() || !legacyFavorites.is_null();
    // The legacy scene reader uses this same marker before parsing metadata.
    if (!migrateProfile && loaded.libraryMetadata.find("\"galleryCustom\"")==std::string::npos) return false;
    auto candidate=loaded;
    const bool remappedLegacy=gallery_scene::migrateLegacy(candidate);
    if (!migrateProfile && !remappedLegacy) return false;
    std::map<Path,std::string> retirement;
    std::map<std::string,std::string> remapped;
    std::vector<custom_resources::Input> inputs;
    std::vector<std::pair<std::string,std::string>> legacyAliases;
    std::set<std::string> previouslyRegistered;
    for (const auto& item:custom_resources::list(root))
        if (item.type=="image") previouslyRegistered.insert(custom_resources::imageKey(item));
    for (const auto& record:previous) {
        retirement.emplace(record.path,audioFileHash(record.path,stop));
        for (const auto& [hash,item]:record.state.at("images").items()) {
            if (!resource_layers::hash(hash)) throw E_INVALIDARG;
            const auto file=hash+".whasset";
            const auto id=item.at("id").get<std::string>();
            if (!id.starts_with("custom/") || !asset_gallery::text(id,2048)) throw E_INVALIDARG;
            const auto key=qualify(record.asset,id);
            const auto archive=resource_layers::child(record.path.parent_path(),"images/"+file);
            auto source=archive;
            if (!std::filesystem::is_regular_file(profile_detail::ioPath(source))) source=resource_layers::child(root,"images/"+file);
            const auto integrity=audioFileHash(source,stop);
            if (source==archive) retirement.emplace(archive,integrity);
            inputs.push_back({key,"image",item.at("name").get<std::string>(),integrity,file,source});
            legacyAliases.emplace_back(qualify(record.asset,"custom/images/"+file),key);
        }
    }
    custom_resources::Bindings bindings;
    {
        ProfileTransaction transaction(root,"object-editor-global-gallery-migration");
        transaction.cancellation([stop] {return stop.stop_requested();});
        bindings=custom_resources::merge(root,inputs,stop);
        for (const auto& [old,item]:bindings) remapped.emplace(old,custom_resources::imageKey(item));
        for (const auto& [alias,id]:legacyAliases) remapped.emplace(alias,remapped.at(id));
        for (const auto& record:previous) mergeRegistryLayout(layout,record,remapped,previouslyRegistered);
        for (const auto& value:legacyFavorites) {
            const auto& old=value.get_ref<const std::string&>();
            if (const auto found=remapped.find(old);found!=remapped.end())
                custom_resources::appendOnce(layout.at("favorites"),found->second);
            else if (old.find(":custom/")==old.npos && old.size()<=2048)
                custom_resources::appendOnce(layout.at("favorites"),old);
        }
        for (const auto& [_,item]:bindings) {
            const auto key=custom_resources::imageKey(item);
            if (previouslyRegistered.contains(key)) continue;
            const auto folder=layout.at("folders").value(key,std::string("custom"));
            auto& order=layout.at("imageOrder")[folder];
            if (order.is_null()) order=Json::array();
            custom_resources::appendOnce(order,key);
        }
        resource_layers::write(custom_resources::imageLayoutPath(root),layout);
        static_cast<void>(custom_resources::readImageLayout(root));
        gallery_scene::remapResourceKeys(candidate,remapped,currentOwner);
        const auto saved=saveVerifiedProbeState(stateFile,candidate);
        if (FAILED(saved)) throw saved;
        transaction.generations(candidate.sceneId,loaded.generation,candidate.generation);
        transaction.prepare();
        transaction.commit();
    }

    // Retirement follows a cold read of the committed scene and registry.
    // Legacy archives and their original metadata remain available on failure.
    {
        ProfileTransaction retirementTransaction(root,"object-editor-legacy-gallery-retirement");
        const auto reopened=loadProbeState(stateFile);
        if (FAILED(reopened.code)) throw reopened.code;
        if (!reopened.found || reopened.state.sceneId!=candidate.sceneId || reopened.state.generation!=candidate.generation ||
            custom_resources::readImageLayout(root)!=layout) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        const auto meta=gallery_scene::metadata(reopened.state);
        const auto layer=meta.find(gallery_scene::metadataKey);
        if (layer!=meta.end()) for (const auto& selection:layer->at("images")) {
            const auto& key=selection.at("key").get_ref<const std::string&>();
            if (const auto found=remapped.find(key);found!=remapped.end() && found->first!=found->second)
                throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
        }
        for (const auto& [_,item]:bindings) {
            const auto current=custom_resources::identify(root,item.type,item.path);
            if (!current || current->sha256!=item.sha256) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            custom_resources::verifyPayload(current->payload,*current,stop);
            if (!readImageAsset(current->path,stop)) throw E_INVALIDARG;
        }
        const auto live=sceneResourcePaths(reopened.state);
        for (const auto& [path,sha]:retirement) {
            if (std::ranges::any_of(live,[&](const auto& source) {return profile_detail::same(path,profile_detail::normalized(source));}) ||
                audioFileHash(path,stop)!=sha) throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            retirementTransaction.retirePath(path);
        }
        if (const auto environment=retireEnvironmentFavorites(root,legacyFavorites))
            resource_layers::write(resource_layers::child(root,"environment.json"),*environment);
        layout[migratedField]=true;
        resource_layers::write(custom_resources::imageLayoutPath(root),layout);
        retirementTransaction.prepare();
        retirementTransaction.commit();
        loaded=reopened.state;
    }
    return true;
}
} // namespace hud::gallery_profile

