#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/editor/object_menu.hpp"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <thread>

namespace {
using namespace hud;
using Json=nlohmann::json;
using Path=std::filesystem::path;
int failures{},checks{};
void check(bool value,const char* name) {
    ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; }
}
void require(bool value,const char* name) { if (!value) throw std::runtime_error(name); }
const Object& placementOf(const ProbeState& scene,ObjectId id) {
    const auto object=std::find_if(scene.objects.begin(),scene.objects.end(),[=](const auto& value) { return value.id==id; });
    require(object!=scene.objects.end(),"stable placement root exists"); return object->transform;
}
std::string bytes(const Path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary); require(bool(input),"read fixture");
    return {std::istreambuf_iterator<char>(input),{}};
}
Json readJson(const Path& path) { return Json::parse(bytes(path)); }
void verifyRetiredPlacementRecords(const Path& root,const ProbeState& state) {
    const auto currentPath=root/L"canonical-placement.bin";
    require(SUCCEEDED(saveProbeState(currentPath,state)),"write canonical v62 scene for placement fixture");
    const auto canonical=bytes(currentPath);
    auto legacy=canonical;
    const auto wirePosition=[&](std::wstring_view value) {
        const std::string_view encoded(reinterpret_cast<const char*>(value.data()),value.size()*sizeof(wchar_t));
        const auto at=legacy.find(encoded);
        require(at!=legacy.npos && at>=2*sizeof(std::uint32_t),"find reserved field before v62 string");
        return at-2*sizeof(std::uint32_t);
    };
    const std::uint32_t enabled=1;
    legacy.replace(wirePosition(state.objects.front().transform.monitorId),sizeof(enabled),
        reinterpret_cast<const char*>(&enabled),sizeof(enabled));
    std::string group;
    const auto append=[&](auto value) { group.append(reinterpret_cast<const char*>(&value),sizeof(value)); };
    append(std::uint32_t{1});
    append(std::uint32_t{2});
    append(state.objects[0].id);
    append(state.objects[1].id);
    legacy.replace(wirePosition(std::wstring(state.sceneId.begin(),state.sceneId.end())),sizeof(std::uint32_t),group);
    const auto legacyPath=root/L"legacy-placement.bin";
    std::ofstream(profile_detail::ioPath(legacyPath),std::ios::binary).write(legacy.data(),legacy.size());
    const auto loaded=loadProbeState(legacyPath);
    require(loaded.found && SUCCEEDED(loaded.code),"read v62 with its old screen flag and shared placement group");
    check(placementOf(loaded.state,state.objects.front().id)==state.objects.front().transform,
        "legacy placement records preserve the saved offscreen pose");
    require(SUCCEEDED(saveProbeState(currentPath,loaded.state)),"resave the migrated v62 scene");
    check(bytes(currentPath)==canonical && bytes(legacyPath)==legacy,
        "resave removes retired records and preserves the original fixture");
}
Path createFixtureRoot() {
    GUID fixtureId{};
    require(SUCCEEDED(CoCreateGuid(&fixtureId)),"create isolated fixture identity");
    wchar_t fixtureText[40]{};
    require(StringFromGUID2(fixtureId,fixtureText,40)>0,"format isolated fixture identity");
    std::wstring fixtureName(fixtureText);
    std::erase_if(fixtureName,[](wchar_t value){return value==L'{' || value==L'}' || value==L'-';});
    const auto root=std::filesystem::temp_directory_path()/(L"hud-"+fixtureName);
    std::filesystem::create_directories(root);
    return root;
}
void recordNativeFixtureResult(const Path& root,const char* stage,const LibraryResult& result,
    const LibraryManager& library,const ProbeState& current) {
    Json report={{"stage",stage},{"hresult",static_cast<std::int32_t>(result.code)},
        {"message",profile_detail::utf8(result.message)},{"status",result.status},{"errorCode",result.errorCode},
        {"conflicts",result.conflicts},{"diagnostics",result.diagnostics},{"returnedScene",result.scene.has_value()},
        {"sceneId",current.sceneId},{"generation",current.generation},{"objectIds",Json::array()},
        {"instances",Json::array()}};
    for (const auto& object:current.objects) report["objectIds"].push_back(object.id);
    try {
        const auto metadata=current.libraryMetadata.empty()?Json::object():Json::parse(current.libraryMetadata);
        for (const auto& instance:metadata.value("instances",Json::array()))
            report["instances"].push_back({{"id",instance.value("id",std::string{})},{"assetId",instance.value("assetId",std::string{})},
                {"devRevision",instance.value("devRevision",std::string{})},{"elements",instance.value("elements",Json::object())}});
        report["scriptWorkspace"]=metadata.value("assetScriptWorkspace",Json(nullptr));
#if !defined(HUD_USER_BUILD) || !HUD_USER_BUILD
        report["workspace"]=library.studioWorkspaceModel(current);
#endif
    } catch (...) {report["fixtureContextReadFailed"]=true;}
    std::ofstream(profile_detail::ioPath(root/(std::string(stage)+".json")),std::ios::binary)<<report.dump(2);
    std::cerr<<"NATIVE_FIXTURE_DIAGNOSTIC "<<report.dump()<<'\n';
}
void journals(const Path& root) {
    const auto target=root/L"journal-lock"/L"journal.json";
    profile_detail::write(target,R"({"trial":"old"})");
    const auto lockTarget=[&]() {
        const auto handle=CreateFileW(profile_detail::ioPath(target).c_str(),GENERIC_READ,
            FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        require(handle!=INVALID_HANDLE_VALUE,"lock isolated journal target");
        return handle;
    };
    const auto transient=lockTarget();
    std::thread unlock([transient] { Sleep(15); CloseHandle(transient); });
    try { profile_detail::journal(target,Json{{"trial","transient"}}); }
    catch (...) { unlock.join(); throw; }
    unlock.join();
    check(readJson(target).at("trial")=="transient","journal retries a temporary replacement denial");

    const auto persistent=lockTarget();
    HRESULT error=S_OK;
    try { profile_detail::journal(target,Json{{"trial","blocked"}}); }
    catch (HRESULT value) { error=value; }
    catch (...) { CloseHandle(persistent); throw; }
    CloseHandle(persistent);
    check(error==HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED) ||
        error==HRESULT_FROM_WIN32(ERROR_SHARING_VIOLATION),
        "journal returns a persistent replacement denial");
    check(readJson(target).at("trial")=="transient","denied journal leaves the prior record intact");
    profile_detail::journal(target,Json{{"trial","after-unlock"}});
    check(readJson(target).at("trial")=="after-unlock","journal can replace the record after unlocking");
}

