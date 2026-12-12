#include "native/domains/assets/asset_resource_repository.hpp"
#include "native/domains/assets/builtin_asset_identity.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/rendering/decoded_image.hpp"
#include "native/package_zip.hpp"
#include <windows.h>
#include <array>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <tuple>

namespace {
using namespace hud;
using nlohmann::json;
namespace fs=std::filesystem;
namespace repository=hud::asset_resource_repository;

unsigned checks{};
void check(bool passed,const char* explanation) {
    ++checks;
    if (!passed) throw std::runtime_error(explanation);
}

std::string read(const fs::path& path) {
    std::ifstream file(profile_detail::ioPath(path),std::ios::binary);
    if (!file) throw std::runtime_error("read isolated fixture bytes");
    return {std::istreambuf_iterator<char>(file),{}};
}

fs::path fixtureRoot(const fs::path& supplied) {
    const auto repositoryRoot=fs::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
    const auto allowed=profile_detail::normalized(repositoryRoot/L"out");
    const auto root=profile_detail::normalized(supplied);
    if (!supplied.is_absolute() || !profile_detail::within(allowed,root) || profile_detail::same(allowed,root) ||
        !root.filename().wstring().starts_with(L"native-asset-purge-")) throw E_ACCESSDENIED;
    profile_detail::ordinaryPath(allowed,root);
    return root;
}

void write(const fs::path& path,std::string_view data) {
    fs::create_directories(profile_detail::ioPath(path.parent_path()));
    profile_detail::write(path,std::string(data));
}

std::string digest(std::string_view data) {
    profile_detail::Digest hash;
    hash.add(data.data(),data.size());
    return hash.finish();
}

json registration(std::string id,std::string name,std::string runtimeFile,std::string hash) {
    return {{"assetId",std::move(id)},{"assetName","Fixture asset"},{"type","image"},{"name",std::move(name)},
        {"runtimeFile",std::move(runtimeFile)},{"sha256",std::move(hash)}};
}

void resourceOwnership(const fs::path& root) {
    constexpr std::string_view owned="verified retained payload",shared="payload independently registered by two assets";
    const auto fileName=std::string(64,'1')+".whasset";
    const auto sharedName=std::string(64,'2')+".whasset";
    const auto packageSharedName=std::string(64,'3')+".whasset";
    const auto ownedPath=repository::managedPath(root,"image",fileName,digest(owned));
    const auto sharedPath=repository::managedPath(root,"image",sharedName,digest(shared));
    const auto packageShared=repository::managedPath(root,"image",packageSharedName,digest(shared));
    const auto individual=root/L"images"/profile_detail::path(fileName);
    const auto original=root/L"user files"/L"원본 이미지.png";
    const auto personalHash=digest("personal audio bytes shared with package");
    const auto personalFile=personalHash+".wav";
    const auto personal=custom_resources::entry(root,"audio","personal.wav",personalHash,personalFile);
    write(ownedPath,owned); write(sharedPath,shared); write(packageShared,shared); write(individual,"standalone profile image");
    write(original,"personally supplied source"); write(personal.path,"personal audio bytes shared with package");
    {
        ProfileTransaction seed(root,"resource-ownership-fixture");
        custom_resources::writeIndex(root,{personal});
        repository::writeIndex(root,{{"format",repository::format},{"version",1},{"entries",json::array({
            registration("target","Exclusive",fileName,digest(owned)),registration("target","Shared",sharedName,digest(shared)),
            registration("target","Other package",packageSharedName,digest(shared)),
            registration("keeper","Shared",sharedName,digest(shared))})}});
        seed.prepare(); seed.commit();
    }
    const auto lease=leaseImageAsset(ownedPath);
    const auto originalIndex=read(repository::indexPath(root));
    const auto otherPackageSpelling=root/L"ASSET-RESOURCES"/packageShared.lexically_relative(root/L"asset-resources");
    const auto plan=repository::planRetirement(root,"target",{{"audio","Personal duplicate",personal.path}},{otherPackageSpelling});
    check(plan.files.size()==1 && plan.files.front().path==ownedPath,"only the exclusive retained file is listed");
    {
        ProfileTransaction transaction(root,"resource-plan-rollback");
        repository::stageRetirement(root,"target",plan);
        transaction.prepare(); transaction.rollback();
    }
    check(read(repository::indexPath(root))==originalIndex && read(ownedPath)==owned,"rollback retains repository rows and bytes");
    {
        ProfileTransaction transaction(root,"resource-plan-commit");
        repository::stageRetirement(root,"target",plan);
        transaction.prepare(); transaction.commit();
    }
    check(!fs::exists(profile_detail::ioPath(ownedPath)),"live rollback image lease permits journal retirement of exact retained file");
    const auto rows=repository::list(root);
    check(rows.size()==1 && rows.front().assetId=="keeper" && read(sharedPath)==shared && read(packageShared)==shared,
        "retire target rows while preserving independent registration and differently cased package ownership");
    check(read(individual)=="standalone profile image" && read(original)=="personally supplied source" &&
        read(personal.path)=="personal audio bytes shared with package", "standalone image, custom audio, and original remain intact");
    const auto protectedLease=leaseImageAsset(individual);
    bool rejected=false;
    {
        ProfileTransaction transaction(root,"standalone-image-lease");
        transaction.retirePath(individual);
        transaction.prepare();
        try { transaction.commit(); } catch (HRESULT) { rejected=true; }
    }
    check(rejected && read(individual)=="standalone profile image","ordinary image lease still prevents rename and deletion");
}

SavedObject rectangle(ObjectId id,const wchar_t* name,double x,double y) {
    SavedObject object;
    object.id=id; object.name=name; object.transform.x=x; object.transform.y=y;
    object.transform.width=32; object.transform.height=24;
    object.basic.rectangle.emplace();
    return object;
}

std::pair<std::string,ProbeState> registerAsset(const fs::path& root,ProbeState scene,const char* name) {
    initializeSceneIdentity(scene);
    AssetLibrary library(root);
    const auto result=library.execute({{"action","asset.saveSelection"},{"name",name}},scene,{scene.objects.front().id});
    if (FAILED(result.code) || !result.scene) {
        std::cerr<<"fixture registration "<<static_cast<std::int32_t>(result.code)<<" "<<profile_detail::utf8(result.message)<<'\n';
        throw std::runtime_error("register real local asset from a selected rectangle");
    }
    library.initializeAssetInstallOrder();
    library.initializeAssetResourceRepository();
    const auto metadata=json::parse(result.scene->libraryMetadata);
    return {metadata.at("instances").at(0).at("assetId").get<std::string>(),*result.scene};
}

LibraryWorkResult next(LibraryService& service) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(45);
    while (std::chrono::steady_clock::now()<deadline) {
        if (auto result=service.take()) return std::move(*result);
        if (service.stopped()) throw std::runtime_error("library worker stopped before result");
        service.waitForResult(std::chrono::milliseconds(25));
    }
    throw std::runtime_error("library worker request timeout");
}

