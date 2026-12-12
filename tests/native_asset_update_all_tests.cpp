#include <windows.h>
#include <objbase.h>
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
using namespace hud;
using Json=nlohmann::json;
namespace fs=std::filesystem;
Json findings=Json::array(),operationResults=Json::array(),activeOperation=Json::object();
bool reportReady{};

void check(bool passed,const char* message) {
    findings.push_back({{"passed",passed},{"message",message}});
    if (!passed) throw std::runtime_error(message);
}

std::string bytes(const fs::path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    if (!input) throw std::runtime_error("read isolated fixture file");
    return {std::istreambuf_iterator<char>(input),{}};
}

void write(const fs::path& path,const Json& value) {
    std::ofstream output(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc);
    output<<value.dump(2);
    output.flush();
    if (!output) throw std::runtime_error("write isolated fixture JSON");
}

void recordResult(const char* stage,const Json& command,const LibraryResult& result) {
    operationResults.push_back({{"stage",stage},{"action",command.at("action")},
        {"hresult",static_cast<long>(result.code)},{"status",result.status},{"message",profile_detail::utf8(result.message)},
        {"diagnostics",result.diagnostics},{"conflicts",result.conflicts}});
}

#if HUD_USER_BUILD
void recordWorkResult(const char* stage,const LibraryWorkResult& result) {
    recordResult(stage,result.command,result.result);
    operationResults.back()["phase"]=result.phase;
    operationResults.back()["durable"]=result.durable;
    operationResults.back()["rollback"]=result.rollback;
}

LibraryWorkResult next(LibraryService& service) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    do {
        if (auto result=service.take()) return std::move(*result);
        if (service.stopped()) throw std::runtime_error("fixture service stopped before response");
        service.waitForResult(std::chrono::milliseconds(20));
    } while (std::chrono::steady_clock::now()<deadline);
    throw std::runtime_error("fixture service response timeout");
}

void initialize(LibraryService& service) {
    const auto result=next(service);
    recordWorkResult("initialize USER library",result);
    check(result.terminal&&SUCCEEDED(result.result.code)&&result.command.at("action")=="app.initialize"&&
        service.consume(result.requestId,result.internal),"initialize and consume USER library");
}

const SavedObject& object(const ProbeState& scene,ObjectId id) {
    for (const auto& value:scene.objects) if (value.id==id) return value;
    throw std::runtime_error("fixture object missing");
}
#endif

Json metadata(const ProbeState& scene) { return Json::parse(scene.libraryMetadata); }
ObjectId runtime(const ProbeState& scene,const std::string& instanceId,ObjectId stable) {
    const auto info=metadata(scene);
    for (const auto& instance:info.at("instances"))
        if (instance.at("id")==instanceId) return stateUnsigned(instance.at("elements").at(std::to_string(stable)));
    throw std::runtime_error("fixture instance missing");
}

fs::path isolatedRoot(const wchar_t* name) {
    const auto project=fs::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
    const auto allowed=profile_detail::normalized(project/L"out"/L"ns");
    const auto root=profile_detail::normalized(fs::path(name));
    if (!fs::path(name).is_absolute() || root==allowed || !profile_detail::within(allowed,root) ||
        !root.filename().wstring().starts_with(L"native-asset-update-all-"))
        throw std::runtime_error("requires an absolute isolated out/ns/native-asset-update-all-* profile");
    profile_detail::ordinaryPath(allowed,root);
    return root;
}

Json fixturePrefab(const char* id) {
    return {{"id",id},{"name",{{"ko-KR","Legacy rectangle"},{"en-US","Legacy rectangle"}}},
        {"components",Json::array({"rectangle","edit-exposure"})}};
}

SavedObject fixturePrefabObject(ObjectId id,const char* prefab) {
    return edit_mode::instantiatePrefab(edit_mode::detail::parsePrefab(fixturePrefab(prefab)),id,{},false);
}