void sharedTooltipSelection(const Path& root,bool nested=false) {
    constexpr ObjectId selectedId=10,outsideId=20,displayId=30,nestedId=31,textId=32,decorationId=33;
    const ItemTooltipOptions tooltip{true,displayId,textId};
    auto selected=SceneObject::createItem(selectedId),outside=SceneObject::createItem(outsideId);
    selected.custom.item->name=L"Selected item";
    selected.object.transparentClickThrough=false;
    outside.custom.item->name=L"Outside item";
    selected.basic.clickAction=makeObjectAction({decorationId,ObjectActionMode::Disable});
    selected.basic.clickAction->confirmBeforeRun=true;
    outside.basic.clickAction=makeObjectAction({decorationId,ObjectActionMode::Enable});
    for (auto* item:{&selected,&outside}) {
        item->basic.image.reset();
        item->basic.rectangle.emplace();
        item->custom.item->tooltip=tooltip;
    }
    if (nested) outside.custom.item->tooltip->displayObjectId=nestedId;
    auto display=SceneObject::create(displayId),text=SceneObject::create(textId),decoration=SceneObject::create(decorationId);
    display.basic.rectangle.emplace();
    display.basic.childSize=ChildSizeComponent{nested?nestedId:textId,true,true,12,8};
    text.basic.text.emplace();
    text.basic.text->sizeMode=TextSizeMode::Fixed;
    setObjectSize(text,120,32,true);
    decoration.basic.rectangle.emplace();
    decoration.object.x=16;
    decoration.name=L"Tooltip decoration";
    ProbeState original;
    original.objects={saveObject(selected),saveObject(outside),saveObject(display),saveObject(text),saveObject(decoration)};
    original.links={{displayId,textId},{displayId,decorationId}};
    if (nested) {
        auto inner=SceneObject::create(nestedId);inner.basic.rectangle.emplace();
        inner.basic.childSize=ChildSizeComponent{textId,true,true,4,6};
        original.objects.push_back(saveObject(inner));
        original.links={{displayId,nestedId},{nestedId,textId},{displayId,decorationId}};
    }
    original.selectedId=selectedId;
    require(SUCCEEDED(prepareSceneCandidate(original)),"prepare original shared Item tooltip");
    std::vector<std::pair<std::int64_t,ObjectId>> originalOrder;
    for (const auto& value:original.objects) originalOrder.emplace_back(value.transform.loadOrder,value.id);
    std::sort(originalOrder.begin(),originalOrder.end());

    AssetLibrary library(root);
    const auto saved=library.execute({{"action","asset.saveSelection"},{"name","Selected Item tooltip"}},original,{selectedId});
    require(SUCCEEDED(saved.code) && saved.scene.has_value(),"save selection with a shared Item tooltip");
    const auto path=root/L"probe-state.bin";
    require(SUCCEEDED(saveProbeState(path,*saved.scene)),"persist the resulting live scene");
    const auto loaded=loadProbeState(path);
    require(SUCCEEDED(loaded.code) && loaded.found,"reload the live scene after saving the selected Item");
    const auto find=[&](ObjectId id)->const SavedObject& {
        const auto found=std::find_if(loaded.state.objects.begin(),loaded.state.objects.end(),[=](const auto& value){return value.id==id;});
        require(found!=loaded.state.objects.end(),"expected tooltip scene object exists");
        return *found;
    };
    const auto hasLink=[&](ObjectId parent,ObjectId child) {
        return std::find(loaded.state.links.begin(),loaded.state.links.end(),ObjectLink{parent,child})!=loaded.state.links.end();
    };
    const auto& item=find(selectedId).custom.item;
    require(item && item->tooltip,"selected Item retains its tooltip");
    const auto& copied=*item->tooltip;
    auto expected=tooltip;
    expected.displayObjectId=copied.displayObjectId;
    expected.textObjectId=copied.textObjectId;
    check(copied==expected && copied.displayObjectId>=original.nextObjectId && copied.textObjectId>=original.nextObjectId &&
        copied.displayObjectId!=copied.textObjectId,"selected Item keeps its tooltip settings and references fresh objects");
    const auto& childSize=find(copied.displayObjectId).basic.childSize;
    require(childSize && childSize->childId,"the display retains its Child Size target");
    const auto copiedParent=nested?childSize->childId:copied.displayObjectId;
    const auto& parentSize=find(copiedParent).basic.childSize;
    check(hasLink(copiedParent,copied.textObjectId),"copied tooltip Text remains under the copied display subtree");
    check(parentSize && parentSize->childId==copied.textObjectId,"copied Text parent sizes itself from its own Text");
    if (nested) check(copiedParent>=original.nextObjectId && hasLink(copied.displayObjectId,copiedParent),
        "the copy includes a fresh intermediate display also referenced by the outside Item");
    check(find(copied.textObjectId).basic.text.has_value(),"the copied tooltip name target still has Text");
    const auto copiedDecoration=std::find_if(loaded.state.objects.begin(),loaded.state.objects.end(),[&](const auto& value) {
        return value.id>=original.nextObjectId && value.name==decoration.name;
    });
    check(copiedDecoration!=loaded.state.objects.end() && hasLink(copied.displayObjectId,copiedDecoration->id),
        "the copied display retains its additional child");
    for (const auto& value:original.objects) if (value.id!=selectedId) {
        auto retained=find(value.id);
        retained.transform.loadOrder=value.transform.loadOrder;
        check(sameSavedObject(retained,value),"the outside Item and original tooltip subtree retain their settings");
    }
    check(std::all_of(original.links.begin(),original.links.end(),[&](const auto& link) {
        return hasLink(link.parent,link.child);
    }),"the original tooltip hierarchy remains intact");
    require(copiedDecoration!=loaded.state.objects.end(),"copied decoration exists for the object action");
    auto expectedAction=makeObjectAction({copiedDecoration->id,ObjectActionMode::Disable});
    expectedAction.confirmBeforeRun=true;
    check(find(selectedId).basic.clickAction==expectedAction,"cold live selection acts on the copied decoration");
    const auto savedAsset=library.model().at("assets").back();
    const auto version=root/L"library/assets"/Path(savedAsset.at("id").get<std::string>())/L"versions"/
        std::to_wstring(savedAsset.at("latestRevision").get<unsigned>());
    const auto manifest=readJson(version/L"manifest.json");
    const auto capabilities=manifest.at("contentContract").at("requirements").at("requiredCapabilities");
    check(std::find(capabilities.begin(),capabilities.end(),"object-transparent-click-through")!=capabilities.end(),
        "saved asset requires support for the object coverage override");
    const auto script=readJson(version/Path(manifest.at("scripts").front().at("path").get<std::string>()));
    for (const auto& entry:script.at("objects")) {
        const auto& transform=entry.at("transform");
        check(entry.at("id")==selectedId?transform.at("transparentClickThrough")==false:
            !transform.contains("transparentClickThrough"),"asset script writes only the nondefault coverage setting");
    }
    const auto packaged=loadProbeState(version/L"scene.bin");
    require(packaged.found && SUCCEEDED(packaged.code),"cold read the saved asset package");
    const auto& state=packaged.state;
    const auto packagedItem=std::find_if(state.objects.begin(),state.objects.end(),[=](const auto& value) {return value.id==selectedId;});
    check(packagedItem!=state.objects.end() && packagedItem->basic.clickAction==expectedAction &&
        packagedItem->custom.item && packagedItem->custom.item->tooltip==copied,
        "saved asset and the live scene reference the same copied tooltip and decoration");
    check(packagedItem!=state.objects.end() && !packagedItem->transform.transparentClickThrough &&
        !find(selectedId).transform.transparentClickThrough && find(outsideId).transform.transparentClickThrough,
        "asset and live scene persist the exact object's coverage override");
    std::set<ObjectLink> copiedLinks{{copiedParent,copied.textObjectId},{copied.displayObjectId,copiedDecoration->id}};
    if (nested) copiedLinks.insert({copied.displayObjectId,copiedParent});
    check(state.objects.size()==copiedLinks.size()+2 && std::set<ObjectLink>(state.links.begin(),state.links.end())==copiedLinks,
        "package contains only the selected Item and the complete copied subtree");
    check(std::adjacent_find(originalOrder.begin(),originalOrder.end(),[&](const auto& left,const auto& right) {
        return find(left.second).transform.loadOrder>=find(right.second).transform.loadOrder;
    })==originalOrder.end(),
        "managed ordering preserves the original objects' relative order");
}