void initialize(LibraryService& service) {
    const auto result=next(service);
    check(result.command.at("action")=="app.initialize" && result.terminal && SUCCEEDED(result.result.code) &&
        service.consume(result.requestId,result.internal),"isolated native worker initialized");
}

void submit(LibraryService& service,const ProbeState& scene,json command,const std::string& request,bool saved=true) {
    command["sceneId"]=scene.sceneId;
    command["expectedGeneration"]=stateWireUnsigned(scene.generation);
    command["requestId"]=request;
    ProbeState header;
    header.sceneId=scene.sceneId; header.generation=scene.generation;
    check(service.submit(command,std::move(header),{},{},{},SceneSnapshot::fromState(scene),{},{},saved),
        "submit permanent delete against frozen scene snapshot");
}

LibraryWorkResult terminal(LibraryService& service,const std::string& request) {
    auto result=next(service);
    check(result.requestId==request && result.terminal && service.consume(request),
        "consume the matching terminal response without a display candidate");
    if (FAILED(result.result.code)) std::cerr<<request<<": "<<result.result.errorCode<<" "<<result.result.diagnostics.dump()<<'\n';
    return result;
}

LibraryWorkResult invoke(LibraryService& service,const ProbeState& scene,json command,
                         std::string request,bool saved=true) {
    submit(service,scene,std::move(command),request,saved);
    return terminal(service,request);
}

json planSummary(const LibraryWorkResult& result) {
    check(!result.durable && SUCCEEDED(result.result.code) && !result.result.scene,"plan has no durable or scene side effect");
    for (const auto& row:result.result.diagnostics)
        if (row.is_object() && row.value("kind",std::string{})=="asset-permanent-delete-plan") return row;
    throw std::runtime_error("plan-not-found");
}