#if !HUD_USER_BUILD
std::string fixtureDigest(const Json& value) {
    const auto serialized=value.dump();
    profile_detail::Digest hash;
    hash.add(serialized.data(),serialized.size());
    return hash.finish();
}

std::string fixturePrefabDigest() {
    ProbeState templateScene;
    templateScene.objects.push_back(fixturePrefabObject(1,"old-recipe"));
    auto object=contentSceneProjection(templateScene).at("objects").at(0);
    object.at("transform").erase("blockEditInput");
    auto& exposure=object.at("components").at("basic").at(componentJsonKey(ComponentType::EditExposure));
    if (exposure.empty()) exposure={{"ignoreSelection",false}};
    return fixtureDigest({{"object",object},{"requiredObjects",Json::array()},
        {"controls",Json::array()},{"resources",Json::object()}});
}

Json writeUpdateSource(const fs::path& source,const std::string& asset,unsigned revision) {
    fs::create_directories(profile_detail::ioPath(source/L"scripts"));
    const bool newest=revision==40;
    ProbeState scene;
    for (ObjectId id=1;id<=(newest?1u:2u);++id) {
        auto object=SceneObject::create(id);
        object.name=id==2?L"Retired default":newest?L"New default":L"Old default";
        object.basic.rectangle.emplace();
        setObjectSize(object,newest?56:48,36);
        scene.objects.push_back(saveObject(object));
    }
    scene.nextObjectId=3;
    auto declared=contentSceneProjection(scene).at("objects");
    Json order=Json::array(),elements=Json::object();
    for (auto& object:declared) {
        order.push_back(object.at("id"));
        auto& transform=object.at("transform");
        auto placement=Json::object();
        for (const auto* field:{"x","y","scale","rotation","active","position","loadOrder","sortingLayer",
                "width","height","sizeExplicit","behindDesktopIcons"}) {
            placement[field]=transform.at(field);
            transform.erase(field);
        }
        transform.erase("monitorId");
        auto& rectangle=object.at("components").at("basic").at("rectangle");
        rectangle.erase("width");
        rectangle.erase("height");
        elements[std::to_string(stateUnsigned(object.at("id")))]=std::move(placement);
    }
    Json editMode={{"version",1},{"emptyMenu",Json::array()},{"objectMenu",Json::array()},
        {"anchors",Json::array()},{"prefabs",newest?Json::array({fixturePrefab("new-recipe")}):
            Json::array({fixturePrefab("old-recipe"),fixturePrefab("removed-recipe")})}};
    if (newest) editMode["previousPrefabIds"]={{"old-recipe","new-recipe"}};
    if (revision>38) {
        auto retained=Json::array();
        const auto digest=fixturePrefabDigest();
        for (unsigned old=38;old<revision;++old) for (const auto* prefab:{"old-recipe","removed-recipe"})
            retained.push_back({{"sourceRevision",old},{"prefabId",prefab},{"hash",digest}});
        editMode["retainedDefinitions"]=std::move(retained);
    }
    const Json script={{"format","WallpaperHUD.AssetScript"},{"version",4},{"id","main"},{"objects",declared},
        {"links",Json::array()},{"userControls",Json::array()},{"editMode",std::move(editMode)}};
    const auto dev="r1.dev."+std::to_string(revision);
    const Json logical={{"scripts",Json::array({{{"id","main"},{"order",0u},{"path","scripts/main.ascrt"},{"sha256",fixtureDigest(script)}}})},
        {"layouts",Json::array({{{"id","default"},{"name","Default"},{"elements",std::move(elements)}}})},
        {"runtime",{{"engine","wallpaper-hud"},{"version",1}}},{"resources",Json::array()},
        {"nextStableId",3},{"objectOrder",std::move(order)}};
    auto manifest=logical;
    manifest.update(Json{{"format","WallpaperHUD.Asset"},{"version",12},{"assetId",asset},{"devRevision",dev},
        {"revision",revision},{"scene","scene.bin"},{"legacyGroupFields",false},{"name","Asset update fixture"},
        {"hash",fixtureDigest(logical)},{"contentContract",{{"schemaVersion",1},{"origin",{{"kind","local"}}},
            {"requirements",{{"engine","wallpaper-hud"},{"apiVersion",1},{"requiredCapabilities",Json::array({
                "native-objects","solid-rectangles","asset-layouts","asset-object-order","asset-script-ascrt",
                "asset-script-user-controls","asset-public-definitions","paint-order-input"})}}}}}});
    write(source/L"scripts"/L"main.ascrt",script);
    write(source/L"manifest.json",manifest);
    return {{"assetId",asset},{"devRevision",dev},{"hash",manifest.at("hash")}};
}

