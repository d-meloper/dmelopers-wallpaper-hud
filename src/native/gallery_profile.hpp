#pragma once

#include "native/domains/assets/asset_gallery_defaults.hpp"
#include "resource_layer_custom.hpp"
#include "gallery_scene.hpp"
#include <cctype>

namespace hud::gallery_profile {
using Path=std::filesystem::path;
using Json=nlohmann::json;
inline constexpr auto currentOwner="custom";
inline constexpr std::size_t limit=custom_resources::limit;
inline constexpr std::size_t folderLimit=custom_resources::folderLimit;
inline constexpr auto fallbackFolder="@unfiled";

inline Path directory(const Path& root,std::string_view asset) {
    if (!resource_layers::segment(asset)) throw E_INVALIDARG;
    return custom_resources::directory(root);
}
inline std::string qualify(std::string_view asset,std::string_view image) {
    return std::string(asset)+":"+std::string(image);
}
inline bool validFolderName(const std::string& name) {
    return asset_gallery::text(name,256) && name.find_first_not_of(' ')!=name.npos;
}
inline bool fixedFolderId(std::string_view id) {
    return id=="favorites" || id=="custom" || id==fallbackFolder;
}
inline bool renameableFolderId(std::string_view id) {
    return asset_gallery::folderId(id) && !fixedFolderId(id);
}
inline bool folderDeleted(const Json& state,const std::string& id) {
    return renameableFolderId(id) && state.at("deletedFolders").contains(id);
}
inline bool imageMoveDestination(std::string_view id) {
    return asset_gallery::folderId(id) && !fixedFolderId(id);
}
inline void removeFixedFoldersFromOrder(Json& order) {
    std::erase_if(order.get_ref<Json::array_t&>(),[](const Json& id) {
        return id.is_string() && fixedFolderId(id.get_ref<const std::string&>());
    });
}
inline Json read(const Path& root,std::string_view asset) {
    static_cast<void>(directory(root,asset));
    auto state=custom_resources::readImageLayout(root);
    auto images=Json::object();
    for (const auto& item:custom_resources::list(root)) if (item.type=="image") {
        const auto hash=resource_layers::text(profile_detail::path(item.runtimeFile).stem());
        images[hash]={{"id",custom_resources::imageId(item)},{"name",item.name}};
    }
    state["images"]=std::move(images);
    return state;
}
inline void write(const Path& root,std::string_view asset,const Json& state) {
    static_cast<void>(directory(root,asset));
    auto layout=state;
    layout.erase("images");
    resource_layers::write(custom_resources::imageLayoutPath(root),layout);
}
inline Json open(const Path& root,std::string_view asset,const Json&,std::stop_token stop) {
    if (stop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
    return read(root,asset);
}
inline std::string retain(const Path& root,std::string_view asset,const Path& managed,const Json& provenance,std::stop_token stop) {
    static_cast<void>(directory(root,asset));
    if (!managedImageKey(root/L"images",managed) ||
        profile_detail::utf8(managed.stem().wstring())!=provenance.at("sha256").get_ref<const std::string&>())
        throw E_INVALIDARG;
    const auto& name=provenance.at("originalName").get_ref<const std::string&>();
    return custom_resources::imageKey(custom_resources::registerImported(root,"image",managed,name,stop));
}

inline bool folderMutation(std::string_view action) {
    return action=="objectEditor.galleryReorderFolder" || action=="objectEditor.galleryCreateFolder" ||
        action=="objectEditor.galleryRenameFolder" || action=="objectEditor.galleryDeleteFolder";
}
inline bool isLayoutMutation(std::string_view action) {
    return folderMutation(action) || action=="objectEditor.galleryMove" || action=="objectEditor.galleryFavorite" ||
        action=="objectEditor.galleryReorderImage";
}
inline bool isMutation(std::string_view action) {
    return isLayoutMutation(action) || action=="objectEditor.galleryDelete";
}
inline bool entryMutation(std::string_view action) {
    return !folderMutation(action);
}
inline bool acceptsMultipleEntries(std::string_view action) {
    return action=="objectEditor.galleryMove" || action=="objectEditor.galleryDelete";
}
inline const std::string& validatedEntryKey(const Json& value) {
    const auto& key=value.get_ref<const std::string&>();
    const auto separator=key.find(':');
    if (key.size()>2048 || separator==key.npos || separator+1==key.size() ||
        !resource_layers::segment(std::string_view(key).substr(0,separator))) throw E_INVALIDARG;
    return key;
}
inline const std::string& entryKey(const Json& command) {
    return validatedEntryKey(command.at("key"));
}
inline gallery_scene::ImageKeys deleteKeys(const Json& command) {
    const auto input=command.find("keys");
    if (input==command.end()) return {entryKey(command)};
    if (command.contains("key") || !input->is_array() || input->empty() || input->size()>limit) throw E_INVALIDARG;
    gallery_scene::ImageKeys keys;
    for (const auto& value:*input)
        if (!keys.emplace(validatedEntryKey(value)).second) throw E_INVALIDARG;
    return keys;
}
inline void forgetOrder(Json& state,const auto& match,bool favoriteOrder) {
    auto& orders=state.at("imageOrder");
    for (auto it=orders.begin();it!=orders.end();) {
        if (it.key()=="favorites" && !favoriteOrder) {++it;continue;}
        std::erase_if(it->get_ref<Json::array_t&>(),[&](const Json& key) {
            return key.is_string() && match(key.get_ref<const std::string&>());
        });
        if (it->empty()) it=orders.erase(it);
        else ++it;
    }
}
inline void setPlacement(Json& state,const std::string& key,const std::string& folder,const std::string& fallback) {
    auto& placements=state.at("folders");
    if (folder==fallback) placements.erase(key);
    else {
        if (!placements.contains(key) && placements.size()>=2*limit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        placements[key]=folder;
    }
}
inline void placeInFolder(Json& state,const std::string& key,const std::string& folder,const std::string& fallback) {
    if (!imageMoveDestination(folder)) throw E_ACCESSDENIED;
    forgetOrder(state,[&](const auto& existing) { return existing==key; },false);
    setPlacement(state,key,folder,fallback);
}
// These fields are owned by layout edits. Imports separately own the image
// registry and may update it during the editing quiet period.
inline constexpr const char* layoutFields[]={"folders","favorites","customFolders","folderNames","folderOrder","imageOrder","deletedFolders"};
inline Json layout(const Json& state) {
    auto result=Json::object();
    for (const auto* field:layoutFields) result[field]=state.at(field);
    return result;
}
inline void mergeLayout(Json& state,const Json& layout) {
    const auto importedOrder=state.at("imageOrder").value("custom",Json::array());
    for (const auto* field:layoutFields) state[field]=layout.at(field);
    if (importedOrder.empty()) return;
    // An import can publish new default placements while a layout edit is waiting to save.
    auto& orders=state.at("imageOrder");
    auto order=orders.value("custom",Json::array());
    gallery_scene::ImageKeys known;
    for (const auto& key:order) if (key.is_string()) known.insert(key.get_ref<const std::string&>());
    for (const auto& value:importedOrder) {
        if (order.size()>=2*limit) break;
        if (!value.is_string()) continue;
        const auto& key=value.get_ref<const std::string&>();
        if (!state.at("folders").contains(key) && known.insert(key).second) order.push_back(value);
    }
    if (!order.empty()) orders["custom"]=std::move(order);
}
inline void applyLayout(Json& state,const Json& command) {
    const auto& action=command.at("action").get_ref<const std::string&>();
    if (!isLayoutMutation(action)) throw E_INVALIDARG;
    if (action=="objectEditor.galleryCreateFolder") {
        const auto& name=command.at("name").get_ref<const std::string&>();
        if (!validFolderName(name)) throw E_INVALIDARG;
        auto& folders=state.at("customFolders");
        if (folders.size()>=folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
        auto id=profile_detail::token();
        std::transform(id.begin(),id.end(),id.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        id="folder-"+id;
        auto order=command.at("order");
        if (!order.is_array() || order.size()>=2*folderLimit) throw E_INVALIDARG;
        removeFixedFoldersFromOrder(order);
        folders[id]=name;
        order.push_back(id);
        state["folderOrder"]=std::move(order);
    } else if (action=="objectEditor.galleryRenameFolder") {
        const auto& id=command.at("folderId").get_ref<const std::string&>();
        const auto& name=command.at("name").get_ref<const std::string&>();
        if (!renameableFolderId(id) || !validFolderName(name)) throw E_INVALIDARG;
        auto& customFolders=state.at("customFolders");
        if (customFolders.contains(id)) customFolders[id]=name;
        else {
            auto& names=state.at("folderNames");
            if (!names.contains(id) && names.size()>=2*folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            names[id]=name;
        }
    } else if (action=="objectEditor.galleryDeleteFolder") {
        const auto& id=command.at("folderId").get_ref<const std::string&>();
        if (!renameableFolderId(id) || folderDeleted(state,id)) throw E_ACCESSDENIED;
        if (!state.at("customFolders").erase(id)) {
            auto& deleted=state.at("deletedFolders");
            if (deleted.size()>=2*folderLimit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
            deleted[id]=true;
        }
        state.at("folderNames").erase(id);
        std::erase(state.at("folderOrder").get_ref<Json::array_t&>(),Json(id));
        state.at("imageOrder").erase(id);
        auto& placements=state.at("folders");
        for (auto it=placements.begin();it!=placements.end();)
            if (*it==id) it=placements.erase(it);
            else ++it;
    } else if (action=="objectEditor.galleryReorderFolder") {
        auto order=command.at("order");
        if (!order.is_array() || order.size()>2*folderLimit) throw E_INVALIDARG;
        removeFixedFoldersFromOrder(order);
        state["folderOrder"]=std::move(order);
    } else if (const auto placements=command.find("placements");action=="objectEditor.galleryMove" && placements!=command.end()) {
        const auto& folder=command.at("folderId").get_ref<const std::string&>();
        const auto& order=command.at("order");
        if (command.contains("key") || !placements->is_array() || placements->empty() || placements->size()>2*limit ||
            !order.is_array() || order.size()>2*limit || !imageMoveDestination(folder)) throw E_INVALIDARG;
        gallery_scene::ImageKeys moved;
        for (const auto& placement:*placements) {
            const auto& key=entryKey(placement);
            if (!moved.insert(key).second) throw E_INVALIDARG;
            setPlacement(state,key,folder,placement.at("defaultFolder").get_ref<const std::string&>());
        }
        forgetOrder(state,[&](const auto& key) { return moved.contains(key); },false);
        state.at("imageOrder")[folder]=order;
    } else {
        const auto key=entryKey(command);
        auto& favorites=state.at("favorites").get_ref<Json::array_t&>();
        if (action=="objectEditor.galleryFavorite") {
            const auto found=std::find(favorites.begin(),favorites.end(),Json(key));
            const auto enabled=command.at("favorite").get<bool>();
            if (enabled && found==favorites.end()) {
                if (favorites.size()>=2*limit) throw HRESULT_FROM_WIN32(ERROR_NOT_ENOUGH_QUOTA);
                favorites.push_back(key);
            } else if (!enabled && found!=favorites.end()) {
                favorites.erase(found);
                if (auto order=state.at("imageOrder").find("favorites");order!=state.at("imageOrder").end())
                    std::erase(order->get_ref<Json::array_t&>(),Json(key));
            }
        } else {
            const auto& folder=command.at("folderId").get_ref<const std::string&>();
            if (folder!="favorites") placeInFolder(state,key,folder,command.at("defaultFolder").get_ref<const std::string&>());
            if (const auto order=command.find("order");order!=command.end()) {
                if (!order->is_array() || order->size()>2*limit || !asset_gallery::folderId(folder) ||
                    (folder=="favorites" && std::find(favorites.begin(),favorites.end(),Json(key))==favorites.end()))
                    throw E_INVALIDARG;
                if (const auto exchange=command.find("exchange");exchange!=command.end()) {
                    const auto otherKey=entryKey(*exchange);
                    const auto& otherFolder=exchange->at("folderId").get_ref<const std::string&>();
                    const auto& otherOrder=exchange->at("order");
                    if (folder=="favorites" || otherFolder==folder || otherKey==key ||
                        !otherOrder.is_array() || otherOrder.size()>2*limit) throw E_INVALIDARG;
                    placeInFolder(state,otherKey,otherFolder,exchange->at("defaultFolder").get_ref<const std::string&>());
                    state.at("imageOrder")[otherFolder]=otherOrder;
                }
                state.at("imageOrder")[folder]=*order;
            } else if (folder=="favorites" || action=="objectEditor.galleryReorderImage") throw E_ACCESSDENIED;
        }
    }
}

// Deletion retires the archive together with any changed scene bindings.
inline Json mutate(const Path& root,const Json& command,ProbeState& scene,bool& sceneChanged,const Json* latestLayout=nullptr) {
    const auto& action=command.at("action").get_ref<const std::string&>();
    if (!activeProfileTransaction() || !isMutation(action)) throw E_INVALIDARG;
    const auto& asset=command.at("assetId").get_ref<const std::string&>();
    auto state=read(root,asset);
    if (latestLayout) mergeLayout(state,*latestLayout);
    if (isLayoutMutation(action)) {
        applyLayout(state,command);
        write(root,asset,state);
        return state;
    }
    const auto removed=deleteKeys(command);
    auto items=custom_resources::list(root);
    const auto retired=std::erase_if(items,[&](const auto& item) {
        if (item.type!="image" || !removed.contains(custom_resources::imageKey(item))) return false;
        activeProfileTransaction()->retirePath(item.payload);
        state.at("images").erase(resource_layers::text(item.payload.stem()));
        return true;
    });
    if (retired!=removed.size()) throw E_ACCESSDENIED;
    custom_resources::writeIndex(root,items);
    for (const auto& key:removed) state.at("folders").erase(key);
    const auto retiredKey=[&](const std::string& key) { return removed.contains(key); };
    std::erase_if(state.at("favorites").get_ref<Json::array_t&>(),[&](const Json& key) {
        return key.is_string() && retiredKey(key.get_ref<const std::string&>());
    });
    forgetOrder(state,retiredKey,true);
    sceneChanged=gallery_scene::deleteImages(scene,currentOwner,removed);
    write(root,asset,state);
    return state;
}
}