void unusedAsset(const fs::path& root,bool alreadySaved) {
    ProbeState source; source.objects.push_back(rectangle(1,L"Source",40,55));
    const auto [asset,ignored]=registerAsset(root,source,"Unused fixture asset");
    const auto state=root/L"probe-state.bin";
    const auto pkg=root/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40";
    ProbeState blank; initializeSceneIdentity(blank);
    if (alreadySaved) check(SUCCEEDED(saveProbeState(state,blank)),"write explicit prior empty scene");
    LibraryService service(nullptr,0,root,state);
    initialize(service);
    const auto plan=planSummary(invoke(service,blank,{{"action","asset.planDeletePermanently"},{"id",asset}},"plan-unused",alreadySaved));
    check(plan.at("canApply")==true && plan.at("objects").empty(),"unused asset plan has no scene objects");
    if (alreadySaved) fs::rename(profile_detail::ioPath(state),profile_detail::ioPath(root/L"prior-state.fixture"));
    const auto applied=invoke(service,blank,{{"action","asset.deletePermanently"},{"id",asset},{"planToken",plan.at("planToken")}},"apply-unused",alreadySaved);
    check(!fs::exists(profile_detail::ioPath(state)) && !applied.result.scene,"catalog-only request does not write a blank scene file");
    if (alreadySaved) check(!applied.durable && FAILED(applied.result.code) && fs::exists(profile_detail::ioPath(pkg)),
        "disappeared prior scene blocks deletion and keeps the installed package");
    else check(applied.durable && SUCCEEDED(applied.result.code) && !fs::exists(profile_detail::ioPath(pkg)),
        "fresh blank scene permits durable catalog-only deletion");
}

void activeAsset(const fs::path& root) {
    ProbeState source; source.objects.push_back(rectangle(1,L"Managed owner",100,120));
    auto [asset,scene]=registerAsset(root,source,"Active fixture asset");
    scene.objects.push_back(rectangle(2,L"Personal attached object",15,27));
    scene.links.push_back({1,2});
    scene.nextObjectId=3;
    scene.generation=4;
    const auto state=root/L"probe-state.bin";
    const auto catalog=root/L"library"/L"catalog.json";
    const auto manifest=root/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40"/L"manifest.json";

    ProbeState blank;
    initializeSceneIdentity(blank);
    check(SUCCEEDED(saveVerifiedProbeState(state,blank)),"persist the unused asset's initial scene");
    LibraryService service(nullptr,0,root,state);
    initialize(service);
    const auto builtin=invoke(service,blank,{{"action","asset.planDeletePermanently"},
        {"id",std::string(builtin_asset::id)}},"builtin-delete-plan");
    check(!builtin.durable && builtin.result.errorCode=="BUILTIN_ASSET_APP_OWNED","native worker rejects removal of the built-in asset");
    const json request={{"action","asset.planDeletePermanently"},{"id",asset}};
    const auto initial=planSummary(invoke(service,blank,request,"unused-before-edit"));
    check(initial.at("canApply")==true,"check currently unused asset before a later scene edit");

    // Keep the scene identity and submit the newly approved, persisted generation.
    scene.sceneId=blank.sceneId;
    check(SUCCEEDED(saveVerifiedProbeState(state,scene)),"persist the active owner and attached independent object");
    const auto saved=loadProbeState(state);
    check(SUCCEEDED(saved.code) && saved.found,"read the edited scene back before testing the old token");
    const auto originalScene=read(state),originalCatalog=read(catalog),originalManifest=read(manifest);
    const auto unchanged=[&] { return read(state)==originalScene && read(catalog)==originalCatalog && read(manifest)==originalManifest; };
    const auto apply=[&](const json& plan,std::string requestId) {
        return invoke(service,saved.state,{{"action","asset.deletePermanently"},{"id",asset},
            {"planToken",plan.at("planToken")}},std::move(requestId));
    };
    const auto stale=apply(initial,"stale-after-scene-edit");
    check(!stale.durable && stale.result.errorCode=="ASSET_PERMANENT_DELETE_PLAN_CHANGED" && unchanged(),
        "an old unused token cannot delete after the approved scene gained an asset object");
    const auto blockedPlan=planSummary(invoke(service,saved.state,request,"active-delete-plan"));
    check(blockedPlan.at("canApply")==false && blockedPlan.at("blockers").at(0).at("kind")=="current-object" &&
        blockedPlan.at("resources").empty() && unchanged(),"fast plan blocks the active asset without scanning retirement candidates");
    const auto blocked=apply(blockedPlan,"apply-confirmed-active");
    check(!blocked.durable && blocked.result.errorCode=="ASSET_PERMANENT_DELETE_BLOCKED" && unchanged(),
        "even the current token preserves the active owner, attached object, catalog, and package");
}

