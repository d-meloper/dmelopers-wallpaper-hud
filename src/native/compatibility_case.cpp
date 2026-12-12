#include "compatibility_case.hpp"
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/builtin_asset_identity.hpp"
#include "content/content_contract.hpp"
#include "favorites.hpp"
#include "image.hpp"
#include "native/domains/assets/library_service.hpp"
#include "profile_transaction.hpp"
#include "package_zip.hpp"
#include "resource.h"
#include "runtime_lock.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/persistence/state_identity.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "user_profile_paths.hpp"
#include "hud_build_info.hpp"
#include <windows.h>
#include <objbase.h>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
#error Compatibility cases must run in the actual USER candidate.
#endif

namespace hud {
namespace {
using Json=nlohmann::json;
using Path=std::filesystem::path;
constexpr std::uintmax_t maxJsonBytes=64*1024*1024;

void require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void checked(HRESULT value) { if (FAILED(value)) throw value; }
std::string text(const Path& path) { return profile_detail::utf8(path.wstring()); }
Json readJson(const Path& path) {
    require(std::filesystem::file_size(profile_detail::ioPath(path))<=maxJsonBytes,"Compatibility JSON exceeds its bounded size.");
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    require(bool(input),"Cannot open compatibility JSON."); return Json::parse(input);
}
void writeJson(const Path& path,const Json& value,bool fresh=false) {
    const auto bytes=value.dump(2);
    require(bytes.size()<=maxJsonBytes,"Compatibility report exceeds its bounded size.");
    const auto file=CreateFileW(profile_detail::ioPath(path).c_str(),GENERIC_WRITE,0,nullptr,
        fresh?CREATE_NEW:CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (file==INVALID_HANDLE_VALUE) throw HRESULT_FROM_WIN32(GetLastError());
    DWORD written{};
    const bool success=WriteFile(file,bytes.data(),static_cast<DWORD>(bytes.size()),&written,nullptr) &&
        written==bytes.size() && FlushFileBuffers(file);
    const auto error=success?ERROR_SUCCESS:GetLastError(); CloseHandle(file);
    if (!success) throw HRESULT_FROM_WIN32(error?error:ERROR_WRITE_FAULT);
}
Path absolutePath(const Json& value,const char* field) {
    require(value.contains(field) && value.at(field).is_string(),"Compatibility case is missing a path.");
    const auto path=profile_detail::path(value.at(field).get<std::string>());
    require(path.is_absolute(),"Compatibility paths must be absolute."); return profile_detail::normalized(path);
}
Path executablePath() {
    std::wstring buffer(32768,L'\0'); const auto size=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
    if (!size || size>=buffer.size()) throw HRESULT_FROM_WIN32(GetLastError()); buffer.resize(size); return Path(buffer);
}
void normalizeProfilePath(Json& value,const Path& root) {
    if (value.is_string()) {
        const auto input=value.get<std::string>();
        if (input.empty()) return;
        const auto supplied=profile_detail::path(input);
        if (!supplied.is_absolute()) return;
        const auto path=profile_detail::normalized(supplied);
        if (!profile_detail::within(root,path)) return;
        auto at=path.begin();for (auto part=root.begin();part!=root.end();++part) ++at;
        Path relative;for (;at!=path.end();++at) relative/=*at;
        value=std::string("$PROFILE/")+profile_detail::utf8(relative.generic_wstring());
    }
}
void normalizeProfilePaths(Json& value,const Path& root) {
    if (value.is_array()) for (auto& entry:value) normalizeProfilePaths(entry,root);
    else if (value.is_object()) {
        const auto kind=value.value("kind",Json());
        const bool fileControl=kind=="imageFile" || kind=="launchTargetFile" || kind=="launchTarget";
        for (auto& entry:value.items()) {
            const auto& key=entry.key();
            const bool pathField=key=="path" || key=="file" || key=="packagePath" || key=="previewPath" ||
                key=="sourcePath" || key=="emptyImagePath" ||
                (fileControl && (key=="value" || key=="defaultValue"));
            if (pathField && entry.value().is_string()) normalizeProfilePath(entry.value(),root);
            else normalizeProfilePaths(entry.value(),root);
        }
    }
}

enum class ManagedPathKind { Resource, Image, AssetPackage, PresetArchive };

class PreviousProfilePaths {
public:
    PreviousProfilePaths(Path writer,const Path& copy) : writer_(std::move(writer)),copy_(copy) {
        writer_.make_preferred();
        require(writer_!=writer_.root_path() && writer_.native().find(L'\0')==std::wstring::npos &&
            !writer_.native().starts_with(L"\\\\.\\") && !writer_.native().starts_with(L"\\\\?\\") &&
            !profile_detail::within(writer_,copy_) && !profile_detail::within(copy_,writer_),
            "The original writer root must be distinct from the isolated profile copy.");
    }

    void relocate(std::wstring& value,ManagedPathKind kind=ManagedPathKind::Resource) {
        if (value.empty()) {
            require(kind!=ManagedPathKind::AssetPackage,"Required writer asset package path is empty.");
            return;
        }
        const auto destination=copyPath(Path(value),kind).wstring();
        if (kind==ManagedPathKind::Image) {
            const auto oldKey=imageVisualIdentity(value), newKey=imageVisualIdentity(destination);
            if (oldKey!=newKey) visualKeys_.emplace(oldKey,newKey);
        }
        value=destination;
    }

    void relocate(Json& value,ManagedPathKind kind,bool expectation) {
        const auto& original=value.get_ref<const std::string&>();
        if (expectation && original.starts_with("$PROFILE/")) return;
        auto path=profile_detail::path(original).wstring();
        relocate(path,kind);
        value=profile_detail::utf8(path);
    }

    void relocateVisualKey(std::wstring& key) const {
        if (const auto found=visualKeys_.find(key);found!=visualKeys_.end()) key=found->second;
    }

private:
    Path copyPath(const Path& supplied,ManagedPathKind kind) const {
        auto source=profile_detail::logicalPath(supplied);
        source.make_preferred();
        require(source.is_absolute() && profile_detail::within(writer_,source),
            "Required resource escapes the original writer profile.");
        auto part=source.begin();
        std::advance(part,std::distance(writer_.begin(),writer_.end()));
        Path relative;
        for (;part!=source.end();++part) relative/=*part;
        require(library_detail::safePackageName(profile_detail::utf8(relative.generic_wstring())),
            "Invalid writer-managed resource path.");
        const auto under=[&](const Path& directory) {
            return profile_detail::within(directory,relative) && !profile_detail::same(directory,relative);
        };
        const bool package=kind==ManagedPathKind::AssetPackage;
        const auto managedDirectory=package?under(Path(L"library")/L"assets"):
            kind==ManagedPathKind::PresetArchive?under(L"hud-presets") && relative.extension()==L".hudpreset":
            under(L"images") || under(L"audio") || under(L"fonts") || under(L"asset-resources");
        require(managedDirectory,"The previous writer path is outside the managed resource directories.");
        const auto destination=copy_/relative;
        profile_detail::ordinaryPath(copy_,destination);
        const auto native=profile_detail::ioPath(destination);
        require(package?std::filesystem::is_directory(native):std::filesystem::is_regular_file(native),
            "Required managed resource is missing from the isolated profile copy.");
        return destination;
    }

    Path writer_;
    const Path& copy_;
    std::map<std::wstring,std::wstring> visualKeys_;
};

// Startup stamps the current host version on the active embedded revision.
// Derive that one expected change from the reader's resource, never from its output.
void expectBuiltinVersionOnUpgrade(Json& expected,const std::string& writerVersion) {
    const auto& readerVersion=content::wallpaperHudRuntime().hudVersion;
    if (content::compareSemVer(writerVersion,readerVersion)>=0) return;
    const auto module=GetModuleHandleW(nullptr);
    const auto resource=FindResourceW(module,MAKEINTRESOURCEW(IDR_HUD_BUILTIN_ASSET_PIN),RT_RCDATA);
    const auto size=resource?SizeofResource(module,resource):0;
    const auto loaded=size && size<=4096?LoadResource(module,resource):nullptr;
    const auto bytes=loaded?static_cast<const char*>(LockResource(loaded)):nullptr;
    require(bytes,"The reader's embedded asset pin is unavailable.");
    const auto pin=Json::parse(bytes,bytes+size);
    require(pin.at("assetId").get_ref<const std::string&>()==builtin_asset::id,"Invalid embedded asset identity.");
    for (auto& asset:expected.at("library").at("assets")) {
        if (asset.at("id")!=pin.at("assetId")) continue;
        for (auto& revision:asset.at("revisions")) {
            if (revision.at("revision")!=asset.at("latestRevision") ||
                pin.at("devRevision")!="r1.dev."+std::to_string(revision.at("revision").get<unsigned>()) ||
                revision.at("devRevision")!=pin.at("devRevision") || revision.at("hash")!=pin.at("hash")) continue;
            require(revision.at("builtinAppVersion")==writerVersion,"The archived built-in asset has another writer version.");
            revision.at("builtinAppVersion")=readerVersion;
            return;
        }
    }
}

void relocateProjectedScene(Json& scene,PreviousProfilePaths& paths,bool expectation) {
    using Kind=ManagedPathKind;
    static const std::pair<Json::json_pointer,Kind> fields[]={
        {Json::json_pointer("/components/basic/image/path"),Kind::Image},
        {Json::json_pointer("/components/basic/text/font/path"),Kind::Resource},
        {Json::json_pointer("/components/basic/audioPlayback/path"),Kind::Resource},
        {Json::json_pointer("/components/custom/indicatorBar/emptyImagePath"),Kind::Image},
    };
    if (auto objects=scene.find("objects");objects!=scene.end())
        for (auto& object:*objects) for (const auto& [field,kind]:fields)
            if (object.contains(field)) paths.relocate(object.at(field),kind,expectation);
    if (auto playlists=scene.find("audioPlaylists");playlists!=scene.end())
        for (auto& playlist:*playlists) for (auto& track:playlist.at("tracks"))
            paths.relocate(track,Kind::Resource,expectation);
    if (auto particles=scene.find("particleDefinitions");particles!=scene.end())
        for (auto& particle:*particles) paths.relocate(particle.at("config").at("imagePath"),Kind::Image,expectation);
    if (auto visuals=scene.find("imageVisuals");visuals!=scene.end()) {
        Json relocated=Json::object();
        for (auto& [name,visual]:visuals->items()) {
            auto key=profile_detail::path(name).wstring();
            paths.relocateVisualKey(key);
            require(relocated.emplace(profile_detail::utf8(key),std::move(visual)).second,
                "Relocated image visual keys collide.");
        }
        *visuals=std::move(relocated);
    }
}

void relocateProfileMetadata(Json& metadata,PreviousProfilePaths& paths,bool expectation) {
    using Kind=ManagedPathKind;
    if (auto gallery=metadata.find(personalGalleryMetadataKey);gallery!=metadata.end())
        for (auto& choice:gallery->at("images")) {
            paths.relocate(choice.at("base"),Kind::Image,expectation);
            paths.relocate(choice.at("applied"),Kind::Image,expectation);
        }
    if (auto instances=metadata.find("instances");instances!=metadata.end())
        for (auto& instance:*instances) {
            if (auto package=instance.find("packagePath");package!=instance.end())
                paths.relocate(*package,Kind::AssetPackage,expectation);
            if (auto baseline=instance.find("baseline");baseline!=instance.end())
                relocateProjectedScene(*baseline,paths,expectation);
        }
}

void relocateProfileCatalog(const Path& copy,PreviousProfilePaths& paths) {
    const auto file=copy/L"library"/L"catalog.json";
    profile_detail::ordinaryPath(copy,file);
    if (!std::filesystem::exists(profile_detail::ioPath(file))) return;
    auto catalog=readJson(file);
    bool changed=false;
    const auto relocateField=[&](Json& row,const char* key,ManagedPathKind kind) {
        auto field=row.find(key);
        if (field==row.end() || !field->is_string() ||
            !profile_detail::path(field->get_ref<const std::string&>()).is_absolute()) return;
        paths.relocate(*field,kind,false);
        changed=true;
    };
    if (auto assets=catalog.find("assets");assets!=catalog.end())
        for (auto& asset:*assets) for (auto& revision:asset.at("revisions"))
            relocateField(revision,"previewPath",ManagedPathKind::Resource);
    if (auto presets=catalog.find("presets");presets!=catalog.end())
        for (auto& preset:*presets) {
            relocateField(preset,"file",ManagedPathKind::PresetArchive);
            if (auto revisions=preset.find("revisions");revisions!=preset.end())
                for (auto& revision:*revisions) relocateField(revision,"file",ManagedPathKind::PresetArchive);
        }
    if (changed) writeJson(file,catalog);
}

void relocatePreviousProfile(ProbeState& state,Json& expected,const Path& writer,const Path& copy) {
    using Kind=ManagedPathKind;
    PreviousProfilePaths paths(writer,copy);
    for (auto& object:state.objects) {
        if (object.basic.image) paths.relocate(object.basic.image->path,Kind::Image);
        if (object.basic.text) paths.relocate(object.basic.text->font.path);
        if (object.basic.audioPlayback) paths.relocate(object.basic.audioPlayback->path);
        if (object.custom.indicatorBar) paths.relocate(object.custom.indicatorBar->emptyImagePath,Kind::Image);
    }
    for (auto& playlist:state.audio.playlists) for (auto& track:playlist.tracks) paths.relocate(track);
    for (auto& particle:state.particleDefinitions) paths.relocate(particle.config.imagePath,Kind::Image);
    if (!state.libraryMetadata.empty()) {
        auto metadata=parseSceneLibraryMetadata(state.libraryMetadata);
        relocateProfileMetadata(metadata,paths,false);
        state.libraryMetadata=metadata.dump();
    }
    ImageVisualMap visuals;
    for (const auto& [key,value]:state.imageVisuals) {
        auto relocated=key;
        paths.relocateVisualKey(relocated);
        require(visuals.emplace(std::move(relocated),value).second,"Relocated image visual keys collide.");
    }
    state.imageVisuals=std::move(visuals);

    // Old projections can retain absolute paths in path-valued fields such as
    // playlist tracks. Translate only those fields of the frozen expectations.
    relocateProjectedScene(expected.at("scene"),paths,true);
    relocateProfileMetadata(expected.at("libraryMetadata"),paths,true);
    relocateProfileCatalog(copy,paths);
}

LibraryWorkResult nextResult(LibraryService& service) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    for (;;) {
        if (auto result=service.take()) return std::move(*result);
        if (std::chrono::steady_clock::now()>=deadline) throw std::runtime_error("Compatibility native operation timed out.");
        service.waitForResult(std::chrono::milliseconds(100));
    }
}
struct Consumer {
    Path root,stateFile;
    ProbeState state;
    std::unique_ptr<RuntimeLock> lock;
    std::unique_ptr<LibraryService> service;
    Json* operations;
    Consumer(Path profile,Json& recorded,bool acquireLock=true) :root(std::move(profile)),stateFile(root/L"probe-state.bin"),operations(&recorded) {
        if (acquireLock) lock=std::make_unique<RuntimeLock>(root);
        const auto disk=loadProbeState(stateFile);checked(disk.code);state=disk.state;
        service=std::make_unique<LibraryService>(nullptr,0,root,stateFile);
        auto initial=nextResult(*service);checked(initial.result.code);
        require(initial.model.value("environment",Json::object()).value("available",true),"Saved environment could not be read.");
        require(initial.model.value("writable",true),"Saved catalog is not writable.");
        service->consume(initial.requestId,initial.internal);
        const auto afterStartup=loadProbeState(stateFile);checked(afterStartup.code);
        if (afterStartup.found) state=afterStartup.state;
    }
    LibraryWorkResult invoke(Json command) {
        command["requestId"]="compatibility-"+profile_detail::token();
        const auto request=command.at("requestId").get<std::string>();
        require(service->submit(command,state),"Compatibility native operation was not admitted.");
        for (;;) {
            auto output=nextResult(*service);
            require(output.requestId==request,"Compatibility native response has another owner.");
            operations->push_back({{"action",command.at("action")},{"phase",output.phase},{"terminal",output.terminal},
                {"durable",output.durable},{"status",output.result.status},{"hresult",static_cast<std::int32_t>(output.result.code)},
                {"errorCode",output.result.errorCode},{"message",profile_detail::utf8(output.result.message)},{"diagnostics",output.result.diagnostics}});
            if (!output.terminal) {
                require(output.result.scene.has_value(),"Prepared native response has no scene candidate.");
                checked(validateSceneContent(*output.result.scene));
                require(service->ack(request,S_OK),"Compatibility consumer could not acknowledge prepared data.");continue;
            }
            service->consume(request,output.internal);
            checked(output.result.code);
            if (output.result.scene) {
                require(output.durable,"Native scene result was not durable.");
                const auto saved=loadProbeState(stateFile);checked(saved.code);require(saved.found,"Native commit did not create a scene.");
                state=saved.state;
            }
            return output;
        }
    }
};

bool bundleExpectsObjects(const Path& bundlePath) {
    const auto bundle=readJson(bundlePath);
    const auto relative=profile_detail::path(bundle.at("preset").at("file").get<std::string>());
    require(!relative.is_absolute(),"Bundle archive path must be relative.");
    const auto archive=profile_detail::normalized(bundlePath.parent_path()/relative);
    profile_detail::ordinaryPath(profile_detail::normalized(bundlePath.parent_path()),archive);
    library_detail::ZipReader reader(profile_detail::ioPath(archive));
    const auto manifest=Json::parse(reader.read("manifest.json"));
    return !manifest.at("placements").empty();
}
void checkFreshBundleLibrary(const Json& diagnostics,const Json& intended) {
    std::size_t planned=0;
    const Json* merge=nullptr;
    for (const auto& item:diagnostics) {
        if (item.value("kind",std::string{})=="preset-plan")
            planned=item.value("applicableObjectLibraryItems",std::size_t{});
        if (item.value("kind",std::string{})=="preset-object-library-merge") merge=&item;
    }
    if (!planned) return;
    require(merge && merge->at("added").is_number_unsigned() && merge->at("reused").is_number_unsigned(),
        "A bundle with object library items did not report its merge.");
    const auto added=merge->at("added").get<std::size_t>();
    const auto reused=merge->at("reused").get<std::size_t>();
    // The profile started empty. Only duplicates of cards added here can be reused.
    require(added>0 && added<=planned && reused==planned-added,"The bundle did not merge every planned object library item.");
    const auto& library=intended.at("library").at("objectLibrary");
    require(library.value("canManage",false) && !library.value("unavailable",false) &&
        library.at("rows").is_array() && library.at("rows").size()==added,
        "The fresh profile did not retain the merged object library cards.");
}
Json personalizeControl(Consumer& consumer) {
    LibraryManager library(consumer.root);const auto model=library.userEditModel(consumer.state);
    for (const auto& instance:model.at("instances")) for (const auto& control:instance.at("controls")) {
        if (control.value("kind",std::string{})!="boolean" || control.value("disabled",false) ||
            !control.contains("value") || !control.at("value").is_boolean()) continue;
        const auto intended=!control.at("value").get<bool>();
        consumer.invoke({{"action","userEdit.set"},{"instanceId",instance.at("instanceId")},
            {"controlId",control.at("id")},{"value",intended}});
        LibraryManager after(consumer.root);const auto observed=after.userEditModel(consumer.state);
        for (const auto& next:observed.at("instances")) if (next.at("instanceId")==instance.at("instanceId"))
            for (const auto& field:next.at("controls")) if (field.at("id")==control.at("id")) {
                require(field.at("value")==intended,"A representative personal option was lost by the release writer.");
                return {{"instanceId",instance.at("instanceId")},{"controlId",control.at("id")},{"intended",intended}};
            }
        throw std::runtime_error("A representative public option disappeared after applying its personal value.");
    }
    return Json();
}

Json resources(const ProbeState& state,const Path& root) {
    ImageCache images(root/L"images"); Json result=Json::array();std::set<std::wstring> visited;
    const auto managed=[&](const std::wstring& supplied) {
        const auto path=profile_detail::normalized(Path(supplied));
        require(Path(supplied).is_absolute() && profile_detail::within(root,path),"Required resource escapes the isolated profile.");
        profile_detail::ordinaryPath(root,path);require(std::filesystem::is_regular_file(profile_detail::ioPath(path)),"Required managed resource is missing.");return path;
    };
    const auto image=[&](const std::wstring& supplied) {
        if (supplied.empty() || !visited.insert(supplied).second) return;
        const auto path=managed(supplied);const auto decoded=images.load(path.wstring());
        require(decoded && decoded->width && decoded->height && decoded->decodedBytes(),"Required image did not decode; placeholders cannot pass.");
        profile_detail::Digest digest;
        Json frames=Json::array();
        const auto addRows=[&](const std::vector<std::uint8_t>& pixels,unsigned stride,unsigned x,unsigned y) {
            const auto rowBytes=std::uint64_t(decoded->width)*4;
            const auto offset=std::uint64_t(y)*stride+std::uint64_t(x)*4;
            require(rowBytes<=stride && offset<=pixels.size() &&
                std::uint64_t(decoded->height-1)*stride+rowBytes<=pixels.size()-offset,"Decoded image rows are invalid.");
            for (unsigned row=0;row<decoded->height;++row)
                digest.add(reinterpret_cast<const char*>(pixels.data()+offset+std::uint64_t(row)*stride),static_cast<std::size_t>(rowBytes));
        };
        if (decoded->atlas.empty()) addRows(decoded->pixels,decoded->stride,0,0);
        else {
            require(!decoded->frames.empty(),"Decoded GIF has no frames.");
            for (const auto& frame:decoded->frames) {
                require(frame.page<decoded->atlas.size(),"Decoded GIF page is invalid.");const auto& page=decoded->atlas[frame.page];
                require(std::uint64_t(frame.x)+decoded->width<=page.width && std::uint64_t(frame.y)+decoded->height<=page.height,"Decoded GIF frame is invalid.");
                addRows(page.pixels,page.stride,frame.x,frame.y);frames.push_back(frame.delayMs);
            }
        }
        result.push_back({{"kind","image"},{"path",text(path)},{"sha256",profile_detail::hash(path)},
            {"width",decoded->width},{"height",decoded->height},{"decodedPixelsSha256",digest.finish()},
            {"frames",std::move(frames)},{"loopCount",decoded->loopCount}});
    };
    for (const auto& object:state.objects) {
        if (object.basic.image) image(object.basic.image->path);
        if (object.custom.indicatorBar) image(object.custom.indicatorBar->emptyImagePath);
        if (object.basic.text) {
            const auto& font=object.basic.text->font;
            if (!font.path.empty()) {
                const auto path=managed(font.path);
                require(verifyTextFont(path,font.hash),"Required font hash or decoder is incompatible.");
                if (visited.insert(font.path).second) result.push_back({{"kind","font"},{"path",text(path)},{"sha256",profile_detail::hash(path)}});
            }
            std::shared_ptr<const PreparedText> prepared;std::wstring error;
            checked(prepareText(*object.basic.text,prepared,error));require(bool(prepared),"Required text did not materialize.");
        }
    }
    std::sort(result.begin(),result.end(),[](const Json& left,const Json& right){return left.at("path")<right.at("path");});
    return result;
}
Json semantic(const ProbeState& state,const Path& root) {
    LibraryManager library(root);auto model=library.model();
    for (const auto& resource:library.resourceRoots(state)) {
        require(resource.is_absolute() && profile_detail::within(root,profile_detail::normalized(resource)),
            "A required library resource still refers outside the isolated profile copy.");
        profile_detail::ordinaryPath(root,profile_detail::normalized(resource));
    }
    require(!model.contains("error") && model.value("writable",false),"Library projection is unavailable.");
    require(model.value("diagnostics",Json::array()).empty(),"Library diagnostics prevent a complete compatibility projection.");
    model.erase("platform");model.erase("domain");model.erase("diagnostics");model.erase("writable");
    auto editable=library.userEditModel(state);
    require(editable.value("diagnostics",Json::array()).empty(),"Public options were skipped during compatibility projection.");
    Json activePack;auto layout=library.hudSettingsLayout(state,&activePack);
    const auto metadata=state.libraryMetadata.empty()?Json():Json::parse(state.libraryMetadata);
    if (metadata.is_object() && metadata.contains("presetBinding")) require(!activePack.is_null(),"Active preset could not be resolved.");
    auto scene=contentSceneProjection(state);
    scene["profileState"]={{"selectedId",state.selectedId},{"topmost",state.topmost},
        {"framesPerSecond",state.framesPerSecond},
        {"settingsTab",state.settingsTab},{"selectedHighlight",state.selectedHighlight?Json(*state.selectedHighlight):Json()},
        {"responsiveLayout",state.responsiveLayout?Json::array({state.responsiveLayout->referenceWidth,state.responsiveLayout->referenceHeight}):Json()},
        {"nextObjectId",state.nextObjectId}};
    Json value={{"scene",std::move(scene)},{"libraryMetadata",metadata},{"library",std::move(model)},
        {"publicOptions",std::move(editable)},{"presetSettings",std::move(layout)},{"activePreset",std::move(activePack)},
        {"environment",readJson(root/L"environment.json")},{"resources",resources(state,root)}};
    normalizeProfilePaths(value,root);return value;
}
bool matchesExpected(const Json& expected,const Json& actual,std::string& difference,const std::string& path={}) {
    const auto fail=[&] {difference=path.empty()?"/":path;return false;};
    if (expected.is_object()) {
        if (!actual.is_object()) return fail();
        for (const auto& item:expected.items()) {
            if (!actual.contains(item.key())) {difference=path+"/"+item.key();return false;}
            if (!matchesExpected(item.value(),actual.at(item.key()),difference,path+"/"+item.key())) return false;
        }
        return true;
    }
    if (expected.is_array()) {
        if (!actual.is_array() || expected.size()!=actual.size()) return fail();
        for (std::size_t index=0;index<expected.size();++index)
            if (!matchesExpected(expected.at(index),actual.at(index),difference,path+"/"+std::to_string(index))) return false;
        return true;
    }
    return expected==actual || fail();
}
void planInstalledPacks(Consumer& consumer) {
    LibraryManager library(consumer.root);
    const auto model=library.model();
    for (const auto& pack:model.at("presets")) {
        auto plan=consumer.invoke({{"action","preset.planApply"},{"id",pack.at("id")},
            {"revision",pack.at("latestRevision")},{"layoutMode","current"}});
        bool found=false;
        for (const auto& item:plan.result.diagnostics) if (item.value("kind",std::string{})=="preset-plan") {
            found=true;require(item.value("skippedInstances",std::uint64_t{1})==0,"A current candidate preset skipped an instance.");
        }
        require(found,"Installed preset was not actually materialized.");
    }
}
}

int runCompatibilityCase(const Path& suppliedRequest) {
    Json reply={{"format","WallpaperHUD.CompatibilityCaseResult"},{"version",1},{"ok",false},
        {"processId",GetCurrentProcessId()},{"buildId",buildInfo::id},{"hostVersion",content::wallpaperHudRuntime().hudVersion},
        {"sourceFingerprint",buildInfo::sourceFingerprint},{"buildConfiguration",buildInfo::configuration},{"compiler",buildInfo::compiler},
        {"userBuild",true},{"channel",buildInfo::distributionBuild?"release":"development"},
        {"compatibilityPolicy",content::wallpaperHudRuntime().compatibilityPolicy==content::CompatibilityPolicy::StrictRelease?"strict-release":"development"},
        {"operations",Json::array()},{"coverage",{{"actualCandidateDataPaths",true},{"normalGuiStartup",false},{"visualRendering",false}}}};
    Path report;bool reportAllowed=false;HRESULT com=E_FAIL;
    const auto started=std::chrono::steady_clock::now();
    try {
        const auto executable=executablePath();reply["executable"]=text(executable);
        const auto requestPath=profile_detail::normalized(suppliedRequest);const auto request=readJson(requestPath);
        require(request.value("format",std::string{})=="WallpaperHUD.CompatibilityCase" && request.value("version",0)==1,"Unsupported compatibility case format.");
        const auto root=absolutePath(request,"workRoot");const auto profile=absolutePath(request,"profileRoot");
        report=absolutePath(request,"report");
        require(root!=root.root_path(),"A volume root cannot be a compatibility work root.");
        const auto normalRoots={profile_detail::normalized(favoritesPath().parent_path().parent_path()),
            profile_detail::normalized(installedUserProfilePaths().localRoot.parent_path())};
        for (const auto& normalRoot:normalRoots)
            require(!profile_detail::within(normalRoot,root) && !profile_detail::within(root,normalRoot),
                "Normal application data cannot be a compatibility work root.");
        profile_detail::ordinaryPath(root,requestPath);profile_detail::ordinaryPath(root,profile);profile_detail::ordinaryPath(root,report);
        require(!profile_detail::within(profile,report),"Compatibility report must be outside its profile copy.");
        require(!std::filesystem::exists(profile_detail::ioPath(report)),"Compatibility report path must be fresh.");reportAllowed=true;
        const auto requestId=request.at("requestId").get<std::string>();
        require(validRequestIdentity(requestId) && requestId.size()<=128,"Invalid compatibility request identity.");reply["requestId"]=requestId;
        const auto mode=request.at("mode").get<std::string>();reply["mode"]=mode;
        require(mode=="prepare" || mode=="verify" || mode=="reload","Unsupported compatibility case mode.");
        const auto previousWriter=request.contains("writerProfileRoot");
        require(!previousWriter || mode=="verify","Previous writer paths are only accepted for verification.");
        require(!request.contains("writerVersion") || previousWriter,"Writer version requires previous writer verification.");
        require(buildInfo::distributionBuild && content::wallpaperHudRuntime().compatibilityPolicy==content::CompatibilityPolicy::StrictRelease,
            "Only the real strict USER release candidate can verify release compatibility.");
        com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);checked(com);
        const auto stateFile=profile/L"probe-state.bin";
        if (mode=="prepare") {
            reply["stage"]="fresh-bundle-install";
            require(!std::filesystem::exists(profile_detail::ioPath(profile)),"Prepare requires a fresh isolated profile.");
            std::filesystem::create_directories(profile_detail::ioPath(profile));
            Consumer consumer(profile,reply["operations"]);
            const auto bundle=request.contains("bundle")?absolutePath(request,"bundle"):executable.parent_path()/L"content/bundle.json";
            const auto bundleDiagnostics=consumer.invoke({{"action","app.applyBundledPreset"},{"path",text(bundle)}}).result.diagnostics;
            const auto expectsObjects=bundleExpectsObjects(bundle);
            require(!expectsObjects || !consumer.state.objects.empty(),"Nonempty candidate bundle installed no representative objects.");
            reply["intentionalEmpty"]=!expectsObjects && consumer.state.objects.empty();
            reply["personalizedControl"]=personalizeControl(consumer);
            if (!consumer.state.objects.empty()) {
                consumer.state.objects.front().transform.x+=7.25;consumer.state.objects.front().transform.y-=3.5;
            }
            consumer.state.topmost=true;consumer.state.framesPerSecond=37;
            consumer.invoke({{"action","settings.edit"},{"fields",{{"language","en-US"},{"appearance","dark"},{"fps",37}}},
                {"navigation",{{"page","library"},{"geometry",{{"x",17},{"y",23},{"width",740},{"height",620}}}}}});
            consumer.service.reset();
            reply["stage"]="intended-profile-save-and-readback";
            const auto intended=semantic(consumer.state,profile);
            checkFreshBundleLibrary(bundleDiagnostics,intended);
            checked(saveProbeState(stateFile,consumer.state));
            const auto saved=loadProbeState(stateFile);checked(saved.code);
            require(saved.found && semantic(saved.state,profile)==intended,"The release writer lost intended representative profile values.");
            reply["semantic"]=intended;
        } else {
            reply["stage"]="candidate-profile-read";
            if (previousWriter) profile_detail::ordinaryPath(profile,stateFile);
            require(std::filesystem::exists(profile_detail::ioPath(stateFile)),"The prepared candidate scene is missing.");
            RuntimeLock caseLock(profile);
            const auto expectedPath=absolutePath(request,"expected");profile_detail::ordinaryPath(root,expectedPath);
            auto expected=readJson(expectedPath);require(expected.is_object(),"Expected semantic snapshot is invalid.");
            const auto reloadExpected=root/L"expected-for-reload.json";
            if (previousWriter) {
                profile_detail::ordinaryPath(root,reloadExpected);
                require(!profile_detail::within(profile,reloadExpected) && !profile_detail::same(report,reloadExpected) &&
                    !std::filesystem::exists(profile_detail::ioPath(reloadExpected)),
                    "Previous writer reload expectations require a fresh path outside the profile copy.");
            }
            reply["originalSceneSha256"]=profile_detail::hash(stateFile);
            auto loaded=loadProbeState(stateFile);checked(loaded.code);require(loaded.found,"The prepared candidate scene did not load.");
            reply["originalSceneRead"]=true;
            if (previousWriter) {
                reply["stage"]="previous-writer-profile-relocation";
                if (request.contains("writerVersion"))
                    expectBuiltinVersionOnUpgrade(expected,request.at("writerVersion").get_ref<const std::string&>());
                relocatePreviousProfile(loaded.state,expected,absolutePath(request,"writerProfileRoot"),profile);
                // Library initialization also reads the on-disk scene. It must
                // see the validated copy's paths before it starts.
                checked(saveProbeState(stateFile,loaded.state));
            }
            Consumer consumer(profile,reply["operations"],false);
            reply["stage"]="installed-content-materialization";
            planInstalledPacks(consumer);
            if (mode=="verify") {
                consumer.invoke({{"action","app.snapshot"}});
                const auto environment=readJson(profile/L"environment.json");
                reply["stage"]="profile-and-environment-save";
                consumer.invoke({{"action","settings.edit"},{"fields",environment.at("settings")},
                    {"navigation",environment.value("navigation",Json::object())}});
                consumer.service.reset();
                checked(saveProbeState(stateFile,consumer.state));
                const auto saved=loadProbeState(stateFile);checked(saved.code);require(saved.found,"Saved compatibility scene is missing.");
                consumer.state=saved.state;
            }
            consumer.service.reset();
            reply["stage"]="candidate-profile-comparison";
            const auto observed=semantic(consumer.state,profile);reply["semantic"]=observed;
            std::string difference;const auto matches=matchesExpected(expected,observed,difference);
            reply["semanticMatchesExpected"]=matches;
            reply["comparison"]="expected keys and values exact; new object keys allowed; arrays exact";
            if (!matches) reply["firstSemanticDifference"]=difference;
            require(matches,"The saved candidate profile differs from its prepared state.");
            reply["savedSceneSha256"]=profile_detail::hash(stateFile);
            if (previousWriter) {
                writeJson(reloadExpected,expected,true);
                reply["reloadExpectedSha256"]=profile_detail::hash(reloadExpected);
                reply["writerProfileRelocated"]=true;
            }
        }
        reply["stage"]="complete";
        reply["ok"]=true;
    } catch (const std::exception& error) {reply["error"]={{"code","COMPATIBILITY_CASE_FAILED"},{"message",error.what()}};}
      catch (const std::wstring& error) {reply["error"]={{"code","COMPATIBILITY_CASE_FAILED"},{"message",profile_detail::utf8(error)}};}
      catch (HRESULT error) {reply["error"]={{"code","COMPATIBILITY_CASE_FAILED"},{"hresult",static_cast<std::int32_t>(error)}};}
      catch (...) {reply["error"]={{"code","COMPATIBILITY_CASE_FAILED"},{"message","Unknown native compatibility failure."}};}
    if (SUCCEEDED(com)) CoUninitialize();
    reply["elapsedMs"]=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-started).count();
    if (!reportAllowed) return 2;
    try {writeJson(report,reply,true);} catch (...) {return 3;}
    return reply.value("ok",false)?0:1;
}
}
