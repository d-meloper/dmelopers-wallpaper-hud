#pragma once

#include "resource_layer_storage.hpp"
#include "native/domains/rendering/text_runtime.hpp"

namespace hud::custom_resources {
using resource_layers::Json;
using resource_layers::Path;
using resource_layers::require;

inline constexpr std::size_t limit=4096;
inline constexpr std::size_t folderLimit=64;

struct Input {
    std::string packagePath,type,name,sha256,runtimeFile;
    Path payload;
    bool favorite{};
    std::string folderId,folderName;
};

struct Entry {
    std::string type,name,sha256,runtimeFile;
    Path path,payload;
};

using Bindings=std::map<std::string,Entry>;

inline Path directory(const Path& root) {
    return resource_layers::child(root,"asset-resources/custom");
}
inline Path imageLayoutPath(const Path& root) { return directory(root)/L"image-gallery.json"; }
inline Json emptyImageLayout() {
    return {{"format","WallpaperHUD.ObjectEditorImageLayout"},{"version",1},
        {"folders",Json::object()},{"favorites",Json::array()},{"customFolders",Json::object()},
        {"folderNames",Json::object()},{"folderOrder",Json::array()},{"imageOrder",Json::object()},
        {"deletedFolders",Json::object()}};
}
inline Json readImageLayout(const Path& root) {
    auto layout=resource_layers::read(imageLayoutPath(root),emptyImageLayout());
    require(layout.value("format",std::string{})=="WallpaperHUD.ObjectEditorImageLayout" && layout.value("version",0)==1);
    if (!layout.contains("deletedFolders")) layout["deletedFolders"]=Json::object();
    const auto empty=emptyImageLayout();
    for (const auto& [field,initial]:empty.items()) {
        if (field=="version" || field=="format") continue;
        const auto it=layout.find(field);
        require(it!=layout.end() && it->type()==initial.type());
    }
    require(layout.at("folders").size()<=2*limit && layout.at("favorites").size()<=2*limit &&
        layout.at("customFolders").size()<=folderLimit && layout.at("folderNames").size()<=2*folderLimit &&
        layout.at("folderOrder").size()<=2*folderLimit && layout.at("imageOrder").size()<=2*folderLimit &&
        layout.at("deletedFolders").size()<=2*folderLimit);
    for (const auto& removed:layout.at("deletedFolders")) require(removed==true);
    for (const auto& order:layout.at("imageOrder"))
        require(order.is_array() && order.size()<=2*limit);
    return layout;
}

inline std::string_view typeDirectory(std::string_view type) {
    if (type=="image") return "images";
    if (type=="audio") return "audio";
    if (type=="font") return "fonts";
    throw E_INVALIDARG;
}

inline bool validName(std::string_view name) {
    const auto value=profile_detail::path(std::string(name)).wstring();
    return !value.empty() && value!=L"." && value!=L".." && value.size()<=255 &&
        value.find_first_of(L"<>:\"/\\|?*") == value.npos &&
        std::ranges::none_of(value,[](wchar_t c){return c<L' ';}) &&
        value.back()!=L' ' && value.back()!=L'.';
}

inline std::string runtimeKey(const std::string& type,const std::string& filename,const std::string& sha256) {
    const auto file=profile_detail::path(filename);
    require(file==file.filename() && !file.empty() && resource_layers::hash(sha256));
    const auto key=resource_layers::text(file.stem());
    const auto extension=file.extension();
    require(resource_layers::hash(key));
    if (type=="image") require(extension==L".whasset");
    else if (type=="audio") require(validAudioResourceFileName(file.wstring()) && key==sha256);
    else if (type=="font") require(key==sha256 && (extension==L".ttf" || extension==L".otf" || extension==L".ttc" || extension==L".otc"));
    else throw E_INVALIDARG;
    return key;
}

inline Entry entry(const Path& root,const std::string& type,const std::string& name,
    const std::string& sha256,const std::string& runtimeFile) {
    static_cast<void>(runtimeKey(type,runtimeFile,sha256));
    require(validName(name));
    const auto relative=std::string(typeDirectory(type))+"/"+runtimeFile;
    return {type,name,sha256,runtimeFile,resource_layers::child(root,relative),
        resource_layers::child(directory(root),relative)};
}

inline std::vector<Entry> list(const Path& root) {
    const auto index=resource_layers::read(directory(root)/L"resources.json",
        {{"format","WallpaperHUD.CustomResources"},{"version",1},{"entries",Json::array()}});
    require(index.value("format",std::string{})=="WallpaperHUD.CustomResources" && index.value("version",0)==1 &&
        index.at("entries").is_array() && index.at("entries").size()<=limit);
    std::vector<Entry> result;
    std::set<std::pair<std::string,std::string>> identities,files;
    for (const auto& record:index.at("entries")) {
        auto item=entry(root,record.at("type").get<std::string>(),record.at("name").get<std::string>(),
            record.at("sha256").get<std::string>(),record.at("runtimeFile").get<std::string>());
        require(identities.emplace(item.type,item.sha256).second && files.emplace(item.type,item.runtimeFile).second);
        result.push_back(std::move(item));
    }
    return result;
}

inline void writeIndex(const Path& root,const std::vector<Entry>& items) {
    require(items.size()<=limit);
    Json records=Json::array();
    for (const auto& item:items)
        records.push_back({{"type",item.type},{"name",item.name},{"sha256",item.sha256},{"runtimeFile",item.runtimeFile}});
    resource_layers::write(directory(root)/L"resources.json",
        {{"format","WallpaperHUD.CustomResources"},{"version",1},{"entries",std::move(records)}});
}

inline std::optional<Entry> identify(const Path& root,std::string_view type,const Path& path) {
    if (path.empty() || !path.is_absolute()) return {};
    const auto actual=profile_detail::normalized(path);
    for (auto& item:list(root)) if (item.type==type &&
        (profile_detail::same(item.path,actual) || profile_detail::same(item.payload,actual))) return std::move(item);
    return {};
}

inline std::string imageId(const Entry& item) { return "custom/"+runtimeKey(item.type,item.runtimeFile,item.sha256); }
inline std::string imageKey(const Entry& item) { return "custom:"+imageId(item); }

inline bool sameName(const std::string& lhs,const std::wstring& rhs) {
    const auto left=profile_detail::path(lhs).wstring();
    return CompareStringOrdinal(left.c_str(),static_cast<int>(left.size()),rhs.c_str(),static_cast<int>(rhs.size()),TRUE)==CSTR_EQUAL;
}

inline std::string availableName(const std::vector<Entry>& items,const std::string& type,const std::string& raw) {
    require(validName(raw));
    const auto original=profile_detail::path(raw);
    const auto ext=original.extension().wstring();
    const auto stem=original.stem().wstring();
    const auto used=[&](const std::wstring& candidate) {
        return std::ranges::any_of(items,[&](const auto& item){return item.type==type && sameName(item.name,candidate);});
    };
    if (!used(original.wstring())) return raw;
    for (std::size_t n=2;n<=items.size()+2;++n) {
        const auto suffix=L" "+std::to_wstring(n)+ext;
        require(suffix.size()<255);
        auto base=stem.substr(0,255-suffix.size());
        if (!base.empty() && base.back()>=0xd800 && base.back()<=0xdbff) base.pop_back();
        auto candidate=base+suffix;
        if (!used(candidate)) return profile_detail::utf8(candidate);
    }
    throw E_UNEXPECTED;
}

inline void verifyPayload(const Path& supplied,const Entry& item,std::stop_token stop={}) {
    require(supplied.is_absolute() && supplied.filename()==profile_detail::path(item.runtimeFile));
    const auto actual=profileReadPath(supplied);
    const auto held=leaseAudioAsset(actual);
    require(audioFileHash(actual,stop)==item.sha256);
    if (item.type=="image") require(bool(readImageAsset(actual,stop,0,ImageDecodeIntent::SceneDisplay)));
    else if (item.type=="audio") require(verifyAudioAsset(supplied,item.sha256));
    else require(verifyTextFont(supplied,item.sha256));
}

inline void materialize(const Entry& item,std::stop_token stop={}) {
    const auto target=profileReadPath(item.path);
    if (std::filesystem::is_regular_file(profile_detail::ioPath(target))) {
        // An asset may already have hydrated the same original image under
        // its content key using different managed-container metadata.
        if (item.type=="image") require(bool(readImageAsset(target,stop,0,ImageDecodeIntent::SceneDisplay)));
        else require(audioFileHash(target,stop)==item.sha256);
        return;
    }
    resource_layers::copy(item.payload,item.path,item.sha256,stop);
}

inline bool appendOnce(Json& array,const std::string& value,std::size_t quota=2*limit) {
    require(array.is_array());
    if (std::find(array.begin(),array.end(),Json(value))!=array.end()) return false;
    require(array.size()<quota);
    array.push_back(value);
    return true;
}

inline bool validFolderId(const std::string& id) {
    return !id.empty() && id.size()<=64 && id!="favorites" && id!="custom" &&
        std::ranges::all_of(id,[](char value) {
            return (value>='a' && value<='z') || (value>='0' && value<='9') || value=='-' || value=='_';
        });
}

inline void mergeImageLayout(Json& layout,const Input& input,const Entry& item,bool newImage) {
    if (item.type!="image") return;
    const auto key=imageKey(item);
    if (input.favorite) appendOnce(layout.at("favorites"),key);
    if (!newImage) return;
    auto folder=std::string("custom");
    if (!input.folderId.empty() && input.folderId!="custom") {
        require(validFolderId(input.folderId));
        auto& folders=layout.at("customFolders");
        if (folders.contains(input.folderId)) folder=input.folderId;
        else if (!input.folderName.empty()) {
            require(input.folderName.size()<=256 && input.folderName.find_first_not_of(' ')!=input.folderName.npos &&
                std::ranges::none_of(input.folderName,[](unsigned char value){return value<0x20 || value==0x7f;}) &&
                folders.size()<folderLimit);
            folder=input.folderId;
            folders[folder]=input.folderName;
            appendOnce(layout.at("folderOrder"),folder,2*folderLimit);
        }
    }
    if (folder!="custom") {
        auto& placements=layout.at("folders");
        require(placements.size()<2*limit);
        placements[key]=folder;
    }
    auto& order=layout.at("imageOrder")[folder];
    if (order.is_null()) order=Json::array();
    appendOnce(order,key);
}

inline Bindings prepare(const Path& root,std::span<const Input> inputs,std::stop_token stop,bool publish) {
    if (publish) {
        const auto* transaction=activeProfileTransaction();
        require(transaction && profile_detail::same(transaction->root(),profile_detail::normalized(root)));
    }
    auto items=list(root);
    auto layout=readImageLayout(root);
    const auto initialSize=items.size();
    const auto currentLayout=layout;
    Bindings bindings;
    std::set<Path> planned;
    for (const auto& input:inputs) {
        profileCancellationPoint();
        require(!input.packagePath.empty() && !bindings.contains(input.packagePath));
        auto supplied=entry(root,input.type,input.name,input.sha256,input.runtimeFile);
        verifyPayload(input.payload,supplied,stop);
        const auto previous=std::ranges::find_if(items,[&](const Entry& existing) {
            return existing.type==supplied.type &&
                (existing.sha256==supplied.sha256 || (existing.type=="image" && existing.runtimeFile==supplied.runtimeFile));
        });
        const bool newItem=previous==items.end();
        if (newItem) {
            require(items.size()<limit);
            supplied.name=availableName(items,supplied.type,supplied.name);
            if (publish) resource_layers::copy(input.payload,supplied.payload,supplied.sha256,stop);
            planned.insert(supplied.payload);
            items.push_back(std::move(supplied));
        }
        const auto& chosen=newItem?items.back():*previous;
        if (!newItem && !planned.contains(chosen.payload)) {
            if (std::filesystem::is_regular_file(profile_detail::ioPath(profileReadPath(chosen.payload))))
                verifyPayload(chosen.payload,chosen,stop);
            else {
                require(chosen.sha256==input.sha256 && chosen.runtimeFile==input.runtimeFile);
                if (publish) resource_layers::copy(input.payload,chosen.payload,chosen.sha256,stop);
            }
            planned.insert(chosen.payload);
        }
        if (publish) materialize(chosen,stop);
        mergeImageLayout(layout,input,chosen,newItem);
        bindings.emplace(input.packagePath,chosen);
    }
    if (publish && items.size()!=initialSize) writeIndex(root,items);
    if (publish && layout!=currentLayout) resource_layers::write(imageLayoutPath(root),layout);
    return bindings;
}

inline Bindings plan(const Path& root,std::span<const Input> inputs,std::stop_token stop={}) {
    return prepare(root,inputs,stop,false);
}

inline Bindings merge(const Path& root,std::span<const Input> inputs,std::stop_token stop={}) {
    return prepare(root,inputs,stop,true);
}

inline Input importInput(const std::string& type,const Path& managed,const std::string& originalName,std::stop_token stop) {
    const auto runtimeFile=resource_layers::text(managed.filename());
    return {runtimeFile,type,originalName,audioFileHash(profileReadPath(managed),stop),runtimeFile,managed};
}
inline Entry registerImported(const Path& root,const std::string& type,const Path& managed,
    const std::string& originalName,std::stop_token stop={}) {
    std::unique_ptr<ProfileTransaction> owned;
    if (!activeProfileTransaction()) owned=std::make_unique<ProfileTransaction>(root,"custom-resource-import");
    const auto input=importInput(type,managed,originalName,stop);
    auto result=merge(root,std::span(&input,1),stop).at(input.packagePath);
    if (owned) {owned->prepare();owned->commit();}
    return result;
}
inline TextFont importSelectedTextFont(const Path& root,const TextFont& candidate) {
    const auto source=profile_detail::normalized(candidate.path);
    auto imported=importTextFont(root,candidate);
    const auto managed=profile_detail::normalized(imported.path);
    if (!profile_detail::same(source,managed))
        registerImported(root,"font",managed,resource_layers::text(source.filename()));
    return imported;
}
} // namespace hud::custom_resources