std::string quietWave() {
    constexpr std::uint32_t pcmBytes=9600;
    std::string wave(44+pcmBytes,'\0');
    const auto setValue=[&](std::size_t offset,std::uint32_t value,unsigned bytes) {
        for (unsigned byte=0;byte<bytes;++byte) wave[offset+byte]=static_cast<char>((value>>(byte*8))&0xff);
    };
    wave.replace(0,4,"RIFF"); setValue(4,36+pcmBytes,4); wave.replace(8,4,"WAVE");
    wave.replace(12,4,"fmt "); setValue(16,16,4); setValue(20,1,2); setValue(22,1,2);
    setValue(24,48000,4); setValue(28,96000,4); setValue(32,2,2); setValue(34,16,2);
    wave.replace(36,4,"data"); setValue(40,pcmBytes,4);
    return wave;
}

bool journalIsPrepared(const fs::path& journals) {
    if (!fs::is_directory(profile_detail::ioPath(journals))) return false;
    for (const auto& entry:fs::directory_iterator(profile_detail::ioPath(journals))) {
        const auto file=CreateFileW((entry.path()/L"journal.json").c_str(),GENERIC_READ,
            FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) continue;
        std::array<char,16384> buffer;
        DWORD count{};
        const auto read=ReadFile(file,buffer.data(),static_cast<DWORD>(buffer.size()),&count,nullptr);
        CloseHandle(file);
        if (!read) continue;
        const auto journal=json::parse(buffer.begin(),buffer.begin()+count,nullptr,false);
        if (journal.is_object() && journal.value("operation",std::string{})=="cancel-unused-delete" &&
            journal.value("phase",std::string{})=="prepared") return true;
    }
    return false;
}

