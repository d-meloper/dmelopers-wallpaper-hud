#pragma once
#include "native/domains/editor/object_editor_png.hpp"
#include "gallery_profile.hpp"
#include "native/domains/assets/asset_gallery_defaults.hpp"
#include "native/domains/assets/asset_resource_repository.hpp"
#include "native/domains/assets/builtin_asset_identity.hpp"
#include "native/domains/rendering/image_resample.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace hud::object_editor_gallery {
using Path=std::filesystem::path;
using Json=nlohmann::json;
inline constexpr unsigned thumbnailEdge=160;
inline constexpr ULONG thumbnailPngLimit=128*1024;

enum class Source { ExactPackage, Repository, Imported };

struct Entry {
    Path path, root;
    std::filesystem::file_time_type changed;
    std::uintmax_t bytes{};
    std::string key, name, defaultFolder, runtimeFile, sha256;
    std::string assetId,assetName;
    std::optional<ImageNineSlice> nineSlice;
    Source source{};
    std::optional<asset_gallery::LocalizedName> labels;
    std::vector<Path> linkedImages;

    bool imported() const { return source==Source::Imported; }
};

inline bool imageExtension(const Path& path) {
    const auto extension=path.extension().wstring();
    return _wcsicmp(extension.c_str(),L".png")==0 || _wcsicmp(extension.c_str(),L".jpg")==0 ||
        _wcsicmp(extension.c_str(),L".jpeg")==0 || _wcsicmp(extension.c_str(),L".bmp")==0 ||
        _wcsicmp(extension.c_str(),L".gif")==0;
}
inline void checkStop(std::stop_token stop) {
    if (stop.stop_requested()) throw HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

struct CatalogFileStamp {
    bool present{};
    std::array<DWORD,7> identity{};
    bool operator==(const CatalogFileStamp&) const=default;
};
using CatalogSources=std::array<CatalogFileStamp,3>;

inline std::optional<CatalogSources> catalogSources(const Path& profile) {
    const std::array paths{asset_resource_repository::indexPath(profile),
        custom_resources::directory(profile)/L"resources.json",custom_resources::imageLayoutPath(profile)};
    CatalogSources stamps{};
    for (std::size_t i=0;i<paths.size();++i) {
        const auto file=CreateFileW(profile_detail::ioPath(paths[i]).c_str(),FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if (file==INVALID_HANDLE_VALUE) {
            const auto error=GetLastError();
            if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) continue;
            return std::nullopt;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        const auto readable=GetFileInformationByHandle(file,&info);
        CloseHandle(file);
        if (!readable || (info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))
            return std::nullopt;
        stamps[i]={true,{info.dwVolumeSerialNumber,info.nFileIndexHigh,info.nFileIndexLow,info.nFileSizeHigh,
            info.nFileSizeLow,info.ftLastWriteTime.dwHighDateTime,info.ftLastWriteTime.dwLowDateTime}};
    }
    return stamps;
}

template<class Range,class Key>
inline void applyOrder(Range& range,const Json& order,Key key) {
    if (order.empty() || range.size()<2) return;
    std::map<std::string_view,std::size_t> ranks;
    for (const auto& id:order)
        if (id.is_string()) ranks.try_emplace(id.get_ref<const std::string&>(),ranks.size());
    const auto rank=[&](const auto& item) {
        const auto found=ranks.find(key(item));
        return found==ranks.end()?ranks.size():found->second;
    };
    std::stable_sort(range.begin(),range.end(),[&](const auto& a,const auto& b){return rank(a)<rank(b);});
}
struct Catalog {
    std::shared_ptr<const asset_gallery::Defaults> defaults;
    std::vector<Entry> entries;
    std::vector<asset_gallery::Folder> commonFolders;
    Json personal;
    bool slotOnly{};
    std::optional<CatalogSources> sources;

    bool reusableFor(const asset_gallery::Defaults& next,bool slots,const Path& profile) const {
        if (slotOnly!=slots) return false;
        if (slotOnly) return defaults->assetId==next.assetId && defaults->hash==next.hash &&
            profile_detail::same(defaults->packageRoot,next.packageRoot);
        return sources && sources==catalogSources(profile);
    }

    const Entry* find(std::string_view id) const {
        if (id.empty() || id.size()>10 || (id.size()>1 && id.front()=='0')) return nullptr;
        std::size_t index{};
        const auto end=id.data()+id.size();
        const auto parsed=std::from_chars(id.data(),end,index);
        if (parsed.ec!=std::errc{} || parsed.ptr!=end || index>=entries.size() || entries[index].key.empty()) return nullptr;
        return &entries[index];
    }
    std::optional<std::string> idForKey(std::string_view key) const {
        for (std::size_t index=0;index<entries.size();++index)
            if (entries[index].key==key) return std::to_string(index);
        return {};
    }
    std::optional<std::string> idForRuntime(const Path& image,std::string_view sourceAsset={}) const {
        if (image.empty()) return {};
        std::optional<std::size_t> match,exact,linked;
        bool ambiguous=false,ambiguousExact=false,ambiguousLink=false;
        auto file=profile_detail::utf8(image.filename().wstring());
        std::ranges::transform(file,file.begin(),[](char c){return c>='A' && c<='Z'?static_cast<char>(c+'a'-'A'):c;});
        const auto member=profile_detail::utf8(image.parent_path().filename().wstring());
        const bool exactMember=asset_gallery::digest(member);
        for (std::size_t index=0;index<entries.size();++index) {
            const auto& entry=entries[index];
            if (entry.key.empty() || entry.imported() || (!sourceAsset.empty() && entry.assetId!=sourceAsset)) continue;
            if (entry.runtimeFile!=file || (exactMember && entry.sha256!=member)) {
                if (exactMember && std::ranges::any_of(entry.linkedImages,[&](const Path& prior) {
                    return profile_detail::same(image,prior);
                })) {
                    ambiguousLink=linked.has_value();
                    linked=index;
                }
                continue;
            }
            ambiguous=ambiguous || match.has_value();
            match=index;
            if (entry.assetId!=defaults->assetId) continue;
            ambiguousExact=ambiguousExact || exact.has_value();
            exact=index;
        }
        if (exact && !ambiguousExact) return std::to_string(*exact);
        if (!match && linked && !ambiguousLink) return std::to_string(*linked);
        return match && !ambiguous?std::optional(std::to_string(*match)):std::nullopt;
    }
    bool hasFolder(const std::string& id) const {
        return !gallery_profile::folderDeleted(personal,id) && (personal.at("customFolders").contains(id) ||
            std::ranges::find(commonFolders,id,&asset_gallery::Folder::id)!=commonFolders.end());
    }
    bool canMoveTo(const std::string& id) const {
        return gallery_profile::imageMoveDestination(id) && hasFolder(id);
    }
    bool canRename(const std::string& id) const {
        return gallery_profile::renameableFolderId(id) && hasFolder(id);
    }
    std::vector<std::string> orderedMovableFolderIds() const {
        std::vector<std::string> ids;
        for (const auto& folder:commonFolders)
            if (!gallery_profile::fixedFolderId(folder.id) && !gallery_profile::folderDeleted(personal,folder.id)) ids.push_back(folder.id);
        for (const auto& [id,_]:personal.at("customFolders").items())
            if (!gallery_profile::fixedFolderId(id) && !gallery_profile::folderDeleted(personal,id) &&
                std::ranges::find(ids,id)==ids.end()) ids.push_back(id);
        applyOrder(ids,personal.at("folderOrder"),[](const auto& id)->std::string_view{return id;});
        return ids;
    }
    bool isFavorite(const std::string& key) const {
        const auto& favorites=personal.at("favorites");
        return std::ranges::any_of(favorites,[&](const Json& item){return item==key;});
    }
    std::set<std::string_view> favoriteKeys() const {
        std::set<std::string_view> stars;
        for (const auto& key:personal.at("favorites"))
            if (key.is_string()) stars.emplace(key.get_ref<const std::string&>());
        return stars;
    }
    std::string folderFor(const Entry& entry) const {
        const auto placed=personal.at("folders").value(entry.key,entry.defaultFolder);
        if (placed!=entry.defaultFolder && placed!="favorites" && hasFolder(placed)) return placed;
        return gallery_profile::folderDeleted(personal,entry.defaultFolder)?gallery_profile::fallbackFolder:entry.defaultFolder;
    }
    std::vector<std::string> orderedImageKeys(const std::string& folder) const {
        const auto stars=folder=="favorites"?favoriteKeys():std::set<std::string_view>{};
        std::vector<std::string> keys;
        for (const auto& entry:entries)
            if (!entry.key.empty() && (folder=="favorites"?stars.contains(entry.key):folderFor(entry)==folder))
                keys.push_back(entry.key);
        const auto& orders=personal.at("imageOrder");
        if (const auto order=orders.find(folder);order!=orders.end())
            applyOrder(keys,*order,[](const auto& id)->std::string_view{return id;});
        return keys;
    }
    Json projection() const {
        auto result=Json::array();
        if (slotOnly) {
            const auto folder=std::ranges::find_if(defaults->folders,&asset_gallery::Folder::slotOnly);
            if (folder==defaults->folders.end()) return result;
            auto rows=Json::array();
            for (std::size_t index=0;index<entries.size();++index) {
                const auto& entry=entries[index];
                Json row={{"id",std::to_string(index)},{"thumbnailKey",entry.sha256},{"name",entry.name},{"folderId",folder->id},
                    {"favorite",false},{"canDelete",false}};
                if (entry.labels) row["label"]=asset_gallery::writeLabels(*entry.labels);
                rows.push_back(std::move(row));
            }
            result.push_back({{"id",folder->id},{"label",{{"ko-KR",folder->ko},{"en-US",folder->en}}},
                {"canRename",false},{"canReorder",false},{"acceptsImages",false},{"entries",std::move(rows)}});
            return result;
        }
        std::map<std::string,std::size_t> destinations;
        auto ids=orderedMovableFolderIds();
        ids.insert(ids.begin(),"favorites");
        if (!personal.at("deletedFolders").empty() && std::ranges::any_of(entries,[&](const Entry& entry) {
            return !entry.key.empty() && folderFor(entry)==gallery_profile::fallbackFolder;
        })) ids.emplace_back(gallery_profile::fallbackFolder);
        ids.push_back("custom");
        static const asset_gallery::Folder unfiled{gallery_profile::fallbackFolder,"미분류","Unfiled"};
        for (const auto& id:ids) {
            const auto found=std::ranges::find(commonFolders,id,&asset_gallery::Folder::id);
            const auto* folder=found!=commonFolders.end()?&*found:id==unfiled.id?&unfiled:nullptr;
            const auto& names=personal.at("folderNames");
            const auto name=names.find(id);
            const auto ko=name!=names.end()?name->get<std::string>():
                folder?folder->ko:personal.at("customFolders").at(id).get<std::string>();
            const auto en=name!=names.end() || !folder?ko:folder->en;
            destinations.emplace(id,result.size());
            result.push_back({{"id",id},{"label",{{"ko-KR",ko},{"en-US",en}}},
                {"canRename",gallery_profile::renameableFolderId(id)},
                {"canReorder",!gallery_profile::fixedFolderId(id)},
                {"userCreated",personal.at("customFolders").contains(id)},
                {"acceptsImages",gallery_profile::imageMoveDestination(id)},{"entries",Json::array()}});
        }
        const auto favoriteFolder=destinations.find("favorites");
        const auto stars=favoriteKeys();
        for (std::size_t index=0;index<entries.size();++index) {
            const auto& entry=entries[index];
            if (entry.key.empty()) continue;
            const auto actual=folderFor(entry);
            const auto folder=destinations.find(actual);
            if (folder==destinations.end()) continue;
            const bool favorite=stars.contains(entry.key);
            Json row={{"id",std::to_string(index)},{"thumbnailKey",entry.sha256},{"name",entry.name},{"favoriteKey",entry.key},
                {"canDelete",entry.imported()},{"imported",entry.imported()},{"folderId",actual},{"favorite",favorite}};
            if (entry.labels) row["label"]=asset_gallery::writeLabels(*entry.labels);
            if (!entry.imported()) {
                row["sourceAssetId"]=entry.assetId;
                row["sourceAssetName"]=entry.assetName;
                if (builtin_asset::isId(entry.assetId)) row["sourceAssetBuiltin"]=true;
            }
            result[folder->second]["entries"].push_back(row);
            if (favorite && favoriteFolder!=destinations.end()) result[favoriteFolder->second]["entries"].push_back(std::move(row));
        }
        const auto& orders=personal.at("imageOrder");
        for (auto& folder:result)
            if (const auto order=orders.find(folder.at("id").get_ref<const std::string&>());order!=orders.end())
                applyOrder(folder.at("entries").get_ref<Json::array_t&>(),*order,[](const Json& row)->std::string_view {
                    return row.at("favoriteKey").get_ref<const std::string&>();
                });
        return result;
    }
    void applyPersonal(Json state,const gallery_scene::ImageKeys& removed={}) {
        personal=std::move(state);
        if (!removed.empty()) for (auto& entry:entries) if (removed.contains(entry.key)) entry.key.clear();
    }
    void applyPersonal(Json state,std::string_view removed) {
        applyPersonal(std::move(state),gallery_scene::ImageKeys{std::string(removed)});
    }
};

inline Catalog scan(std::shared_ptr<const asset_gallery::Defaults> defaults,const Path& profile,
    const Json& legacyFavorites,std::stop_token stop,bool slotOnly=false) {
    if (!defaults) throw E_INVALIDARG;
    Catalog catalog;catalog.defaults=std::move(defaults);catalog.slotOnly=slotOnly;
    const auto& asset=catalog.defaults->assetId;
    const auto add=[&](const Path& root,Path path,std::string key,std::string name,
        std::string folder,std::string runtimeFile,std::string sha256,std::string assetId,std::string assetName,
        std::optional<ImageNineSlice> nineSlice,Source source,std::optional<asset_gallery::LocalizedName> labels={},
        std::vector<Path> linkedImages={}) {
        checkStop(stop);
        profile_detail::ordinaryPath(root,path);
        const auto io=profile_detail::ioPath(path);
        std::error_code error;
        if (!std::filesystem::is_regular_file(io,error)) return;
        const auto bytes=std::filesystem::file_size(io,error);
        if (error || !bytes) return;
        const auto changed=std::filesystem::last_write_time(io,error);
        if (error) return;
        catalog.entries.push_back({std::move(path),root,changed,bytes,std::move(key),std::move(name),
            std::move(folder),std::move(runtimeFile),std::move(sha256),std::move(assetId),std::move(assetName),nineSlice,source,
            std::move(labels),std::move(linkedImages)});
    };
    if (slotOnly) {
        for (const auto& item:catalog.defaults->images) {
            if (!item.isSlotSkin()) continue;
            const auto& root=catalog.defaults->packageRoot;
            std::vector<Path> linked;
            for (const auto& [file,digest]:item.linkedResources)
                linked.push_back(asset_resource_paths::retainedImagePath(profile,file,digest));
            add(root,resource_layers::child(root,item.resourcePath),gallery_profile::qualify(asset,item.id),
                item.name,item.folderId,item.runtimeFile,item.sha256,asset,{},item.nineSlice,Source::ExactPackage,item.labels,
                std::move(linked));
        }
        return catalog;
    }
    const auto sources=catalogSources(profile);
    catalog.personal=gallery_profile::open(profile,gallery_profile::currentOwner,legacyFavorites,stop);
    std::set<std::string> categories;
    const auto repository=asset_resource_repository::list(profile);
    const auto showInDefault=[](const asset_resource_repository::Entry& image) {
        // Older Sponge packages opted these slot skins into the general gallery.
        constexpr std::string_view spongeAssetId="a2af8693-a441-4d3c-978b-39533db744b1";
        return image.kind=="image" && image.galleryVisible &&
            !(image.assetId==spongeAssetId && image.categoryId=="ui" && image.galleryImageId.starts_with("images/bubbles/"));
    };
    using OrderedFolder=std::pair<std::string_view,std::string_view>;
    std::map<OrderedFolder,std::vector<const asset_resource_repository::Entry*>> defaultOrder;
    for (const auto& image:repository)
        if (showInDefault(image) && image.galleryOrder) defaultOrder[{image.assetId,image.categoryId}].push_back(&image);
    for (auto& [_,images]:defaultOrder)
        std::ranges::stable_sort(images,{},[](const auto* image) { return *image->galleryOrder; });
    const auto addSuppliedImage=[&](const asset_resource_repository::Entry& image) {
        auto category=asset_gallery::commonCategory(image.categoryId);
        categories.insert(category);
        auto imageId=image.galleryImageId.empty()?image.normalizedName:image.galleryImageId;
        add(profile,image.path,gallery_profile::qualify(image.assetId,imageId),
            image.galleryName.empty()?image.name:image.galleryName,std::move(category),
            profile_detail::utf8(image.path.filename().wstring()),image.sha256,image.assetId,image.assetName,
            image.nineSlice,Source::Repository,image.galleryLabels,image.linkedImages);
    };
    for (const auto& image:repository) {
        if (!showInDefault(image)) continue;
        if (image.galleryOrder) {
            // Keep each opt-in source folder together at its previous catalog position.
            auto& ordered=defaultOrder.at({image.assetId,image.categoryId});
            for (const auto* row:ordered) addSuppliedImage(*row);
            ordered.clear();
        } else addSuppliedImage(image);
    }
    for (const auto& [_,id]:catalog.personal.at("folders").items())
        if (id.is_string()) categories.insert(id.get_ref<const std::string&>());
    for (const auto& id:catalog.personal.at("folderOrder"))
        if (id.is_string()) categories.insert(id.get_ref<const std::string&>());
    for (const auto& [id,_]:catalog.personal.at("folderNames").items()) categories.insert(id);
    for (const auto& [id,_]:catalog.personal.at("imageOrder").items()) categories.insert(id);
    const auto directory=gallery_profile::directory(profile,gallery_profile::currentOwner);
    const auto start=catalog.entries.size();
    for (const auto& [hash,item]:catalog.personal.at("images").items()) {
        if (!resource_layers::hash(hash)) continue;
        const auto name=profile_detail::path(item.at("name").get_ref<const std::string&>());
        const auto& id=item.at("id").get_ref<const std::string&>();
        if (name.empty() || name!=name.filename() || !id.starts_with("custom/")) continue;
        const auto runtimeFile=hash+".whasset";
        add(directory,resource_layers::child(directory,"images/"+runtimeFile),
            gallery_profile::qualify(gallery_profile::currentOwner,id),profile_detail::utf8(name.stem().wstring()),
            "custom",runtimeFile,hash,gallery_profile::currentOwner,{},std::nullopt,Source::Imported);
    }
    // Old ordering and favorites can outlive their default image rows.
    const auto& personalFolders=catalog.personal.at("folders");
    if (categories.contains("ui") && std::ranges::none_of(catalog.entries,[&](const Entry& entry) {
        return entry.defaultFolder=="ui" || personalFolders.value(entry.key,entry.defaultFolder)=="ui";
    })) categories.erase("ui");
    for (const auto& folder:asset_gallery::commonFolders()) {
        const bool used=categories.erase(folder.id)!=0;
        if (gallery_profile::fixedFolderId(folder.id) || used) catalog.commonFolders.push_back(folder);
    }
    // Keep pre-existing personal destinations from packages that used their own folder IDs.
    for (const auto& id:categories)
        if (gallery_profile::renameableFolderId(id) && !catalog.personal.at("customFolders").contains(id))
            catalog.commonFolders.push_back({id,id,id});
    std::sort(catalog.entries.begin()+start,catalog.entries.end(),[](const Entry& a,const Entry& b) {
        const auto left=profile_detail::path(a.name).wstring(),right=profile_detail::path(b.name).wstring();
        const auto order=CompareStringOrdinal(left.c_str(),-1,right.c_str(),-1,TRUE);
        return order==CSTR_EQUAL?a.key<b.key:order==CSTR_LESS_THAN;
    });
    // No cache hit may use a catalog assembled across different published registries.
    if (sources && sources==catalogSources(profile)) catalog.sources=sources;
    return catalog;
}

inline void verifySource(const Entry& entry) {
    if (entry.source==Source::Repository) {
        if (!asset_resource_paths::retainedImageCacheKey(entry.root,entry.path)) throw E_ACCESSDENIED;
    } else {
        profile_detail::ordinaryPath(entry.root,entry.path);
        const auto required=entry.root/(entry.source==Source::ExactPackage?L"resources":L"images");
        if (!managedImageKey(required,entry.path)) throw E_ACCESSDENIED;
    }
    const auto file=profile_detail::ioPath(entry.path);
    if (!std::filesystem::is_regular_file(file) || std::filesystem::file_size(file)!=entry.bytes ||
        std::filesystem::last_write_time(file)!=entry.changed)
        throw HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
}

struct Thumbnail {
    std::string source;
    unsigned sourceWidth{},sourceHeight{};
};

inline Thumbnail thumbnail(const Entry& entry,std::stop_token stop,
    Microsoft::WRL::ComPtr<IWICImagingFactory>& factory) {
    using Microsoft::WRL::ComPtr;
    const auto checked=[](HRESULT hr) { if (FAILED(hr)) throw hr; };
    checkStop(stop);
    verifySource(entry);
    if (!factory) checked(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)));
    const auto image=readImageAsset(entry.path,stop);
    const auto scale=std::min(1.0,double(thumbnailEdge)/std::max(image->width,image->height));
    const auto width=std::max(1u,static_cast<unsigned>(std::lround(image->width*scale)));
    const auto height=std::max(1u,static_cast<unsigned>(std::lround(image->height*scale)));
    std::vector<std::uint8_t> pixels;
    checked(imageRasterPixels(*image,0,width,height,static_cast<float>(width)/image->width,
        static_cast<float>(height)/image->height,ImageFilterMode::Nearest,pixels));
    checkStop(stop);
    ComPtr<IWICBitmap> bitmap;
    checked(factory->CreateBitmapFromMemory(width,height,GUID_WICPixelFormat32bppPBGRA,width*4,
        static_cast<UINT>(pixels.size()),pixels.data(),&bitmap));
    auto data=encodeObjectEditorPng(*factory.Get(),*bitmap.Get(),thumbnailPngLimit);
    verifySource(entry);
    return {std::move(data),image->width,image->height};
}
}