void menus() {
    std::vector<SceneObject> objects;
    for (ObjectId id=1;id<=4;++id) objects.push_back(SceneObject::create(id));
    objects.push_back(SceneObject::createSlot(5));objects.push_back(SceneObject::createItem(6));
    ObjectGraph graph; std::map<ObjectId,std::size_t> indices;
    for (std::size_t i=0;i<objects.size();++i) { graph.add(objects[i].id); indices.emplace(objects[i].id,i); }
    graph.connect(1,2);graph.connect(2,3);graph.connect(5,6);
    objects[0].object.dragEnabled=true;
    objects[2].object.dragEnabled=false;
    objects[4].object.dragEnabled=true;objects[5].object.dragEnabled=true;
    const std::set<ObjectId> selected{2,3,4};
    for (const bool editing:{false,true}) {
        for (const auto& definition:objectMenuDefinitions) {
            const auto binding=bindObjectMenu(definition,objects,graph,indices,3,selected,3,editing);
            const bool application=definition.scope==ObjectMenuScope::Application;
            const bool expectedVisible=application || editing;
            check(binding.visible==expectedVisible && binding.enabled==expectedVisible,"menu visibility matches the normal/edit mode matrix");
            if (!expectedVisible) continue;
            if (application) {
                check(binding.targets.empty() && !binding.valueOwner && !binding.stateActive,
                    "application commands have no selected object or captured object state");
            } else {
                check(binding.valueOwner==3 && binding.targets==selected,"selection commands retain the accepted clicked target without root normalization");
                check(binding.stateActive==(definition.command==ObjectMenuCommand::DragEnabled),
                    "the menu captures the clicked object's state for its next action");
            }
        }
    }
    const auto drag=std::find_if(objectMenuDefinitions.begin(),objectMenuDefinitions.end(),[](const auto& definition) {
        return definition.command==ObjectMenuCommand::DragEnabled;
    });
    require(drag!=objectMenuDefinitions.end(),"movement menu definition exists");
    const auto stable=bindObjectMenu(*drag,objects,graph,indices,3,{4},4,true);
    check(stable.visible && stable.enabled && stable.valueOwner==3 && stable.targets==std::set<ObjectId>{3} && stable.stateActive,
        "a clicked object outside the prior selection binds only that exact object");
    objects[2].object.dragEnabled=true;
    check(stable.stateActive && stable.targets==std::set<ObjectId>{3},"an open menu retains its captured state and targets after later state changes");
    for (const bool editing:{false,true}) for (ObjectId id:{5,6}) {
        const auto hidden=bindObjectMenu(*drag,objects,graph,indices,id,{id},id,editing);
        check(!hidden.visible && !hidden.enabled && objects[indices.at(id)].object.dragEnabled,
            "Slot and Item hide movement activation in every mode without changing their stored value");
    }
    objects[4].disabledComponents.insert(ComponentType::Slot);
    const auto disabled=bindObjectMenu(*drag,objects,graph,indices,5,{5},5,true);
    check(!disabled.visible && !disabled.enabled,"a disabled but attached Slot still excludes the movement menu");
}

}