void prepareUpdateAll(const fs::path& root) {
    check(!fs::exists(profile_detail::ioPath(root)),"update fixture never overwrites a prior profile");
    fs::create_directories(profile_detail::ioPath(root));
    reportReady=true;
    LibraryManager library(root/L"update-authoring");
    ProbeState scene;
    initializeSceneIdentity(scene);
    const auto accept=[&](const char* stage,Json command) {
        const auto result=library.execute(command,scene,{});
        recordResult(stage,command,result);
        check(SUCCEEDED(result.code),"native authoring operation succeeded");
    };
    const std::string asset="isolated-asset-update";
    Json pin;
    for (const auto revision:{38u,39u,40u}) {
        const auto source=root/(L"source-"+std::to_wstring(revision));
        pin=writeUpdateSource(source,asset,revision);
        accept("compile and install isolated source",{{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
        const auto archive=root/(revision==40?L"latest.hudasset":L"revision-"+std::to_wstring(revision)+L".hudasset");
        accept("export checked exact archive",{{"action","asset.exportLocal"},{"id",asset},
            {"devRevision",pin.at("devRevision")},{"path",profile_detail::utf8(archive.wstring())}});
    }
    write(root/L"update-fixture.json",{{"assetId",asset},{"kept",1},{"retired",2},{"targetPin",std::move(pin)}});
}
#else
void runUpdateAll(const fs::path& root) {
    const auto fixture=Json::parse(bytes(root/L"update-fixture.json"));
    const auto asset=fixture.at("assetId").get<std::string>();
    const auto profile=root/L"update-consumer",state=profile/L"scene.bin";
    const auto catalog=profile/L"library"/L"catalog.json";
    const auto latest=profile/L"library"/L"assets"/profile_detail::path(asset)/L"versions"/L"40";
    check(!fs::exists(profile_detail::ioPath(profile)),"update consumer uses an unused profile");
    fs::create_directories(profile_detail::ioPath(profile));
    reportReady=true;
    ProbeState current;
    initializeSceneIdentity(current);
    check(SUCCEEDED(saveProbeState(state,current)),"seed update consumer scene");
    auto service=std::make_unique<LibraryService>(nullptr,0,profile,state);
    initialize(*service);
    unsigned sequence{};
    const auto invoke=[&](Json command,HRESULT acknowledgement=S_OK,bool blockSave=false,std::vector<ObjectId> selection={}) {
        const auto request="asset-update-fixture-"+std::to_string(++sequence);
        command["requestId"]=request;
        if (!command.contains("expectedGeneration")) command["expectedGeneration"]=current.generation;
        command["sceneId"]=current.sceneId;
        activeOperation={{"stage","update request"},{"command",command}};
        check(service->submit(command,current,std::move(selection)),"USER service admits isolated scene request");
        auto result=next(*service);
        if (!result.terminal) {
            recordWorkResult("asset update prepared",result);
            check(result.requestId==request&&result.phase=="prepared"&&!result.durable,"scene enters prepared phase first");
            HANDLE locked=INVALID_HANDLE_VALUE;
            if (blockSave) {
                locked=CreateFileW(profile_detail::ioPath(state).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
                check(locked!=INVALID_HANDLE_VALUE,"lock only the isolated scene file during commit");
            }
            const bool accepted=service->ack(request,acknowledgement);
            try { result=next(*service); }
            catch (...) { if (locked!=INVALID_HANDLE_VALUE) CloseHandle(locked); throw; }
            if (locked!=INVALID_HANDLE_VALUE) CloseHandle(locked);
            check(accepted,"acknowledge the prepared fixture result");
        }
        recordWorkResult("asset update terminal",result);
        check(result.requestId==request&&result.terminal&&service->consume(request),"consume corresponding terminal result");
        if (result.durable&&result.result.scene) {
            const auto saved=loadProbeState(state);
            check(saved.found&&SUCCEEDED(saved.code)&&saved.state.generation==result.committedRevision,"reload committed scene from disk");
            current=saved.state;
        }
        return result;
    };
    const auto archivePath=[&](const wchar_t* name){return profile_detail::utf8((root/name).wstring());};
    const auto emptyScene=bytes(state);
    const auto emptyCatalog=fs::exists(profile_detail::ioPath(catalog))?std::optional(bytes(catalog)):std::nullopt;
    Json emptyRequest={{"action","asset.planUpdateAll"},{"id",asset},{"targetPin",fixture.at("targetPin")},
        {"path",archivePath(L"latest.hudasset")}};
    const auto emptyPlan=invoke(emptyRequest);
    const auto& emptySummary=emptyPlan.result.diagnostics.at(0);
    check(SUCCEEDED(emptyPlan.result.code)&&emptySummary.at("instances").empty()&&emptySummary.at("objects").empty(),
        "plan an exact local package against a scene with no update targets");
    emptyRequest["action"]="asset.updateAll";
    emptyRequest["planToken"]=emptySummary.at("planToken");
    const auto emptyApply=invoke(emptyRequest);
    const auto catalogAfterEmpty=fs::exists(profile_detail::ioPath(catalog))?std::optional(bytes(catalog)):std::nullopt;
    check(SUCCEEDED(emptyApply.result.code)&&emptyApply.durable&&!emptyApply.result.scene&&
        bytes(state)==emptyScene&&catalogAfterEmpty==emptyCatalog&&!fs::exists(profile_detail::ioPath(latest)),
        "applying an empty update does not install the supplied archive or change the scene");
    const auto import=[&](const wchar_t* name,bool catalogOnly) {
        const auto result=invoke({{"action","asset.importLocal"},{"path",archivePath(name)},{"catalogOnly",catalogOnly}});
        check(SUCCEEDED(result.result.code)&&result.durable,"register verified historical archive");
    };
    import(L"revision-38.hudasset",false);
    import(L"revision-39.hudasset",true);
    check(metadata(current).at("instances").size()==1,"registration alone preserves existing placement");
    const auto repeat=invoke({{"action","asset.add"},{"id",asset},{"revision",38}});
    check(SUCCEEDED(repeat.result.code)&&metadata(current).at("instances").size()==1,"readding an active asset does not duplicate it");
    // Construct a legacy save by concatenating independently authored scenes.
    ProbeState separate;
    initializeSceneIdentity(separate);
    separate.nextObjectId=current.nextObjectId;
    const auto second=LibraryManager(profile).execute({{"action","asset.add"},{"id",asset},{"revision",39}},separate,{});
    check(SUCCEEDED(second.code)&&second.scene,"place historical revision in a separate scene");
    auto legacy=metadata(current);
    legacy.at("instances").push_back(metadata(*second.scene).at("instances").front());
    current.objects.insert(current.objects.end(),second.scene->objects.begin(),second.scene->objects.end());
    current.links.insert(current.links.end(),second.scene->links.begin(),second.scene->links.end());
    current.nextObjectId=second.scene->nextObjectId;
    current.libraryMetadata=legacy.dump();
    const auto source=metadata(current).at("instances");
    const auto firstId=source.at(0).at("id").get<std::string>(),secondId=source.at(1).at("id").get<std::string>();
    const auto kept=stateUnsigned(fixture.at("kept")),retired=stateUnsigned(fixture.at("retired"));
    const auto firstObject=runtime(current,firstId,kept),secondObject=runtime(current,secondId,kept);
    const auto secondLocalX=object(current,secondObject).transform.x;
    const auto retiredObject=runtime(current,firstId,retired);
    const auto deletedObject=runtime(current,secondId,retired);
    for (auto& value:current.objects) {
        if (value.id==firstObject) {value.name=L"Personal name";value.transform.x=123;}
        if (value.id==retiredObject) value.name=L"Edited retired object";
        if (value.id==secondObject) value.transform.x=secondLocalX+17;
    }
    std::erase_if(current.objects,[&](const SavedObject& value){return value.id==deletedObject;});
    auto info=metadata(current);
    info.at("instances").at(1).at("elements").erase(std::to_string(retired));
    info.at("instances").at(1)["tombstones"]=Json::array({retired});
    current.libraryMetadata=info.dump();
    const auto detachedId=current.nextObjectId++;
    auto legacyObject=fixturePrefabObject(detachedId,"removed-recipe");
    legacyObject.name=L"Personal legacy object";
    legacyObject.transform.x=271;
    current.objects.push_back(std::move(legacyObject));
    current.links.push_back({firstObject,detachedId});
    const auto renamedId=current.nextObjectId++;
    auto renamed=fixturePrefabObject(renamedId,"old-recipe");
    renamed.name=L"Edited alias";
    renamed.transform.x=312;
    current.objects.push_back(std::move(renamed));
    const auto personalParentId=current.nextObjectId++;
    auto personalParent=SceneObject::create(personalParentId);
    personalParent.object.x=100;
    personalParent.object.active=false;
    current.objects.push_back(saveObject(personalParent));
    current.links.push_back({personalParentId,secondObject});
    edit_mode::SceneEdits legacyEdits;
    legacyEdits.objects.emplace(detachedId,edit_mode::ObjectOrigin{firstId,{asset,38,"removed-recipe"}});
    legacyEdits.objects.emplace(renamedId,edit_mode::ObjectOrigin{secondId,{asset,39,"old-recipe"}});
    edit_mode::writeSceneEdits(current,legacyEdits);
    check(SUCCEEDED(saveProbeState(state,current)),"save isolated personal changes");
    const auto originalScene=bytes(state),originalCatalog=bytes(catalog);
    const auto unchanged=[&] {return bytes(state)==originalScene&&bytes(catalog)==originalCatalog&&
        !fs::exists(profile_detail::ioPath(latest));};
    Json request={{"action","asset.planUpdateAll"},{"id",asset},{"targetPin",fixture.at("targetPin")},
        {"path",archivePath(L"latest.hudasset")},{"expectedGeneration",current.generation}};
    const auto planned=invoke(request);
    check(SUCCEEDED(planned.result.code)&&!planned.durable&&unchanged(),"plan reads exact package without publishing it");
    const auto& plan=planned.result.diagnostics.at(0);
    check(plan.at("kind")=="asset-update-all-plan"&&plan.at("instances").size()==1&&
        plan.at("instances").at(0).at("instanceId")==secondId&&
        plan.at("personalized").size()==1&&stateUnsigned(plan.at("personalized").at(0).at("objectId"))==detachedId,
        "plan updates the newer keeper and personalizes the unmatched origin");
    request["action"]="asset.updateAll";
    request["planToken"]=plan.at("planToken");
    auto stale=request;
    stale["expectedGeneration"]=current.generation+1;
    const auto staleResult=invoke(std::move(stale));
    check(FAILED(staleResult.result.code)&&!staleResult.durable&&unchanged(),"stale generation cannot apply the plan");
    auto wrongToken=request;
    auto& token=wrongToken.at("planToken").get_ref<std::string&>();
    token.front()=token.front()=='a'?'b':'a';
    const auto tokenMismatch=invoke(std::move(wrongToken));
    check(FAILED(tokenMismatch.result.code)&&!tokenMismatch.durable&&unchanged(),"a stale plan token does not publish staged files");
    const auto displayFailure=invoke(request,E_FAIL);
    check(FAILED(displayFailure.result.code)&&!displayFailure.durable&&unchanged(),"display failure rolls back package, catalog and scene");
    const auto saveFailure=invoke(request,S_OK,true);
    check(FAILED(saveFailure.result.code)&&!saveFailure.durable&&unchanged(),"save failure rolls back package, catalog and scene");
    const auto applied=invoke(request);
    check(SUCCEEDED(applied.result.code)&&applied.durable&&applied.result.scene,"all targets commit together once");
    for (const auto& entry:metadata(current).at("instances"))
        check(entry.at("devRevision")==fixture.at("targetPin").at("devRevision")&&entry.at("hash")==fixture.at("targetPin").at("hash"),
            "every durable instance uses the exact latest pin");
    check(metadata(current).at("instances").size()==1&&runtime(current,secondId,kept)==secondObject&&
        object(current,secondObject).name==L"Personal name"&&
        std::ranges::none_of(current.objects,[&](const auto& value){return value.id==firstObject;}),
        "the newer instance keeps its ID and inherits the older nonconflicting name");
    check(object(current,secondObject).transform.x==secondLocalX+17&&object(current,secondObject).transform.active&&
        object(current,secondObject).transform.width==56&&object(current,personalParentId).transform.x==100&&
        std::ranges::find(current.links,ObjectLink{personalParentId,secondObject})!=current.links.end(),
        "an updated authored root keeps its pose and own Active under a hidden personal parent while taking the new default width");
    check(std::none_of(current.objects.begin(),current.objects.end(),[&](const SavedObject& value){return value.id==retiredObject;}),
        "edited retired default is removed from the active scene");
    check(metadata(current).at("instances").at(0).at("tombstones")==Json::array({retired})&&
        std::none_of(current.objects.begin(),current.objects.end(),[&](const SavedObject& value){return value.id==deletedObject;}),
        "already deleted defaults stay deleted and retain their tombstones");
    check(object(current,detachedId).name==L"Personal legacy object"&&object(current,detachedId).transform.x==271&&
        object(current,detachedId).basic.rectangle.has_value()&&
        !edit_mode::readSceneEdits(current.libraryMetadata).objects.contains(detachedId)&&
        std::any_of(current.links.begin(),current.links.end(),[&](const auto& link){
            return link.parent==secondObject&&link.child==detachedId;
        }),"an unmatched legacy origin keeps its ID, appearance and link as a personal object");
    const auto& renamedObject=object(current,renamedId);
    const auto updatedOrigins=edit_mode::readSceneEdits(current.libraryMetadata);
    check(updatedOrigins.objects.at(renamedId).source==edit_mode::PrefabSource{asset,40,"new-recipe"}&&
        renamedObject.name==L"Edited alias"&&renamedObject.transform.x==312,"a latest-side alias rebases exact prefab identity and preserves edits");
    const auto committedScene=bytes(state),committedCatalog=bytes(catalog);
    service.reset();
    service=std::make_unique<LibraryService>(nullptr,0,profile,state);
    initialize(*service);
    const auto replay=invoke(request);
    check(SUCCEEDED(replay.result.code)&&replay.durable&&!replay.result.scene&&
        bytes(state)==committedScene&&bytes(catalog)==committedCatalog,"identical replay is durable after restart without replacing scene or catalog");

    const auto saveShelf=[&](const char* name,std::vector<ObjectId> selection) {
        const auto saved=invoke({{"action","objectLibrary.save"},{"name",name}},S_OK,false,std::move(selection));
        check(SUCCEEDED(saved.result.code)&&saved.durable,"save selection to the isolated object library");
        return LibraryManager(profile).model().at("objectLibrary").at("rows").front().at("id").get<std::string>();
    };
    const auto addShelf=[&](const std::string& item,int x) {
        const auto result=invoke({{"action","objectLibrary.add"},{"id",item},
            {"placement",{{"x",x},{"y",160},{"monitor",""}}}});
        check(SUCCEEDED(result.result.code)&&result.durable&&result.result.scene,"place a saved selection");
        check(metadata(current).at("instances").size()==1,"saved selections share the existing asset instance");
        return result.result.diagnostics.at(0).at("selection");
    };
    const auto shelfObject=saveShelf("Shelf object",{renamedId});
    const auto copy=stateUnsigned(addShelf(shelfObject,80).at(0));
    check(copy!=renamedId&&object(current,copy).name==object(current,renamedId).name,"shelf object gets an independent ID");
    const auto shelfGroup=saveShelf("Shelf group",{renamedId,copy});
    const auto groupA=addShelf(shelfGroup,120),groupB=addShelf(shelfGroup,360);
    const auto finalEdits=edit_mode::readSceneEdits(current.libraryMetadata);
    check(groupA.size()==2&&groupB.size()==2&&finalEdits.groups.size()==2,
        "repeated shelf groups are independent and keep their two selected members");
    std::set<ObjectId> copies{renamedId,copy};
    for (const auto* group:{&groupA,&groupB}) for (const auto& row:*group) {
        const auto id=stateUnsigned(row);
        check(copies.insert(id).second&&finalEdits.objects.at(id).instanceId==secondId,
            "each group member has a new ID and keeps the verified shared asset owner");
    }
}
#endif

#include "native_asset_update_all_preset_roundtrip.hpp"
}

int wmain(int argc,wchar_t** argv) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    fs::path root;
    const wchar_t* reportName=HUD_USER_BUILD?L"user-report.json":L"setup-report.json";
    bool passed=false;
    try {
        const std::wstring_view mode=argc==3?argv[1]:L"";
        if (FAILED(com) || (argc!=2 && mode!=L"--preset-roundtrip" &&
            (!HUD_USER_BUILD || mode!=L"--preset-roundtrip-cold")))
            throw std::runtime_error("requires an isolated profile directory, optionally preceded by a supported preset roundtrip mode");
        root=isolatedRoot(argv[argc-1]);
#if HUD_USER_BUILD
        if (mode==L"--preset-roundtrip") runPresetRoundtrip(root);
        else if (mode==L"--preset-roundtrip-cold") {
            reportName=L"cold-report.json";
            reopenPresetRoundtrip(root);
        } else runUpdateAll(root);
#else
        if (mode==L"--preset-roundtrip") preparePresetRoundtrip(root);
        else prepareUpdateAll(root);
#endif
        passed=true;
    } catch (const std::exception& error) {findings.push_back({{"passed",false},{"exception",error.what()}});}
      catch (HRESULT code) {findings.push_back({{"passed",false},{"hresult",static_cast<long>(code)}});}
      catch (...) {findings.push_back({{"passed",false},{"exception","unknown native fixture failure"}});}
    if (!passed) std::cerr<<Json{{"failure",findings.back()},{"operation",activeOperation},
        {"result",operationResults.empty()?Json::object():operationResults.back()}}.dump()<<'\n';
    if (reportReady) try {
        write(root/reportName,
            {{"passed",passed},{"checks",findings},{"operations",operationResults}});
    } catch (...) {passed=false;}
    if (SUCCEEDED(com)) CoUninitialize();
    std::cout<<Json{{"provider",HUD_USER_BUILD},{"passed",passed},{"checkCount",findings.size()}}.dump()<<'\n';
    return passed?0:1;
}
