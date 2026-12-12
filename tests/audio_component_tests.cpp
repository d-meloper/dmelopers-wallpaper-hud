#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/audio_assets.hpp"
#include "native/domains/audio/audio_playlist_context.hpp"
#include "native/domains/editor/batch_component_edit.hpp"
#include "native/domains/scene/component_contract.hpp"
#include "native/domains/editor/object_component_edit.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/persistence/state_resources.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/editor/scene_edit_system.hpp"
#include "content/content_contract.hpp"
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace hud;
using Path=std::filesystem::path;
using Json=nlohmann::json;
unsigned checks{};
void require(bool value,const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
std::string bytes(const Path& path) {
    std::ifstream stream(profile_detail::ioPath(path),std::ios::binary);
    require(bool(stream),"fixture file opens");
    return {std::istreambuf_iterator<char>(stream),{}};
}
Json readJson(const Path& path) { return Json::parse(bytes(path)); }
std::string utf8(const Path& path) {
    const auto text=path.u8string();return {text.begin(),text.end()};
}
void requireSuccess(const LibraryResult& result,const char* message) {
    if (FAILED(result.code)) {
        const auto count=WideCharToMultiByte(CP_UTF8,0,result.message.data(),static_cast<int>(result.message.size()),nullptr,0,nullptr,nullptr);
        std::string nativeMessage(static_cast<std::size_t>(count),'\0');
        if (count) WideCharToMultiByte(CP_UTF8,0,result.message.data(),static_cast<int>(result.message.size()),nativeMessage.data(),count,nullptr,nullptr);
        std::cerr<<Json{{"check",message},{"hresult",static_cast<std::int32_t>(result.code)},
            {"status",result.status},{"errorCode",result.errorCode},{"message",nativeMessage},
            {"diagnostics",result.diagnostics},{"conflicts",result.conflicts}}.dump()<<'\n';
    }
    require(SUCCEEDED(result.code),message);
}
void writeWave(const Path& path,std::int16_t magnitude=12000) {
    // Deterministic PCM fixture, independent of decoder/output availability.
    constexpr std::uint32_t frames=4800,dataBytes=frames*2;
    std::ofstream stream(profile_detail::ioPath(path),std::ios::binary);
    const auto word=[&](std::uint16_t value) {stream.put(char(value));stream.put(char(value>>8));};
    const auto dword=[&](std::uint32_t value) {word(std::uint16_t(value));word(std::uint16_t(value>>16));};
    stream.write("RIFF",4);dword(36+dataBytes);stream.write("WAVEfmt ",8);dword(16);
    word(1);word(1);dword(48000);dword(96000);word(2);word(16);
    stream.write("data",4);dword(dataBytes);
    for (std::uint32_t index=0;index<frames;++index) word(static_cast<std::uint16_t>(index%96<48?magnitude:-magnitude));
    stream.flush();require(bool(stream),"synthetic PCM fixture writes");
}
ProbeState initialScene() {
    ProbeState state;initializeSceneIdentity(state);
    auto object=SceneObject::create(1);object.name=L"오디오 객체 😶";
    object.basic.rectangle=RectangleComponent{};
    state.objects.push_back(saveObject(object));state.selectedId=1;state.nextObjectId=2;
    return state;
}
ProbeState edit(const ProbeState& state,ComponentOperation operation,const ComponentValue& value={}) {
    auto result=editObjectComponent(state,1,ComponentType::AudioPlayback,operation,value);
    require(SUCCEEDED(result.code) && result.changed,"typed audio component edit succeeds");
    return std::move(result.candidate);
}
void componentRoundtrip(const Path& root,const Path& managed) {
    auto state=initialScene();const auto original=state.objects.front();
    const auto added=edit(state,ComponentOperation::Add);
    require(added.objects.front().basic.audioPlayback.has_value(),"empty audio component attaches");
    require(componentSetupReason(added,added.objects.front(),ComponentType::AudioPlayback).has_value(),
        "empty audio component reports setup needed");
    require(added.objects.front().basic.rectangle==original.basic.rectangle && added.links==state.links,
        "audio attachment preserves other components and graph");
    state=edit(added,ComponentOperation::Update,AudioPlaybackComponent{managed.wstring()});
    require(!componentSetupReason(state,state.objects.front(),ComponentType::AudioPlayback),
        "registered audio component is configured");
    require(saveObject(restoreObject(state.objects.front())).basic.audioPlayback==state.objects.front().basic.audioPlayback,
        "runtime and saved component projection preserves the audio reference");
    auto differentSource=state.objects.front();differentSource.basic.audioPlayback->path+=L"-changed";
    require(!batchSameObject(state.objects.front(),differentSource),"batch unchanged guard observes audio source edits");
    require(!scene_edit_detail::matchesPreviewBase(restoreObject(differentSource),state.objects.front(),{}),
        "preview unchanged guard observes audio source edits");
    state=edit(state,ComponentOperation::SetEnabled,false);
    const auto file=root/L"장면 😶.bin";
    require(SUCCEEDED(saveProbeState(file,state)),"audio scene commits");
    auto loaded=loadProbeState(file);
    require(loaded.found && SUCCEEDED(loaded.code),"audio scene cold reads");
    require(sameSavedObject(state.objects.front(),loaded.state.objects.front()),"audio and disabled state roundtrip exactly");
    require(!loaded.state.objects.front().componentEnabled(ComponentType::AudioPlayback),"disabled audio state survives reload");
    state=edit(loaded.state,ComponentOperation::Remove);
    require(!state.objects.front().basic.audioPlayback && !state.objects.front().disabledComponents.contains(ComponentType::AudioPlayback),
        "audio removal clears only its configuration and disabled marker");
    require(state.objects.front().basic.rectangle==original.basic.rectangle,"audio removal preserves visual component");
    require(sameSavedObject(original,state.objects.front()),"adding and removing audio preserves the original nonaudio bytes");
    auto bad=AudioPlaybackComponent{std::wstring(1,wchar_t(0xd800))};
    const auto rejected=editObjectComponent(state,1,ComponentType::AudioPlayback,ComponentOperation::Add,bad);
    require(FAILED(rejected.code) && !state.objects.front().basic.audioPlayback,"invalid UTF16 audio candidate is rejected without mutation");
    const auto embeddedNull=editObjectComponent(state,1,ComponentType::AudioPlayback,ComponentOperation::Add,
        AudioPlaybackComponent{std::wstring(L"a\0b",3)});
    require(FAILED(embeddedNull.code),"embedded NUL in an audio source is rejected at candidate admission");
    const auto excessive=editObjectComponent(state,1,ComponentType::AudioPlayback,ComponentOperation::Add,
        AudioPlaybackComponent{std::wstring(32768,L'a')});
    require(FAILED(excessive.code),"audio source path over the persisted unit limit is rejected at candidate admission");
    const auto projection=contentSceneProjection(added);
    const auto& declaration=projection.at("objects").front().at("components").at("basic").at("audioPlayback");
    require(declaration.size()==1 && declaration.at("path")=="","audio JSON contains configuration only");
}
void referencePins(const Path& managed) {
    auto state=initialScene();
    state.objects.front().basic.audioPlayback=AudioPlaybackComponent{managed.wstring()};
    const auto path=utf8(managed);
    auto baseline=contentSceneProjection(state);
    baseline["objects"].front()["components"]["basic"]["audioPlayback"]["path"]=path+"-baseline";
    state.libraryMetadata=Json{{"version",2},{"instances",Json::array({{
        {"id",newStateIdentity()},{"assetId",newStateIdentity()},{"revision",40u},{"devRevision","r1.dev.40"},
        {"hash",std::string(64,'0')},{"layoutId","default"},{"elements",{{"1",1u}}},
        {"baseline",std::move(baseline)},{"tombstones",Json::array()},{"nextStableId",2u}
    }})}}.dump();
    const auto paths=sceneResourcePaths(state);
    require(std::find(paths.begin(),paths.end(),managed.wstring())!=paths.end(),"scene pins its managed audio");
    require(std::find(paths.begin(),paths.end(),managed.wstring()+L"-baseline")!=paths.end(),"scene pins baseline audio independently");
    std::vector<std::wstring> snapshotPaths;
    SceneSnapshot::fromState(state)->appendResourcePaths(snapshotPaths);
    require(std::find(snapshotPaths.begin(),snapshotPaths.end(),managed.wstring())!=snapshotPaths.end(),"immutable snapshot pins audio");
    require(std::find(snapshotPaths.begin(),snapshotPaths.end(),managed.wstring()+L"-baseline")!=snapshotPaths.end(),
        "immutable snapshot pins baseline audio");
}
void packageRoundtrip(const Path& root,const Path& managed) {
    auto state=initialScene();state.objects.front().basic.audioPlayback=AudioPlaybackComponent{managed.wstring()};
    AssetLibrary library(root);
    const auto saved=library.execute({{"action","asset.saveSelection"},{"name","오디오 에셋 😶"}},state,{1});
    requireSuccess(saved,"audio asset saves through native library transaction");
    const auto model=library.model();const auto& asset=model.at("assets").back();
    const auto id=asset.at("id").get<std::string>();
    const auto& revision=asset.at("revisions").back();
    require(revision.at("revision")==40 && revision.at("devRevision")=="r1.dev.40","audio save retains fixed development head");
    const auto package=root/L"library"/L"assets"/Path(std::u8string(id.begin(),id.end()))/L"versions"/L"40";
    const auto manifest=readJson(package/L"manifest.json");
    const auto requirements=content::parseContract(manifest.at("contentContract")).requirements.requiredCapabilities;
    require(std::find(requirements.begin(),requirements.end(),"audio-playback")!=requirements.end(),"audio asset requires its capability");
    auto oldHost=content::wallpaperHudRuntime();
    oldHost.compatibilityPolicy=content::CompatibilityPolicy::StrictRelease;
    std::erase(oldHost.supportedCapabilities,std::string("audio-playback"));
    require(!content::checkCompatibility(content::parseContract(manifest.at("contentContract")).requirements,oldHost).compatible,
        "host without audio capability rejects audio content before application");
    const auto resource=std::find_if(manifest.at("resources").begin(),manifest.at("resources").end(),
        [](const Json& item){return item.value("kind",std::string{})=="audio";});
    require(resource!=manifest.at("resources").end(),"audio resource has an explicit package kind");
    require(resource->at("path").get<std::string>().starts_with("resources/audio/"),"portable audio resource uses its own namespace");
    const auto relative=resource->at("path").get<std::string>();
    require(bytes(package/Path(std::u8string(relative.begin(),relative.end())))==bytes(managed),"audio resource original bytes survive packaging");
    const auto roots=library.resourceRoots(state);
    require(std::find(roots.begin(),roots.end(),managed)!=roots.end(),"library durable roots retain managed audio");
    const auto pins=library.pinnedImages();
    require(std::find(pins.begin(),pins.end(),managed.wstring())!=pins.end(),"legacy-named common resource projection includes audio");
    auto empty=initialScene();empty.objects.clear();empty.selectedId=UINT64_MAX;
    const auto applied=library.execute({{"action","asset.add"},{"id",id}},empty,{});
    require(SUCCEEDED(applied.code) && applied.scene,"audio asset materializes without output engine");
    require(std::any_of(applied.scene->objects.begin(),applied.scene->objects.end(),[&](const SavedObject& value) {
        return value.basic.audioPlayback && value.basic.audioPlayback->path==managed.wstring();
    }),"portable audio materializes to the managed profile path");
    const auto archive=root/L"오디오 내보내기 😶.hudasset";
    const auto exported=library.execute({{"action","asset.exportLocal"},{"id",id},{"path",utf8(archive)}},state,{});
    requireSuccess(exported,"audio asset exports through the native archive path");
    const auto importedRoot=root/L"다른 프로필 😶";
    AssetLibrary imported(importedRoot);
    const auto importedResult=imported.execute({{"action","asset.importLocal"},{"path",utf8(archive)}},empty,{});
    requireSuccess(importedResult,"audio archive imports into another profile");
    const auto importedScene=imported.execute({{"action","asset.add"},{"id",id}},empty,{});
    require(SUCCEEDED(importedScene.code) && importedScene.scene,"imported audio asset applies");
    require(std::any_of(importedScene.scene->objects.begin(),importedScene.scene->objects.end(),[&](const SavedObject& value) {
        return value.basic.audioPlayback &&
            std::filesystem::path(value.basic.audioPlayback->path).parent_path()==importedRoot/L"audio" &&
            bytes(value.basic.audioPlayback->path)==bytes(managed);
    }),"audio archive remaps the profile path and preserves original bytes");

    const auto emptyPack=library.execute({{"action","preset.saveEmpty"},{"name","빈 프리셋 검증"}},empty,{});
    requireSuccess(emptyPack,"empty preset fixture saves");
    const auto packId=library.model().at("presets").back().at("id").get<std::string>();
    const auto plan=library.execute({{"action","preset.planApply"},{"id",packId}},state,{});
    requireSuccess(plan,"plan intentional empty preset against the scene containing audio");
    const auto cleared=library.execute({{"action","preset.apply"},{"id",packId},
        {"planToken",plan.diagnostics.front().at("planToken")}},state,{});
    requireSuccess(cleared,"empty pack applies through the native path");
    require(cleared.scene && cleared.scene->objects.empty(),"empty pack replaces a scene containing audio");

    const auto opened=library.execute({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}},state,{});
    requireSuccess(opened,"audio authoring workspace opens through the native path");
    require(SUCCEEDED(opened.code) && opened.scene,"audio asset opens as an authoring workspace");
    auto dirtyProjection=library.compileStudioWorkspaceDirtyProjection(*opened.scene);
    auto editedScene=*opened.scene;
    auto& editedAudio=editedScene.objects.front().basic.audioPlayback;
    require(editedAudio.has_value(),"opened asset retains audio configuration");
    editedAudio->path.clear();++editedScene.generation;
    const auto dirty=dirtyProjection->dirty(SceneSnapshot::fromState(editedScene));
    require(dirty && *dirty,"workspace dirty projection observes an audio-only edit");
}
void selectedPlaylistScopes(const Path& root,const Path& originalManaged) {
    const auto managed=root/L"audio"/originalManaged.filename();
    std::filesystem::create_directories(profile_detail::ioPath(managed.parent_path()));
    std::filesystem::copy_file(profile_detail::ioPath(originalManaged),profile_detail::ioPath(managed));
    const auto alternateSource=root/L"별도 음원 😶.wav";
    writeWave(alternateSource,6000);
    const auto alternate=importAudioAsset(root,alternateSource);
    AssetLibrary library(root);
    auto empty=initialScene();
    empty.objects.clear();empty.selectedId=UINT64_MAX;
    auto scene=empty;
    const auto assetIdFor=[&](const std::string& name) {
        const auto model=library.model();
        const auto& assets=model.at("assets");
        const auto found=std::find_if(assets.begin(),assets.end(),[&](const Json& asset){return asset.at("name")==name;});
        require(found!=assets.end(),"asset is present in the library");
        return found->at("id").get<std::string>();
    };
    const auto addAsset=[&](const std::wstring& label,const Path& track,unsigned objectCount) {
        auto source=initialScene();
        source.objects.clear();
        for (unsigned index=1;index<=objectCount;++index) {
            auto object=SceneObject::create(index);
            object.name=label+L"-"+std::to_wstring(index);
            object.basic.rectangle=RectangleComponent{};
            object.basic.audioPlayback=AudioPlaybackComponent{L"","effects"};
            source.objects.push_back(saveObject(object));
            source.audio.events.push_back({object.id});
        }
        source.nextObjectId=objectCount+1;
        source.audio.playlists.push_back(AssetAudioPlaylist{"","","effects","",label,{track.wstring()}});
        std::vector<ObjectId> selection;
        for (const auto& object:source.objects) selection.push_back(object.id);
        const auto saved=library.execute({{"action","asset.saveSelection"},{"name",utf8(Path(label))}},source,selection);
        requireSuccess(saved,"source asset with a local playlist saves");
        const auto id=assetIdFor(utf8(Path(label)));
        auto applied=library.execute({{"action","asset.add"},{"id",id}},scene,{});
        requireSuccess(applied,"source asset places into the shared scene");
        require(applied.scene.has_value(),"placement returned scene");
        scene=std::move(*applied.scene);
    };
    addAsset(L"first",managed,1);
    addAsset(L"second",alternate,2);
    addAsset(L"third",managed,1);

    std::vector<ObjectId> selection;
    for (const auto& object:scene.objects) selection.push_back(object.id);
    const auto saved=library.execute({{"action","asset.saveSelection"},{"name","combined playlist fixture"}},scene,selection);
    requireSuccess(saved,"mixed-scope audio selection saves");
    require(saved.scene.has_value(),"mixed-scope save returned rehomed scene");
    const auto verifyBindings=[&](const ProbeState& combined) {
        require(combined.audio.playlists.size()==3,"each source playlist appears once after combining scopes");
        std::map<std::wstring,std::string> localIds;
        for (const auto& object:combined.objects) {
            require(object.basic.audioPlayback.has_value(),"combined object retained its playback component");
            const auto& localId=object.basic.audioPlayback->playlistId;
            const auto* playlist=findAudioPlaylist(combined.audio,assetParticleContext(combined,object.id),localId);
            require(playlist!=nullptr,"combined object kept a valid playlist reference");
            const auto label=object.name.substr(0,object.name.find(L'-'));
            require(playlist->name==label,"distinct lists with the same source ID and tracks retained their own names");
            require(playlist->tracks==std::vector<std::wstring>{(label==L"second"?alternate:managed).wstring()},
                "combined playlist retained the correct managed track");
            const auto [previous,inserted]=localIds.emplace(label,localId);
            require(inserted || previous->second==localId,"objects sharing one source definition kept a common reference");
        }
        require(localIds.size()==3,"all three scoped playlists were exercised");
        require(combined.audio.events.size()==4,"click bindings from all selected objects survived");
    };
    const auto combinedId=assetIdFor("combined playlist fixture");
    AssetLibrary reopened(root);
    const auto applied=reopened.execute({{"action","asset.add"},{"id",combinedId}},empty,{});
    requireSuccess(applied,"mixed-scope asset applies from the saved package");
    require(applied.scene.has_value(),"saved package returned scene");
    verifyBindings(*applied.scene);
    verifyBindings(*saved.scene);
}
void managedCollection(const Path& root,const Path& original) {
    const auto profile=root/L"수명 😶";
    std::filesystem::create_directories(profile_detail::ioPath(profile/L"audio"));
    const auto hash=audioFileHash(original);
    const auto file=profile/L"audio"/(std::wstring(hash.begin(),hash.end())+L".wav");
    std::filesystem::copy_file(profile_detail::ioPath(original),profile_detail::ioPath(file));
    const auto unrelated=profile/L"audio"/L"사용자 자료.txt";
    {std::ofstream stream(profile_detail::ioPath(unrelated));stream<<"preserve";}
    registerProfileResources(profile,"scene",{});
    registerProfileResources(profile,"library",{});
    {
        const std::array<std::wstring,1> pins{file.wstring()};
        collectAudioAssets(profile,pins);
        require(std::filesystem::exists(profile_detail::ioPath(file)),"explicit audio root prevents collection");
    }
    {
        const auto lease=leaseAudioAsset(file);
        collectAudioAssets(profile,{});
        require(std::filesystem::exists(profile_detail::ioPath(file)),"live playback/decode lease prevents collection");
    }
    collectAudioAssets(profile,{});
    require(!std::filesystem::exists(profile_detail::ioPath(file)),"unreferenced unleased managed audio can be reclaimed");
    require(bytes(unrelated)=="preserve","audio collection preserves unrelated files");
    require(std::filesystem::exists(profile_detail::ioPath(original)),"audio collection never deletes the external original");
}
void componentReceipts() {
    auto state=initialScene();
    constexpr std::uint64_t epoch=7,loader=3;
    const FieldTarget target{state.sceneId,state.generation,epoch,1};
    const std::array<SceneObject,1> live{restoreObject(state.objects.front())};
    SceneEditSystem edits;
    SceneEditSystem::ReceiptSettlement settlement{state.generation,epoch,state.sceneId,false,{},S_OK,nullptr};
    const auto begin=[&] {
        require(edits.prepareImageReceiptAdmission(),"component receipt is admitted under existing bounded owner");
        return edits.beginComponentReceipt(target,loader);
    };
    const auto completion=[&](const FieldTarget& receipt) {
        const auto result=edits.queuedCompletion(receipt,state.sceneId,epoch,live,false,loader);
        require(result.has_value(),"component receipt can be queried after the editor closes");
        require(result->message.find(L"이미지")==std::wstring::npos,"component completion does not use image-specific text");
        return *result;
    };
    auto receipt=begin();
    require(completion(receipt).phase==ProjectEditPhase::Queued,"audio preparation starts as queued");
    edits.completeQueuedComposition(E_FAIL,settlement);
    require(SUCCEEDED(completion(receipt).code),"image/composition completion cannot settle a component receipt");
    edits.completeQueuedComponent(S_OK,settlement,false);
    auto result=completion(receipt);
    require(result.code==S_OK && !result.durable && result.phase==ProjectEditPhase::Queued,
        "same-generation component no-op succeeds without falsely claiming a durable write");
    edits.completeQueuedComponent(E_FAIL,settlement,false);
    require(completion(receipt).code==S_OK,"a component terminal result is settled only once");
    edits.completeQueuedSave(state.sceneId,state.generation,S_OK,epoch);
    require(completion(receipt).durable,"matching native writer acknowledgement settles a component save");
    edits.consumeReceipt(receipt);

    receipt=begin();settlement.durableState=&state;
    edits.completeQueuedComponent(S_OK,settlement,false);
    require(completion(receipt).durable,"matching durable snapshot settles a successful unchanged component request");
    edits.consumeReceipt(receipt);

    receipt=begin();settlement.durableState=nullptr;
    settlement.latestSaveGeneration=state.generation;settlement.saveError=E_ACCESSDENIED;
    edits.completeQueuedComponent(S_OK,settlement,true);
    require(completion(receipt).durable,"actual durable library acknowledgement is authoritative over an older writer failure");
    edits.consumeReceipt(receipt);settlement.latestSaveGeneration.reset();settlement.saveError=S_OK;

    receipt=begin();
    edits.completeQueuedComponent(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),settlement,false);
    result=completion(receipt);
    require(FAILED(result.code) && !result.durable && result.phase==ProjectEditPhase::Rejected,
        "failed audio import returns a terminal component failure");
    edits.consumeReceipt(receipt);

    receipt=begin();++settlement.workspaceEpoch;
    edits.completeQueuedComponent(S_OK,settlement,true);
    require(completion(receipt).code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
        "durable result for a replaced scene cannot settle the old component owner");
    edits.consumeReceipt(receipt);settlement.workspaceEpoch=epoch;

    SceneEditSystem bounded;std::vector<FieldTarget> receipts;
    for (unsigned index=0;index<64;++index) {
        require(bounded.prepareImageReceiptAdmission(),"bounded component receipt admission accepts its declared capacity");
        receipts.push_back(bounded.beginComponentReceipt(target,loader));
        bounded.completeQueuedComponent(S_OK,settlement,true);
    }
    require(!bounded.prepareImageReceiptAdmission(),"unconsumed component responses apply bounded backpressure");
    bounded.consumeReceipt(receipts.front());
    require(bounded.prepareImageReceiptAdmission(),"consuming a response releases its admission slot");
    const auto next=bounded.beginComponentReceipt(target,loader);
    require(next.operation>receipts.back().operation,"component receipt identities are not recycled");

    SceneEditSystem image;
    require(image.prepareImageReceiptAdmission(),"image regression receipt admits");
    const auto imageReceipt=image.beginImageReceipt(target,loader,true,true);
    image.completeQueuedComponent(E_FAIL,settlement,false);
    auto advanced=state;++advanced.generation;
    settlement.workspaceGeneration=advanced.generation;settlement.durableState=&advanced;
    image.completeQueuedComposition(S_OK,settlement);
    const auto imageResult=image.queuedCompletion(imageReceipt,state.sceneId,epoch,live,false,loader);
    require(imageResult && imageResult->durable && SUCCEEDED(imageResult->code),"component receipt routing preserves existing image completion");
}
}