void mediaOwnerRetirement(const fs::path& root) {
    const auto original=root/L"fixture-media"/L"파일.wav";
    const auto wave=quietWave();
    write(original,wave);
    const auto managed=importAudioAsset(root,original);
    ProbeState source;
    auto item=rectangle(1,L"Former media owner",50,60);
    item.basic.audioPlayback=AudioPlaybackComponent{managed.wstring(),{}};
    source.audio.events.push_back({1,PlaybackEvent::Click});
    source.objects.push_back(std::move(item));
    const auto [asset,ignored]=registerAsset(root,source,"Playback asset");
    const auto state=root/L"probe-state.bin",catalog=root/L"library"/L"catalog.json";
    const auto manifest=root/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40"/L"manifest.json";
    const auto journals=root/L".transactions";
    ProbeState blank;
    initializeSceneIdentity(blank);
    check(SUCCEEDED(saveVerifiedProbeState(state,blank)),"save an independent blank scene before retiring package audio");
    const auto saved=loadProbeState(state);
    check(SUCCEEDED(saved.code) && saved.found && saved.state.objects.empty(),"cold-read the approved blank scene");
    const auto before=read(state),beforeCatalog=read(catalog),beforeManifest=read(manifest);
    const auto unchanged=[&] {
        return read(state)==before && read(catalog)==beforeCatalog && read(manifest)==beforeManifest && read(managed)==wave;
    };
    const auto cleanJournal=[&] {
        const auto path=profile_detail::ioPath(journals);
        return !fs::exists(path) || fs::is_empty(path);
    };
    {
        LibraryService service(nullptr,0,root,state);
        initialize(service);
        const auto plan=planSummary(invoke(service,saved.state,{{"action","asset.planDeletePermanently"},
            {"id",asset}},"media-delete-plan"));
        check(plan.at("canApply")==true && plan.at("resources").empty(),"fast plan identifies no current usage");
        const json apply={{"action","asset.deletePermanently"},{"id",asset},{"planToken",plan.at("planToken")}};
        auto audioLease=leaseAudioAsset(managed);
        constexpr auto cancelId="cancel-unused-delete";
        submit(service,saved.state,apply,cancelId);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
        while (!journalIsPrepared(journals) && std::chrono::steady_clock::now()<deadline && !service.workerIdle())
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        check(journalIsPrepared(journals) && service.cancel(cancelId),"cancel after journal prepare while the media lease prevents commit");
        const auto canceled=terminal(service,cancelId);
        check(canceled.result.code==HRESULT_FROM_WIN32(ERROR_CANCELLED) && !canceled.durable && !canceled.result.scene &&
            unchanged() && cleanJournal(),"cancellation restores isolated files and consumes the unfinished journal");
        audioLease.reset();

        const auto handle=CreateFileW(profile_detail::ioPath(catalog).c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        struct CatalogLock { HANDLE handle; ~CatalogLock() { if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle); } };
        {
            CatalogLock lock{handle};
            check(lock.handle!=INVALID_HANDLE_VALUE,"hold isolated catalog against final rename");
            const auto failed=invoke(service,saved.state,apply,"locked-catalog-delete");
            check(FAILED(failed.result.code) && !failed.durable && !failed.result.scene &&
                std::ranges::any_of(failed.result.diagnostics,[](const json& row) {
                    return row.value("phase",std::string{})=="commit" && row.value("step",std::string{})=="move-before" &&
                        row.value("hresult",std::int32_t{})==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION);
                }) && unchanged() && cleanJournal(),
                "failure during journal commit restores catalog, scene and already moved package and audio");
        }
    }
    {
        LibraryService service(nullptr,0,root,state);
        initialize(service);
        check(unchanged() && cleanJournal(),"cold worker opens the restored profile with original bytes and no abandoned journal");
        const auto plan=planSummary(invoke(service,saved.state,{{"action","asset.planDeletePermanently"},
            {"id",asset}},"plan-after-rollback"));
        const auto applied=invoke(service,saved.state,{{"action","asset.deletePermanently"},{"id",asset},
            {"planToken",plan.at("planToken")}},"media-delete-durable");
        check(SUCCEEDED(applied.result.code) && applied.durable && !applied.result.scene &&
            !fs::exists(profile_detail::ioPath(managed)) && !fs::exists(profile_detail::ioPath(manifest)) &&
            read(original)==wave && read(state)==before && cleanJournal(),
            "durable retry removes only installed package and exclusive audio, preserving the original and scene bytes");
    }
    LibraryService service(nullptr,0,root,state);
    initialize(service);
    const auto cards=json::parse(read(catalog));
    check(std::ranges::none_of(cards.at("assets"),[&](const json& card) {return card.at("id")==asset;}),
        "cold worker no longer exposes the deleted catalog registration");
}
#include "native_asset_permanent_delete_blockers.hpp"
}

int wmain(int argc,wchar_t** argv) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    fs::path root;
    bool owns=false,passed=false;
    try {
        if (FAILED(com) || argc!=2) throw E_INVALIDARG;
        root=fixtureRoot(argv[1]);
        check(!fs::exists(profile_detail::ioPath(root)),"fixture creates a dedicated unused profile root");
        fs::create_directories(profile_detail::ioPath(root)); owns=true;
        resourceOwnership(root/L"resources");
        unusedAsset(root/L"unused-blank",false);
        unusedAsset(root/L"unused-disappeared",true);
        activeAsset(root/L"active");
        mediaOwnerRetirement(root/L"audio-lease");
        namedAssetDeletionBlockers(root/L"named-dependencies");
        installedFolderBlocksAssetDeletion(root/L"folder-dependency");
        presetLaunchBlocksAssetDeletion(root/L"preset-launch-dependency");
        passed=true;
    } catch (const std::exception& error) { std::cerr<<"check "<<checks<<": "<<error.what()<<'\n'; }
      catch (const std::wstring& error) { std::cerr<<"check "<<checks<<": "<<profile_detail::utf8(error)<<'\n'; }
      catch (HRESULT code) { std::cerr<<"check "<<checks<<": HRESULT "<<std::hex<<code<<'\n'; }
      catch (...) { std::cerr<<"check "<<checks<<": unexpected failure\n"; }
    if (owns) try { profile_detail::removeOwned(root.parent_path(),root); }
    catch (...) { std::cerr<<"could not remove isolated fixture profile\n"; passed=false; }
    if (SUCCEEDED(com)) CoUninitialize();
    std::cout<<checks<<" focused native asset deletion checks, "<<(passed?"passed":"failed")<<'\n';
    return passed?0:1;
}