int wmain(int count,wchar_t** args) {
    const auto mode=count==2?std::wstring_view(args[1]):std::wstring_view{};
    const bool menuOnly=mode==L"--object-menu-only";
    const bool tooltipOnly=mode==L"--shared-tooltip-only";
    const bool placementOnly=mode==L"--offscreen-placement";
    if (count!=1 && !menuOnly && !tooltipOnly && !placementOnly) return 2;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); if (FAILED(com)) return 1;
    if (menuOnly || tooltipOnly) {
        try {
            if (menuOnly) menus();
            else {
                const auto root=createFixtureRoot();
                sharedTooltipSelection(root/L"shared-tooltip");
                sharedTooltipSelection(root/L"nested-tooltip",true);
            }
        }
        catch (const std::exception& error) {check(false,error.what());}
        catch (...) {check(false,menuOnly?"unexpected object menu policy failure":"unexpected shared Item tooltip failure");}
        CoUninitialize();
        std::cout<<(failures?"FAILED":"PASS")<<": "<<checks
            <<(menuOnly?" object menu policy checks\n":" shared Item tooltip checks\n");
        return failures?1:0;
    }
    const auto verifyPlacement=[&] {
        const auto root=createFixtureRoot();
        struct Cleanup {
            const Path& root;
            ~Cleanup() {
                try {profile_detail::removeOwned(root.parent_path(),root);}
                catch (...) {check(false,"remove temporary placement fixture");}
            }
        } cleanup{root};
        if (!placementOnly) {
            menus();
            sharedTooltipSelection(root/L"shared-tooltip");
            sharedTooltipSelection(root/L"nested-tooltip",true);
            journals(root);
        }
        ProbeState scene; auto object=SceneObject::create(9);
        object.object.x=-500; object.object.y=1300; object.object.monitorId=L"DISPLAY · 꾆뀮 😶";
        scene.objects.push_back(saveObject(object)); scene.selectedId=9; initializeSceneIdentity(scene);
        require(SUCCEEDED(saveProbeState(root/L"scene.bin",scene)),"save current scene");
        const auto loaded=loadProbeState(root/L"scene.bin");
        check(SUCCEEDED(loaded.code)&&loaded.state.objects.size()==1&&
            loaded.state.objects.front().transform.x==object.object.x&&loaded.state.objects.front().transform.y==object.object.y&&
            loaded.state.objects.front().transform.monitorId==object.object.monitorId,
            "scene preserves offscreen coordinates and Unicode monitor routing");
        AssetLibrary library(root);
        auto prepared=loaded.state;
        prepared.objects.push_back(saveObject(SceneObject::create(10)));
        prepared.objects.push_back(saveObject(SceneObject::create(11)));
        require(SUCCEEDED(prepareSceneCandidate(prepared)),"prepare loaded scene for the library command");
        verifyRetiredPlacementRecords(root,prepared);
        auto saved=library.execute({{"action","asset.saveSelection"},{"name","Modern"}},prepared,{9,10,11});
        require(SUCCEEDED(saved.code),"save reusable asset");
        const auto modernAsset=library.model().at("assets").back();
        const auto assetId=modernAsset.at("id").get<std::string>();
        const auto modernRevision=modernAsset.at("latestRevision").get<unsigned>();
        require(modernRevision==40 && modernAsset.at("revisions").back().at("devRevision")=="r1.dev.40",
            "fresh reusable asset uses the fixed mutable development head");
        const auto modern=root/L"library/assets"/std::filesystem::path(assetId)/L"versions"/std::to_wstring(modernRevision);
        const auto modernScene=loadProbeState(modern/L"scene.bin");
        require(modernScene.found && SUCCEEDED(modernScene.code) && modernScene.state.objects.size()==3,
            "saved current asset scene exists and contains all three selected objects");
        check(modernScene.state.objects.front().transform.monitorId.empty(),"asset omits source-monitor routing");
        const auto manifest=readJson(modern/L"manifest.json");
        const auto& element=manifest.at("layouts").front().at("elements").at("9");
        check(!element.contains("monitorId")&&!element.contains("keepOnScreen"),
            "portable layout omits monitor routing and the retired option");
        auto modernAdded=library.execute({{"action","asset.add"},{"id",assetId}},ProbeState{},{});
        require(SUCCEEDED(modernAdded.code)&&modernAdded.scene.has_value(),"add modern asset");
        auto placed=*modernAdded.scene;
        auto unownedPlacementRoot=SceneObject::create(20);
        unownedPlacementRoot.name=L"unowned placement fixture";
        placed.objects.push_back(saveObject(unownedPlacementRoot));
        auto& placement=placed.objects.front().transform;
        placement.monitorId=L"secondary 😶";
        const auto placedId=placed.objects.front().id;
        auto layout=library.execute({{"action","asset.applyLayout"},{"id",assetId},{"layoutId","default"}},placed,{placedId});
        require(SUCCEEDED(layout.code)&&layout.scene.has_value(),"apply asset layout");
        check(placementOf(*layout.scene,placedId).monitorId==placement.monitorId,"layout preserves instance monitor");
        auto updated=library.execute({{"action","asset.update"},{"id",assetId},{"mode","reset"}},placed,{placedId});
        require(SUCCEEDED(updated.code)&&updated.scene.has_value(),"replace asset instance");
        check(placementOf(*updated.scene,placedId).monitorId==placement.monitorId,"reset update preserves instance monitor");
        if (placementOnly) return;
        const auto asset=library.model().at("assets").back();
        const Json pin{{"assetId",assetId},{"devRevision",asset.at("devRevision")},
            {"hash",asset.at("revisions").back().at("hash")}};
        const auto originalMetadata=Json::parse(placed.libraryMetadata);
        const auto instanceId=originalMetadata.at("instances").front().at("id").get<std::string>();
        const auto savePack=[&](const ProbeState& state) {
            return library.execute({{"action","preset.save"},{"name","Placed"},{"layoutMode","current"},
                {"assetPins",Json::array({pin})},{"instanceIds",Json::array({instanceId})}},state,{});
        };
        const auto rejected=savePack(placed);
        recordNativeFixtureResult(root,"unowned-pack-result",rejected,library,placed);
        check(FAILED(rejected.code)&&rejected.status=="failed"&&rejected.errorCode=="PACK_UNOWNED_OBJECTS"&&
            std::any_of(rejected.diagnostics.begin(),rejected.diagnostics.end(),[](const Json& value){
                return value.value("kind",std::string{})=="unowned-objects"&&value.at("objectIds")==Json::array({20});
            })&&library.model().at("presets").empty(),
            "preset rejects an unowned root without registering a package");
        auto owned=placed;
        std::erase_if(owned.objects,[](const auto& value){return value.id==20;});
        require(SUCCEEDED(savePack(owned).code),"save current-layout preset for the owned instance");
        const auto packId=library.model().at("presets").back().at("id");
        const auto plan=library.execute({{"action","preset.planApply"},{"id",packId}},placed,{});
        require(SUCCEEDED(plan.code)&&!plan.diagnostics.empty(),"plan current-layout preset");
        const auto& summary=plan.diagnostics.front();
        check(summary.value("applicableInstances",0)==1&&summary.value("skippedInstances",1)==0,
            "owned current-layout preset has one applicable instance");
        auto applied=library.execute({{"action","preset.apply"},{"id",packId},
            {"planToken",summary.at("planToken")}},placed,{});
        require(SUCCEEDED(applied.code)&&applied.scene.has_value(),"apply current-layout preset");
        const auto appliedMetadata=Json::parse(applied.scene->libraryMetadata);
        const auto remappedRoot=[&](const Json& metadata) -> ObjectId {
            for (const auto& original:originalMetadata.at("instances"))
                for (const auto& replacement:metadata.at("instances")) if (replacement.at("id")==original.at("id"))
                    for (const auto& element:original.at("elements").items()) if (element.value()==placedId)
                        return replacement.at("elements").at(element.key()).get<ObjectId>();
            return UINT64_MAX;
        };
        const auto appliedRoot=remappedRoot(appliedMetadata);
        check(appliedRoot!=UINT64_MAX&&placementOf(*applied.scene,appliedRoot).monitorId==placement.monitorId,
            "current-layout preset retains the selected asset's monitor");
        const auto omitted=std::find_if(applied.scene->objects.begin(),applied.scene->objects.end(),
            [](const auto& value){return value.name==L"unowned placement fixture";});
        check(omitted==applied.scene->objects.end(),"preset omits the unowned root");

        // An existing child can become a new independent root in an asset
        // revision. Its placed instance must retain its effective monitor.
        ProbeState evolving; initializeSceneIdentity(evolving);
        auto sourceParent=SceneObject::create(100);
        sourceParent.object.x=400; sourceParent.object.y=300;
        auto sourceChild=SceneObject::create(101);
        sourceChild.object.x=50; sourceChild.object.y=0;
        evolving.objects={saveObject(sourceParent),saveObject(sourceChild)};
        evolving.links={{100,101}};
        require(SUCCEEDED(library.execute({{"action","asset.saveSelection"},{"name","Evolving hierarchy"}},evolving,{100}).code),
            "save evolving hierarchy asset");
        const auto evolvingAsset=library.model().at("assets").back().at("id").get<std::string>();
        auto firstInstance=library.execute({{"action","asset.add"},{"id",evolvingAsset}},ProbeState{},{});
        require(SUCCEEDED(firstInstance.code)&&firstInstance.scene.has_value(),"add authoring instance");
        const auto authorRoot=firstInstance.scene->selectedId;
        const auto authorChild=firstInstance.scene->links.front().child;
        auto secondInstance=library.execute({{"action","asset.add"},{"id",evolvingAsset}},*firstInstance.scene,{});
        require(SUCCEEDED(secondInstance.code)&&secondInstance.scene.has_value(),"add secondary monitor instance");
        auto evolvingPlaced=*secondInstance.scene;
        const auto secondaryRoot=evolvingPlaced.selectedId;
        const auto secondaryChild=std::find_if(evolvingPlaced.links.begin(),evolvingPlaced.links.end(),
            [=](const auto& link){return link.parent==secondaryRoot;})->child;
        for (auto& element:evolvingPlaced.objects) {
            if (element.id==secondaryRoot) {
                element.transform.monitorId=L"secondary audit monitor";
                element.transform.x=800; element.transform.y=500;
            }
            if (element.id==authorChild) {
                element.transform.x=450; element.transform.y=300;
            }
        }
        evolvingPlaced.links.erase(std::remove_if(evolvingPlaced.links.begin(),evolvingPlaced.links.end(),
            [=](const auto& link){return link.child==authorChild;}),evolvingPlaced.links.end());
        auto revised=library.execute({{"action","asset.saveRevision"},{"id",evolvingAsset}},evolvingPlaced,{authorRoot});
        recordNativeFixtureResult(root,"independent-root-revision-result",revised,library,evolvingPlaced);
        require(SUCCEEDED(revised.code)&&revised.scene.has_value(),"save revision with independent child root");
        auto evolved=library.execute({{"action","asset.update"},{"id",evolvingAsset},{"mode","reset"}},*revised.scene,{secondaryRoot});
        require(SUCCEEDED(evolved.code)&&evolved.scene.has_value(),"update secondary instance hierarchy");
        check(placementOf(*evolved.scene,secondaryChild).monitorId==L"secondary audit monitor"&&
            placementOf(*evolved.scene,secondaryRoot).monitorId==L"secondary audit monitor"&&
            placementOf(*evolved.scene,secondaryChild).x-placementOf(*evolved.scene,secondaryRoot).x==50&&
            placementOf(*evolved.scene,secondaryChild).y==placementOf(*evolved.scene,secondaryRoot).y,
            "new independent revision root inherits the effective instance monitor and retains its layout");

        // A placed instance may skip the revision that first introduced a
        // child. A later revision promotes it, making its root ID completely
        // new to the older instance's element mapping.
        auto withNewChild=*revised.scene;
        auto introduced=SceneObject::create(1000);
        introduced.name=L"new root introduced after skipped revision";
        introduced.object.x=120; introduced.object.y=30;
        withNewChild.objects.push_back(saveObject(introduced));
        withNewChild.links.push_back({authorRoot,introduced.id});
        auto childRevision=library.execute({{"action","asset.saveRevision"},{"id",evolvingAsset}},withNewChild,{authorRoot});
        require(SUCCEEDED(childRevision.code)&&childRevision.scene.has_value(),"save intermediate revision with new child ID");
        auto withNewRoot=*childRevision.scene;
        withNewRoot.links.erase(std::remove_if(withNewRoot.links.begin(),withNewRoot.links.end(),
            [&](const auto& link){return link.child==introduced.id;}),withNewRoot.links.end());
        for (auto& element:withNewRoot.objects) if (element.id==introduced.id) {
            element.transform.x=520; element.transform.y=330;
        }
        auto newRootRevision=library.execute({{"action","asset.saveRevision"},{"id",evolvingAsset}},withNewRoot,{authorRoot});
        require(SUCCEEDED(newRootRevision.code)&&newRootRevision.scene.has_value(),"save later revision with entirely new root ID");
        auto skippedUpdate=library.execute({{"action","asset.update"},{"id",evolvingAsset},{"mode","reset"}},*newRootRevision.scene,{secondaryRoot});
        require(SUCCEEDED(skippedUpdate.code)&&skippedUpdate.scene.has_value(),"update secondary instance across skipped root introduction");
        const auto introducedRoot=std::find_if(skippedUpdate.scene->objects.begin(),skippedUpdate.scene->objects.end(),
            [&](const auto& element){return element.name==introduced.name&&element.id!=introduced.id;});
        require(introducedRoot!=skippedUpdate.scene->objects.end(),"updated instance contains new independent runtime root");
        check(introducedRoot->transform.monitorId==L"secondary audit monitor"&&
            introducedRoot->transform.x-placementOf(*skippedUpdate.scene,secondaryRoot).x==120&&
            introducedRoot->transform.y-placementOf(*skippedUpdate.scene,secondaryRoot).y==30,
            "entirely new revision root uses existing instance monitor frame instead of separating to primary");
    };
    try {verifyPlacement();}
    catch (HRESULT code) {
        ++checks;++failures;std::cerr<<"FAIL: unexpected placement persistence HRESULT "<<static_cast<std::int32_t>(code)<<'\n';
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected placement persistence failure"); }
    CoUninitialize();
    std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" placement persistence checks\n";
    return failures?1:0;
}