int wmain(int argc,wchar_t** argv) {
    if (argc!=2) {std::cerr<<"Expected isolated absolute fixture root.\n";return 2;}
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try {
        require(SUCCEEDED(com),"test COM apartment initializes");
        const Path base(argv[1]);require(base.is_absolute(),"fixture root is absolute");
        const auto root=base/(L"audio-component-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
        std::filesystem::create_directories(profile_detail::ioPath(root/L"audio"));
        const auto original=root/L"원본 오디오 😶.wav";writeWave(original);
        const auto hash=audioFileHash(original);
        const auto managed=root/L"audio"/(std::wstring(hash.begin(),hash.end())+L".wav");
        std::filesystem::copy_file(profile_detail::ioPath(original),profile_detail::ioPath(managed));
        // This is a saved-content fixture, not an import test: no decoder or
        // output device may be needed merely to load/package an existing scene.
        require(verifyAudioAsset(managed,hash),"managed audio integrity verifies without a playback device");
        componentRoundtrip(root,managed);referencePins(managed);packageRoundtrip(root,managed);selectedPlaylistScopes(root/L"목록 조합 😶",managed);managedCollection(root,original);componentReceipts();
        require(bytes(original)==bytes(managed),"all component/library operations preserve the original audio");
        CoUninitialize();std::cout<<"Audio component/storage checks: "<<checks<<" passed\n";return 0;
    } catch (HRESULT code) {
        std::cerr<<"Audio component HRESULT: 0x"<<std::hex<<static_cast<unsigned long>(code)<<'\n';
    } catch (const std::exception& error) {std::cerr<<"Audio component failure: "<<error.what()<<'\n';}
    if (SUCCEEDED(com)) CoUninitialize();return 1;
}
