#pragma once

#include "native/package_zip.hpp"
#include "native/resource_data_codec.hpp"
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace hud::asset_gallery {
inline constexpr char manifestField[]="imageGallery";
inline constexpr char retainedSlotSkinsField[]="retainedSlotSkins";
inline constexpr char linkedObjectImagesField[]="linkedObjectImages";
inline constexpr char linkedPrefabImagesField[]="linkedPrefabImages";
inline constexpr std::size_t maxImages=4096;

struct Folder {
    std::string id,ko,en;
    bool slotOnly{};
    bool includeInDefault{};
    bool useDeclaredOrder{};
    bool localizedNames{};

    bool visibleInDefault() const { return !slotOnly || includeInDefault; }
};
struct LocalizedName {
    std::string ko,en;
};
struct Image {
    std::string id,name,folderId,resourcePath,runtimeFile,sha256;
    std::optional<ImageNineSlice> nineSlice;
    std::string highlightId;
    bool highlightOnly{};
    std::string resourceName;
    std::optional<LocalizedName> labels;
    std::optional<std::size_t> defaultOrder;
    // Exact package members retained for older definitions of this gallery image.
    std::map<std::string,std::string> linkedResources;

    bool isSlotSkin() const { return !highlightId.empty(); }
};

inline const auto& commonFolders() {
    static const std::array folders{
        Folder{"favorites","즐겨찾기","Favorites"},
        Folder{"ui","물방울","Droplets"},
        Folder{"ui-images","UI","UI"},
        Folder{"icons","아이콘","Icons"},
        Folder{"items","소품","Props"},
        Folder{"food","음식","Food"},
        Folder{"tools","도구","Tools"},
        Folder{"furniture","가구","Furniture"},
        Folder{"ground","바닥","Ground"},
        Folder{"nature","자연","Nature"},
        Folder{"buildings","건물","Buildings"},
        Folder{"other","기본","Default"},
        Folder{"custom","불러온 이미지","Imported images"},
    };
    return folders;
}

inline std::string commonCategory(std::string_view id) {
    const auto& folders=commonFolders();
    const auto found=std::ranges::find(folders,id,&Folder::id);
    return found!=folders.end() && id!="favorites" && id!="custom"?found->id:"other";
}
struct Defaults {
    struct RetainedSlotSkin {
        std::string imageId;
        ImageNineSlice nineSlice;
    };
    std::string assetId,hash;
    std::filesystem::path packageRoot;
    std::vector<Folder> folders;
    std::vector<Image> images;
    std::map<std::string,RetainedSlotSkin,std::less<>> retainedSlotSkins;
    struct LinkedImage {
        std::string runtimeFile,imageId;
    };
    std::map<ObjectId,LinkedImage> linkedObjectImages;
    std::map<std::string,LinkedImage,std::less<>> linkedPrefabImages;

    bool hasSlotSkins() const {
        return std::ranges::any_of(folders,&Folder::slotOnly);
    }

    const Image* slotSkin(const std::filesystem::path& path) const {
        const auto file=path.filename().wstring();
        if (file.empty()) return nullptr;
        const auto match=std::ranges::find_if(images,[&](const Image& image) {
            return image.isSlotSkin() && std::equal(file.begin(),file.end(),image.runtimeFile.begin(),image.runtimeFile.end());
        });
        if (match!=images.end()) return &*match;
        const auto* retained=retainedSlotSkin(path);
        return retained?byId(retained->imageId):nullptr;
    }

    const RetainedSlotSkin* retainedSlotSkin(const std::filesystem::path& path) const {
        const auto file=path.filename().u8string();
        const auto match=retainedSlotSkins.find(std::string_view(reinterpret_cast<const char*>(file.data()),file.size()));
        return match==retainedSlotSkins.end()?nullptr:&match->second;
    }

    const Image* byId(std::string_view id) const {
        const auto found=std::ranges::find(images,id,&Image::id);
        return found==images.end()?nullptr:&*found;
    }

    const Image* prefabImage(std::string_view prefabId,const std::filesystem::path& declared,bool slot) const {
        if (slot) return retainedSlotSkin(declared)?slotSkin(declared):nullptr;
        const auto linked=linkedPrefabImages.find(prefabId);
        if (linked!=linkedPrefabImages.end() && declared.filename()==linked->second.runtimeFile)
            return byId(linked->second.imageId);
        return nullptr;
    }

    const ImageNineSlice* nineSliceForImage(const std::filesystem::path& path) const {
        if (path.empty()) return nullptr;
        if (const auto* retained=retainedSlotSkin(path)) return &retained->nineSlice;
        const auto filename=path.filename().wstring();
        for (const auto& image:images)
            if (image.nineSlice && std::equal(filename.begin(),filename.end(),image.runtimeFile.begin(),image.runtimeFile.end()))
                return &*image.nineSlice;
        return nullptr;
    }
};

inline void applyNineSliceDefault(SavedObject& object,const ImageNineSlice* slice,
    const ImageNineSlice* priorSlice,const SavedImage* previous) {
    if (!object.basic.image) return;
    auto& image=*object.basic.image;
    if (slice) {
        if (previous && image.path==previous->path && image.nineSlice!=ImageNineSlice{}) return;
        if (image.pixelGrid || object.custom.clock) throw E_INVALIDARG;
        image.nineSlice=*slice;
    } else if (priorSlice && image.nineSlice==*priorSlice) image.nineSlice={};
}

inline void applyNineSliceDefault(SavedObject& object,const Defaults& defaults,const SavedImage* previous=nullptr) {
    if (!object.basic.image) return;
    applyNineSliceDefault(object,defaults.nineSliceForImage(object.basic.image->path),
        previous?defaults.nineSliceForImage(previous->path):nullptr,previous);
}

inline Defaults emptyDefaults(const std::string& assetId,const std::string& hash) {
    Defaults result;
    result.assetId=assetId;
    result.hash=hash;
    result.folders={{"favorites","즐겨찾기","Favorites"},{"custom","불러온 이미지","Imported images"}};
    return result;
}

inline bool text(const std::string& value,std::size_t maxBytes) {
    return !value.empty() && value.size()<=maxBytes &&
        std::none_of(value.begin(),value.end(),[](unsigned char value){return value<0x20 || value==0x7f;});
}
inline LocalizedName readLabels(const nlohmann::json& labels) {
    if (!labels.is_object() || labels.size()!=2) throw E_INVALIDARG;
    LocalizedName result{labels.at("ko-KR").get<std::string>(),labels.at("en-US").get<std::string>()};
    if (!text(result.ko,256) || !text(result.en,256) ||
        result.ko.find_first_not_of(' ')==result.ko.npos || result.en.find_first_not_of(' ')==result.en.npos)
        throw E_INVALIDARG;
    return result;
}
inline nlohmann::json writeLabels(const LocalizedName& labels) {
    return {{"ko-KR",labels.ko},{"en-US",labels.en}};
}
inline bool folderId(std::string_view value) {
    return !value.empty() && value.size()<=64 &&
        std::all_of(value.begin(),value.end(),[](char value){
            return (value>='a' && value<='z') || (value>='0' && value<='9') || value=='-' || value=='_';
        });
}
inline bool digest(std::string_view value) {
    return value.size()==64 && std::all_of(value.begin(),value.end(),[](char value){
        return (value>='0' && value<='9') || (value>='a' && value<='f');
    });
}
inline bool runtimeImage(std::string_view value) {
    return value.size()==72 && value.ends_with(".whasset") && digest(value.substr(0,64));
}

// The authored and packaged forms use the same ordered layout; only the image
// columns holding the source or managed package path differ.
inline Defaults readLayout(const nlohmann::json& value,bool packaged=false) {
    const bool hasRetainedSlotSkins=packaged && value.contains(retainedSlotSkinsField);
    const bool hasLinkedObjectImages=packaged && value.contains(linkedObjectImagesField);
    const bool hasLinkedPrefabImages=packaged && value.contains(linkedPrefabImagesField);
    if (!value.is_object() ||
        value.size()!=3u+unsigned(hasRetainedSlotSkins)+unsigned(hasLinkedObjectImages)+unsigned(hasLinkedPrefabImages) ||
        !value.at("version").is_number_integer() ||
        value.at("version")!=1) throw E_INVALIDARG;
    const auto& folders=value.at("folders");
    const auto& images=value.at("images");
    if (!folders.is_array() || folders.size()<2 || folders.size()>64 ||
        !images.is_array() || images.size()>maxImages) throw E_INVALIDARG;
    Defaults result;
    std::set<std::string_view> folderIds,imageIds;
    for (const auto& folder:folders) {
        const bool hasLocalizedNames=!packaged && folder.contains("localizedNames");
        if (!folder.is_object() || folder.size()!=3u+unsigned(folder.contains("slotOnly"))+
            unsigned(folder.contains("includeInDefault"))+unsigned(folder.contains("useDeclaredOrder"))+
            unsigned(hasLocalizedNames)) throw E_INVALIDARG;
        const auto& id=folder.at("id").get_ref<const std::string&>();
        const auto& ko=folder.at("ko").get_ref<const std::string&>();
        const auto& en=folder.at("en").get_ref<const std::string&>();
        if (!folderId(id) || !folderIds.insert(id).second || !text(ko,256) || !text(en,256)) throw E_INVALIDARG;
        const bool slotOnly=folder.value("slotOnly",false);
        const bool includeInDefault=folder.value("includeInDefault",false);
        const bool declaredOrder=folder.value("useDeclaredOrder",false);
        const bool localizedNames=hasLocalizedNames && folder.at("localizedNames").get<bool>();
        if (slotOnly && (id=="favorites" || id=="custom" || result.hasSlotSkins())) throw E_INVALIDARG;
        if (includeInDefault && !slotOnly) throw E_INVALIDARG;
        result.folders.push_back({id,ko,en,slotOnly,includeInDefault,declaredOrder,localizedNames});
    }
    if (result.folders.front().id!="favorites" || result.folders.back().id!="custom") throw E_INVALIDARG;
    for (const auto& image:images) {
        const bool hasResourceName=packaged && image.contains("resourceName");
        const bool hasLabels=packaged && image.contains("labels");
        const bool hasSourceSlice=packaged && image.contains("sourceNineSlice");
        if (!image.is_object() || image.size()!=4u+unsigned(image.contains("nineSlice"))+
            unsigned(image.contains("highlightId"))+unsigned(hasResourceName)+unsigned(hasLabels)+
            unsigned(hasSourceSlice)) throw E_INVALIDARG;
        const auto& id=image.at("id").get_ref<const std::string&>();
        const auto& name=image.at("name").get_ref<const std::string&>();
        const auto& folder=image.at("folderId").get_ref<const std::string&>();
        if (!text(id,1024) || !library_detail::safePackageName(id) || id.find('"')!=id.npos || id.starts_with("custom/") ||
            !text(name,256) || !folderIds.contains(folder) || folder=="favorites" || folder=="custom" ||
            !imageIds.insert(id).second) throw E_INVALIDARG;
        std::optional<ImageNineSlice> nineSlice;
        if (const auto slice=image.find("nineSlice");slice!=image.end()) {
            nineSlice=resource_data::readNineSlice(*slice);
            if (!nineSlice->enabled) throw E_INVALIDARG;
        }
        if (hasSourceSlice && (!nineSlice || !resource_data::readNineSlice(image.at("sourceNineSlice")).enabled))
            throw E_INVALIDARG;
        const auto highlightId=image.value("highlightId",std::string{});
        if (image.contains("highlightId") && highlightId.empty()) throw E_INVALIDARG;
        auto resourceName=hasResourceName?image.at("resourceName").get<std::string>():std::string{};
        if (hasResourceName && (!text(resourceName,1024) || !library_detail::safePackageName(resourceName) ||
            resourceName.find_first_of("/<>\"|?*")!=resourceName.npos)) throw E_INVALIDARG;
        const auto group=std::ranges::find(result.folders,folder,&Folder::id);
        const auto order=group->useDeclaredOrder?std::optional(result.images.size()):std::nullopt;
        auto labels=hasLabels?std::optional(readLabels(image.at("labels"))):std::nullopt;
        result.images.push_back({id,name,folder,{},{},{},nineSlice,highlightId,false,std::move(resourceName),std::move(labels),order});
    }
    for (auto& image:result.images) if (image.isSlotSkin()) {
        const auto folder=std::ranges::find(result.folders,image.folderId,&Folder::id);
        const auto pair=std::ranges::find(result.images,image.highlightId,&Image::id);
        if (folder==result.folders.end() || !folder->slotOnly || !image.nineSlice ||
            pair==result.images.end() || pair->folderId!=image.folderId || pair->isSlotSkin() ||
            !pair->nineSlice || pair->highlightOnly) throw E_INVALIDARG;
        pair->highlightOnly=true;
    }
    for (const auto& folder:result.folders) if (folder.slotOnly) {
        unsigned skins=0;
        for (const auto& image:result.images) if (image.folderId==folder.id) {
            if (image.isSlotSkin()) ++skins;
            else if (!image.highlightOnly) throw E_INVALIDARG;
        }
        if (!skins) throw E_INVALIDARG;
    }
    return result;
}

inline Defaults readPackage(const nlohmann::json& manifest) {
    const auto& gallery=manifest.at(manifestField);
    auto result=readLayout(gallery,true);
    result.assetId=manifest.at("assetId").get<std::string>();
    result.hash=manifest.at("hash").get<std::string>();
    const auto& resources=manifest.at("resources");
    if (!resources.is_array()) throw E_INVALIDARG;
    std::map<std::string_view,const nlohmann::json*> descriptors;
    std::map<std::string_view,ImageNineSlice> slices;
    std::set<std::string_view> slotResources;
    for (const auto& resource:resources) {
        const auto& path=resource.at("path").get_ref<const std::string&>();
        if (!descriptors.emplace(path,&resource).second) throw E_INVALIDARG;
    }
    for (std::size_t index=0;index<result.images.size();++index) {
        auto& entry=result.images[index];
        const auto& path=gallery.at("images").at(index).at("resource").get_ref<const std::string&>();
        const auto found=descriptors.find(path);
        if (found==descriptors.end() || found->second->at("kind")!="image") throw E_INVALIDARG;
        entry.resourcePath=path;
        entry.runtimeFile=found->second->at("runtimeFile").get<std::string>();
        entry.sha256=found->second->at("sha256").get<std::string>();
        if (!runtimeImage(entry.runtimeFile) || path!="resources/"+entry.runtimeFile ||
            !digest(entry.sha256)) throw E_INVALIDARG;
        if ((entry.isSlotSkin() || entry.highlightOnly) && !slotResources.insert(entry.runtimeFile).second)
            throw E_INVALIDARG;
        if (entry.nineSlice) {
            const auto [previous,inserted]=slices.emplace(path,*entry.nineSlice);
            if (!inserted && previous->second!=*entry.nineSlice) throw E_INVALIDARG;
        }
    }
    const auto linkResource=[&](const std::string& id,const std::string& runtime) -> const Image& {
        const auto image=std::ranges::find(result.images,id,&Image::id);
        const auto descriptor=descriptors.find("resources/"+runtime);
        if (image==result.images.end() || !runtimeImage(runtime) || descriptor==descriptors.end() ||
            descriptor->second->at("kind")!="image" || descriptor->second->at("runtimeFile")!=runtime)
            throw E_INVALIDARG;
        const auto& hash=descriptor->second->at("sha256").get_ref<const std::string&>();
        if (!digest(hash)) throw E_INVALIDARG;
        if (runtime!=image->runtimeFile) image->linkedResources.emplace(runtime,hash);
        return *image;
    };
    if (const auto retained=gallery.find(retainedSlotSkinsField);retained!=gallery.end()) {
        if (!retained->is_object() || retained->size()>maxImages) throw E_INVALIDARG;
        for (const auto& [runtime,entry]:retained->items()) {
            if (!runtimeImage(runtime) || !entry.is_object() || entry.size()!=2 || slotResources.contains(runtime))
                throw E_INVALIDARG;
            const auto& id=entry.at("imageId").get_ref<const std::string&>();
            const auto slice=resource_data::readNineSlice(entry.at("nineSlice"));
            if (!linkResource(id,runtime).isSlotSkin() || !slice.enabled) throw E_INVALIDARG;
            result.retainedSlotSkins.emplace(runtime,Defaults::RetainedSlotSkin{id,slice});
        }
    }
    const auto readLinks=[&](const char* field,auto add) {
        const auto linked=gallery.find(field);
        if (linked==gallery.end()) return;
        if (!linked->is_object() || linked->size()>stateLimits::objects) throw E_INVALIDARG;
        for (const auto& [key,entry]:linked->items()) {
            if (!entry.is_object() || entry.size()!=2) throw E_INVALIDARG;
            const auto& runtime=entry.at("runtimeFile").get_ref<const std::string&>();
            const auto& id=entry.at("imageId").get_ref<const std::string&>();
            linkResource(id,runtime);
            add(key,Defaults::LinkedImage{runtime,id});
        }
    };
    readLinks(linkedObjectImagesField,[&](const std::string& key,Defaults::LinkedImage image) {
        ObjectId object{};
        const auto [end,error]=std::from_chars(key.data(),key.data()+key.size(),object);
        if (error!=std::errc{} || end!=key.data()+key.size() || !object || key!=std::to_string(object)) throw E_INVALIDARG;
        result.linkedObjectImages.emplace(object,std::move(image));
    });
    readLinks(linkedPrefabImagesField,[&](const std::string& key,Defaults::LinkedImage image) {
        if (key.empty() || key.size()>128 || !std::ranges::all_of(key,[](char c) {
            return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
        })) throw E_INVALIDARG;
        result.linkedPrefabImages.emplace(key,std::move(image));
    });
    return result;
}
} // namespace hud::asset_gallery
