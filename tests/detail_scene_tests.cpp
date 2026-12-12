#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/preset_package_format.hpp"
#include "native/domains/assets/object_library_item.hpp"
#include "native/domains/editor/image_shadow_fields.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/scene/detail_scene_runtime.hpp"
#include "native/gallery_scene.hpp"
#include "native/object_editor_gallery.hpp"
#include "native/image.hpp"
#include "native/package_zip.hpp"
#include "native/profile_transaction.hpp"
#include "native/scene_opening.hpp"
#include "native_probe_host.hpp"
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>

namespace {
using namespace hud;
using namespace hud::detail_scene;
using nlohmann::json;

void expect(bool succeeded,const char* description) {
    if (!succeeded) throw std::runtime_error(description);
}

ProbeState adopted(edit_mode::SceneChange change) {
    expect(SUCCEEDED(change.code) && change.candidate.has_value(),"scene candidate was not accepted");
    return std::move(*change.candidate);
}

auto& objectAt(auto& state,ObjectId id) {
    const auto found=std::ranges::find(state.objects,id,&SavedObject::id);
    if (found==state.objects.end()) throw std::runtime_error("missing object in fixture");
    return *found;
}

LaunchAction open(std::wstring name) {
    return {std::move(name),false,LaunchType::DetailScene,{}};
}

ObjectId append(ProbeState& state,std::wstring name,std::optional<LaunchAction> action={}) {
    SavedObject object;
    const auto id=reserveObjectId(state.nextObjectId);
    object.id=id;
    object.name=std::move(name);
    object.basic.clickAction=std::move(action);
    object.transform.loadOrder=static_cast<std::int64_t>(id);
    state.objects.push_back(std::move(object));
    return id;
}

ProbeState emptyState() {
    ProbeState state;
    state.sceneId=newStateIdentity();
    return state;
}

void canvasSwitchPress() {
    const TransitionInput context{TransitionSource::CanvasClick,"scene",7,11,3,2,std::nullopt,true};
    const CanvasTarget target{17,18,19};
    const CanvasPress press{context,target};
    expect(completeCanvasClick(press,target,context,true)==context,"the same captured press and release can switch details");
    expect(!completeCanvasClick(press,target,context,false),"a release after capture is lost cannot switch details");
    const std::array otherTargets{CanvasTarget{99,18,19},CanvasTarget{17,99,19},CanvasTarget{17,18,99}};
    for (const auto other:otherTargets)
        expect(!completeCanvasClick(press,other,context,true),"matching the owner alone cannot authorize a different release target");
    const std::array versions{
        TransitionInput{TransitionSource::CanvasClick,"elsewhere",7,11,3,2,std::nullopt,true},
        TransitionInput{TransitionSource::CanvasClick,"scene",8,11,3,2,std::nullopt,true},
        TransitionInput{TransitionSource::CanvasClick,"scene",7,12,3,2,std::nullopt,true},
        TransitionInput{TransitionSource::CanvasClick,"scene",7,11,4,2,std::nullopt,true},
        TransitionInput{TransitionSource::CanvasClick,"scene",7,11,3,3,std::nullopt,true},
        TransitionInput{TransitionSource::CanvasClick,"scene",7,11,3,2,ObjectId{27},true},
        TransitionInput{TransitionSource::CanvasClick,"scene",7,11,3,2,std::nullopt,false},
        TransitionInput{TransitionSource::AppSettings,"scene",7,11,3,2,std::nullopt,true},
    };
    for (const auto& other:versions)
        expect(!completeCanvasClick(press,target,other,true),"a different scene, revision, mode or source cannot inherit a canvas press");
}

void allocation() {
    Names used{L"도구",L"도구 (3)"};
    expect(allocateName(used,L"  도구\u3000")==L"도구 (2)","duplicate takes the first free suffix");
    expect(allocateName(used,L"도구 (2)")==L"도구 (4)","suffixes are not nested");
    expect(allocateName(used,L"도구 😶")==L"도구 😶","Unicode name is preserved");
    Names occupied{L"Tools"};
    const std::vector<std::wstring> incoming{L"Tools",L"Tools (2)"};
    const auto mapping=allocateIncomingNames(occupied,incoming);
    expect(mapping.at(L"Tools")==L"Tools (3)" && mapping.at(L"Tools (2)")==L"Tools (2)",
        "a same-source name that needs no change is reserved before suffix allocation");
    const auto accepted=occupied;
    bool rejected=false;
    try {
        const std::vector<std::wstring> duplicates{L"Same",L"Same"};
        (void)allocateIncomingNames(occupied,duplicates);
    } catch (HRESULT) { rejected=true; }
    expect(rejected && occupied==accepted,"ambiguous source-local names are rejected before allocation");
}

void sourceScopedImport() {
    auto scene=adopted(create(emptyState(),L"도구"));
    const auto registry=readRegistry(scene);
    const auto oldOpener=append(scene,L"Current button",open(L"도구"));
    const auto content=append(scene,L"도구");
    const auto incomingOpener=append(scene,L"Incoming button",open(L"도구"));
    const std::array contents{content};
    const std::array source{content,incomingOpener};
    expect(attachIncoming(scene,contents,source).at(L"도구")==L"도구 (2)","incoming collision has a source-local name");
    expect(readRegistry(scene).contents==std::vector<ObjectId>{registry.contents.front(),content},
        "the installed scene keeps its order and the incoming one is appended");
    expect(readRegistry(scene).automaticEntrance==std::set<ObjectId>{registry.contents.front()},
        "only the newly created user scene opts in; an authored incoming scene is unchanged");
    expect(readRegistry(scene).root==registry.root && readRegistry(scene).backdrop==registry.backdrop,
        "additional scenes reuse the structural objects");
    expect(objectAt(scene,oldOpener).basic.clickAction->path==L"도구" &&
        objectAt(scene,incomingOpener).basic.clickAction->path==L"도구 (2)",
        "only the incoming opener targets the remapped name");
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"the staged imported namespace is valid");

    auto invalid=scene;
    objectAt(invalid,incomingOpener).basic.clickAction=open(L"Missing");
    expect(FAILED(validateSceneContent(invalid)),"an installed named action must have a target");
    auto illegalParent=scene;
    illegalParent.links.push_back({registry.root,oldOpener});
    expect(FAILED(validateSceneContent(illegalParent)),"a root may only own registered contents and the backdrop");

    const auto retired=registry.contents.front();
    auto replaced=scene;
    std::erase_if(replaced.objects,[&](const SavedObject& value){return value.id==retired;});
    std::erase_if(replaced.links,[&](const ObjectLink& link){return link.child==retired;});
    const auto replacement=append(replaced,L"도구");
    const auto newOpener=append(replaced,L"Replacement button",open(L"도구"));
    const std::array replacementContents{replacement};
    const std::array replacementSource{replacement,newOpener};
    (void)attachIncoming(replaced,replacementContents,replacementSource);
    const auto cleared=clearRetiredLaunches(replaced,scene,std::span(&retired,1),replacementSource);
    expect(cleared==std::set<ObjectId>{oldOpener} && objectAt(replaced,oldOpener).basic.clickAction==LaunchAction{} &&
        objectAt(replaced,incomingOpener).basic.clickAction->path==L"도구 (2)" &&
        objectAt(replaced,newOpener).basic.clickAction->path==L"도구",
        "replacing an asset's named row never retargets an old opener to the replacement namespace");
    expect(SUCCEEDED(prepareSceneCandidate(replaced)),"the updated source and retained names are valid");
}

void persistence(const std::filesystem::path& profile) {
    auto scene=adopted(create(emptyState(),L"기존"));
    auto registry=readRegistry(scene);
    const auto content=registry.contents.front();
    const auto child=append(scene,L"Child");
    scene.links.push_back({content,child});
    const auto opener=append(scene,L"Button",open(L"기존"));
    const auto other=append(scene,L"Other action",LaunchAction{L"기존"});
    auto metadata=json::parse(scene.libraryMetadata);
    const auto wire=json{{"type","detailScene"},{"name","기존"}};
    metadata["instances"].push_back({{"id","test-fixture"},{"elements",{{"20",content},{"21",child},{"22",opener}}},
        {"userOverrides",{{"target",wire}}},{"controlOverrides",{{"target",{{"defaultValue",wire}}}}}});
    scene.libraryMetadata=metadata.dump();

    auto accepted=adopted(rename(scene,content,L" 편집 😶 "));
    expect(objectAt(accepted,opener).basic.clickAction->path==L"편집 😶" &&
        objectAt(accepted,other).basic.clickAction->path==L"기존","rename retargets named actions alone");
    const auto launchOptions=json::parse(accepted.libraryMetadata).at("instances").at(0);
    expect(launchOptions.at("userOverrides").at("target").at("name")=="편집 😶" &&
        launchOptions.at("controlOverrides").at("target").at("defaultValue").at("name")=="편집 😶",
        "the matching private and preset overrides follow the new accepted name");
    const auto path=profile/L"scene.bin";
    expect(SUCCEEDED(saveProbeState(path,accepted)),"the renamed detail scene saves");
    auto loaded=loadProbeState(path);
    expect(loaded.found && SUCCEEDED(loaded.code),"the scene reopens");
    expect(findContent(readRegistry(loaded.state),loaded.state,L"편집 😶")==content &&
        objectAt(loaded.state,opener).basic.clickAction==open(L"편집 😶"),
        "exact Unicode name, saved root and typed opener survive reopened state");
    expect(readRegistry(loaded.state).automaticEntrance==std::set<ObjectId>{content},
        "renaming and cold reopen retain the automatic entrance flag on the same scene");

    auto referenced=loaded.state;
    objectAt(referenced,other).basic.clickAction=makeObjectAction({child,ObjectActionMode::Enable});
    const auto rejected=erase(referenced,content);
    expect(rejected.code==E_ACCESSDENIED && !rejected.candidate,"surviving object-ID reference blocks subtree deletion");

    auto removed=adopted(erase(loaded.state,content));
    expect(!readRegistry(removed).root && removed.objects.size()==2,"deleting the last scene also retires its shell");
    expect(objectAt(removed,opener).basic.clickAction==LaunchAction{} &&
        objectAt(removed,other).basic.clickAction->path==L"기존","only the removed named connection becomes unspecified");
    const auto retained=json::parse(removed.libraryMetadata).at("instances").at(0);
    expect(retained.at("elements")==json{{"22",opener}} && !retained.contains("tombstones") &&
        retained.at("nextStableId")==23,"deletion prunes ownership without lowering the allocator or suppressing reapply");
    expect(retained.at("userOverrides").at("target").is_null() &&
        retained.at("controlOverrides").at("target").at("defaultValue").is_null(),
        "persisted named overrides cannot restore the cleared connection");
    SceneEditTransaction edit;
    edit.before=loaded.state;
    expect(SUCCEEDED(edit.prepare(removed)),"clear and deletion are admitted as a single transaction");
    expect(SUCCEEDED(saveProbeState(path,edit.candidate)),"the deletion is saved");
    loaded=loadProbeState(path);
    expect(loaded.found && SUCCEEDED(loaded.code) && !readRegistry(loaded.state).root &&
        objectAt(loaded.state,opener).basic.clickAction==LaunchAction{},"deletion and unspecified target survive a second reopen");
}

void mergePresetDetailScenes(const std::filesystem::path& profile) {
    LibraryManager library(profile/L"프리셋 병합 😶");
    const auto blank=emptyState();
    expect(SUCCEEDED(library.execute({{"action","preset.saveEmpty"},{"name","Empty preset"}},blank,{}).code),
        "save an empty preset in the isolated library");
    const auto emptyId=library.model().at("presets").at(0).at("id").get<std::string>();

    auto source=adopted(create(emptyState(),L"도구"));
    const auto sourceDetail=readRegistry(source).contents.front();
    const auto sourceChild=append(source,L"Incoming detail member");
    objectAt(source,sourceChild).basic.rectangle=RectangleComponent{16,24,0x0055ff,1};
    source.links.push_back({sourceDetail,sourceChild});
    const auto sourcePeer=append(source,L"Another detail member");
    source.links.push_back({sourceDetail,sourcePeer});
    auto sourceInfo=source.libraryMetadata.empty()?json::object():json::parse(source.libraryMetadata);
    auto groups=edit_mode::readSceneEditsFromJson(sourceInfo);
    groups.groups.emplace("detail-fixture-group",edit_mode::EditGroup{{sourceChild,sourcePeer},true});
    edit_mode::writeSceneEditsToJson(sourceInfo,groups);
    source.libraryMetadata=sourceInfo.dump();
    append(source,L"New launcher",open(L"도구"));
    append(source,L"Child control",makeObjectAction({sourceChild,ObjectActionMode::Enable}));
    expect(SUCCEEDED(prepareSceneCandidate(source)),"prepare the source scene and its launch connection");
    expect(SUCCEEDED(library.execute({{"action","preset.save"},{"name","Incoming preset"}},source,{}).code),
        "save the isolated source as a preset");
    const auto presetId=library.model().at("presets").at(1).at("id").get<std::string>();

    auto current=adopted(create(emptyState(),L"도구"));
    current=adopted(create(current,L"별도 장면"));
    const auto oldRegistry=readRegistry(current);
    const auto oldDetail=oldRegistry.contents.front();
    const auto retainedOpener=append(current,L"Retained launcher",open(L"도구"));
    current.links.push_back({oldRegistry.contents.back(),retainedOpener});
    append(current,L"Old main scene member");
    expect(SUCCEEDED(prepareSceneCandidate(current)),"prepare the saved current scene with a conflicting detail name");

    const auto plan=[&](const std::string& id,const ProbeState& scene) {
        const auto result=library.execute({{"action","preset.planApply"},{"id",id}},scene,{});
        expect(SUCCEEDED(result.code),"plan the preset against the selected scene");
        return result.diagnostics.at(0).at("planToken");
    };
    const auto apply=[&](const std::string& id,const ProbeState& scene) {
        auto result=library.execute({{"action","preset.apply"},{"id",id},{"planToken",plan(id,scene)}},scene,{});
        if (FAILED(result.code) || !result.scene) throw std::runtime_error("apply merged preset: "+result.diagnostics.dump());
        return std::move(*result.scene);
    };
    expect(readRegistry(apply(presetId,source)).contents==std::vector{sourceDetail},
        "reuse a same-name detail with the same objects, group, and connections");

    auto editedSameName=apply(presetId,blank);
    const auto editedDetail=readRegistry(editedSameName).contents.front();
    const auto editedObject=std::ranges::find(editedSameName.objects,L"Incoming detail member",&SavedObject::name);
    expect(editedObject!=editedSameName.objects.end(),"find the original grouped detail member");
    const auto editedId=editedObject->id;
    editedObject->basic.rectangle->color=0x336699;
    expect(SUCCEEDED(prepareSceneCandidate(editedSameName)),"prepare a same-name detail with a changed appearance");
    auto split=apply(presetId,editedSameName);
    const auto splitIds=readRegistry(split).contents;
    expect(splitIds.size()==2 && splitIds.front()==editedDetail && objectAt(split,splitIds.back()).name==L"도구 (2)" &&
        objectAt(split,editedId).basic.rectangle->color==0x336699,
        "give an incoming copy a numbered name and keep the edited same-name detail");
    expect(edit_mode::readSceneGroups(split.libraryMetadata).size()==2 && readRegistry(apply(presetId,split)).contents==splitIds,
        "reapply reuses a numbered copy even when identical groups have different runtime IDs");

    auto merged=apply(presetId,current);
    const auto mergedRegistry=readRegistry(merged);
    const auto addedDetail=findContent(mergedRegistry,merged,L"도구 (2)");
    expect(merged.sceneId==current.sceneId && mergedRegistry.contents.size()==3 && addedDetail &&
        mergedRegistry.contents[0]==oldDetail && mergedRegistry.contents[1]==oldRegistry.contents.back() &&
        mergedRegistry.contents[2]==*addedDetail && mergedRegistry.root==oldRegistry.root,
        "applying the preset appends a distinct same-name detail and preserves the original IDs");
    const auto newOpener=std::ranges::find(merged.objects,L"New launcher",&SavedObject::name);
    expect(newOpener!=merged.objects.end() && newOpener->basic.clickAction==open(L"도구 (2)") &&
        objectAt(merged,retainedOpener).basic.clickAction==open(L"도구") &&
        std::ranges::find(merged.objects,L"Old main scene member",&SavedObject::name)==merged.objects.end(),
        "preset launchers follow the renamed detail while old detail launchers retain their targets");
    const auto statePath=profile/L"병합 후 재열기.bin";
    expect(SUCCEEDED(saveProbeState(statePath,merged)),"save the merged scene");
    auto reopened=loadProbeState(statePath);
    expect(reopened.found && SUCCEEDED(reopened.code),"reopen the merged scene");
    auto reapplied=apply(presetId,reopened.state);
    if (readRegistry(reapplied).contents!=mergedRegistry.contents) {
        auto actual=json::array();
        for (const auto id:readRegistry(reapplied).contents)
            actual.push_back({id,profile_detail::utf8(objectAt(reapplied,id).name)});
        throw std::runtime_error("reapplying must reuse the equivalent numbered detail: "+actual.dump());
    }

    auto customized=adopted(rename(reapplied,*addedDetail,L"내가 꾸민 장면"));
    customized=adopted(create(customized,L"도구 (3)"));
    const auto customizedIds=readRegistry(customized).contents;
    const auto originalMember=std::ranges::find(customized.objects,L"Incoming detail member",&SavedObject::name);
    expect(originalMember!=customized.objects.end(),"the original member exists before customization");
    const auto original=originalMember->id;
    const auto editedMember=append(customized,L"내가 추가한 객체");
    objectAt(customized,editedMember).basic.rectangle=RectangleComponent{19,28,0x336699,1};
    customized.links.push_back({*addedDetail,editedMember});
    std::erase_if(customized.objects,[&](const auto& object) {return object.id==original;});
    std::erase_if(customized.links,[&](const auto& link) {return link.child==original;});
    reconcileSceneOwnership(customized,{original});
    edit_mode::pruneSceneEdits(customized);
    expect(SUCCEEDED(prepareSceneCandidate(customized)),"prepare the renamed detail with a removed and a new member");
    auto emptied=apply(emptyId,customized);
    expect(readRegistry(emptied).contents==customizedIds &&
        std::ranges::find(emptied.objects,L"New launcher",&SavedObject::name)==emptied.objects.end(),
        "an empty preset clears main scene objects and keeps merged detail scenes");
    expect(SUCCEEDED(saveProbeState(statePath,emptied)),"save the current section with another preset active");
    const auto editedState=loadProbeState(statePath);
    expect(editedState.found && SUCCEEDED(editedState.code),"cold-read the customized detail and its original binding");
    auto stable=apply(presetId,editedState.state);
    const auto restoredOpener=std::ranges::find(stable.objects,L"New launcher",&SavedObject::name);
    const auto childControl=std::ranges::find(stable.objects,L"Child control",&SavedObject::name);
    const auto restoredIds=readRegistry(stable).contents;
    expect(restoredIds.size()==customizedIds.size()+1 && objectAt(stable,*addedDetail).name==L"내가 꾸민 장면" &&
        std::ranges::find(stable.objects,original,&SavedObject::id)==stable.objects.end() &&
        objectAt(stable,editedMember).basic.rectangle==objectAt(customized,editedMember).basic.rectangle &&
        restoredOpener!=stable.objects.end() && restoredOpener->basic.clickAction==open(objectAt(stable,restoredIds.back()).name),
        "a renamed and edited detail stays in place while a fresh copy receives the preset launcher");
    const auto restoredChild=std::ranges::find(stable.objects,L"Incoming detail member",&SavedObject::name);
    expect(restoredChild!=stable.objects.end() && childControl!=stable.objects.end() &&
        childControl->basic.clickAction==makeObjectAction({restoredChild->id,ObjectActionMode::Enable}) &&
        std::ranges::find(stable.links,ObjectLink{restoredIds.back(),restoredChild->id})!=stable.links.end(),
        "the incoming child action resolves inside the newly copied detail");
    expect(objectAt(stable,retainedOpener).basic.clickAction==open(L"도구"),
        "reusing the imported detail does not rewire an independent detail with the source name");

    const auto restoredDetail=restoredIds.back();
    auto beforeErase=stable;
    objectAt(beforeErase,childControl->id).basic.clickAction.reset();
    auto retired=adopted(erase(beforeErase,restoredDetail));
    retired=adopted(create(retired,objectAt(stable,restoredDetail).name));
    const auto unrelated=readRegistry(retired).contents.back();
    auto recreated=apply(presetId,retired);
    const auto recreatedRegistry=readRegistry(recreated);
    const auto recreatedOpener=std::ranges::find(recreated.objects,L"New launcher",&SavedObject::name);
    expect(recreatedRegistry.contents.size()==restoredIds.size()+1 && recreatedRegistry.isContent(unrelated) &&
        !recreatedRegistry.isContent(restoredDetail) &&
        recreatedOpener!=recreated.objects.end() &&
        recreatedOpener->basic.clickAction==open(objectAt(recreated,recreatedRegistry.contents.back()).name),
        "deleting an imported detail clears its binding and a manually recreated name stays independent");

    const auto addSwitch=[](ProbeState& scene,ObjectId content,const wchar_t* target) {
        const auto opener=append(scene,L"Switch detail",open(target));
        scene.links.push_back({content,opener});
        return opener;
    };
    auto linkedSource=adopted(create(emptyState(),L"A"));
    linkedSource=adopted(create(linkedSource,L"B"));
    const auto linkedSourceIds=readRegistry(linkedSource).contents;
    addSwitch(linkedSource,linkedSourceIds.at(0),L"B");
    addSwitch(linkedSource,linkedSourceIds.at(1),L"A");
    append(linkedSource,L"Start A",open(L"A"));
    append(linkedSource,L"Start B",open(L"B"));
    expect(SUCCEEDED(prepareSceneCandidate(linkedSource)),"prepare the portable pair of linked subscenes");
    expect(SUCCEEDED(library.execute({{"action","preset.save"},{"name","Linked subscenes"}},linkedSource,{}).code),
        "save the linked pair into an isolated preset");
    const auto linkedId=library.model().at("presets").back().at("id").get<std::string>();

    auto crossed=emptyState();
    for (const auto name:{L"A",L"B",L"A (2)",L"B (2)"}) crossed=adopted(create(crossed,name));
    const auto crossedIds=readRegistry(crossed).contents;
    const auto a=addSwitch(crossed,crossedIds.at(0),L"B (2)");
    const auto b=addSwitch(crossed,crossedIds.at(1),L"A (2)");
    const auto secondA=addSwitch(crossed,crossedIds.at(2),L"B");
    const auto secondB=addSwitch(crossed,crossedIds.at(3),L"A");
    expect(SUCCEEDED(prepareSceneCandidate(crossed)),"prepare two crossed pairs with equivalent subscene contents");
    const auto expectCrossedLinks=[&](const ProbeState& candidate) {
        const auto launchMatches=[&](ObjectId id,const wchar_t* target) {
            const auto opener=std::ranges::find(candidate.objects,id,&SavedObject::id);
            return opener!=candidate.objects.end() && opener->basic.clickAction==open(target);
        };
        expect(candidate.sceneId==crossed.sceneId && readRegistry(candidate).contents==crossedIds,
            "apply reuses a complete linked pair without adding new subscene IDs");
        expect(launchMatches(a,L"B (2)") && launchMatches(b,L"A (2)") &&
            launchMatches(secondA,L"B") && launchMatches(secondB,L"A"),
            "all existing launchers retain their exact targets");
        const auto openerA=std::ranges::find(candidate.objects,L"Start A",&SavedObject::name);
        const auto openerB=std::ranges::find(candidate.objects,L"Start B",&SavedObject::name);
        expect(openerA!=candidate.objects.end() && openerA->basic.clickAction==open(L"A") &&
            openerB!=candidate.objects.end() && openerB->basic.clickAction==open(L"B (2)"),
            "the incoming launchers resolve to the same reused pair");
    };
    const auto firstApply=apply(linkedId,crossed);
    expectCrossedLinks(firstApply);
    const auto crossedPath=profile/L"교차 실행 연결.bin";
    expect(SUCCEEDED(saveProbeState(crossedPath,firstApply)),"persist the crossed launch references");
    const auto cold=loadProbeState(crossedPath);
    expect(SUCCEEDED(cold.code) && cold.found,"cold-read the crossed launch references");
    expectCrossedLinks(cold.state);
    expectCrossedLinks(apply(linkedId,cold.state));

    auto siblings=adopted(create(emptyState(),L"Tools"));
    siblings=adopted(create(siblings,L"Tools (2)"));
    append(siblings,L"First tools",open(L"Tools"));
    append(siblings,L"Second tools",open(L"Tools (2)"));
    expect(SUCCEEDED(prepareSceneCandidate(siblings)) &&
        SUCCEEDED(library.execute({{"action","preset.save"},{"name","Numbered siblings"}},siblings,{}).code),
        "save two identically configured details in the same name family");
    const auto siblingsId=library.model().at("presets").back().at("id").get<std::string>();
    const auto numbered=adopted(create(emptyState(),L"Tools (2)"));
    const auto existingSecond=readRegistry(numbered).contents.front();
    const auto combined=apply(siblingsId,numbered);
    const auto combinedIds=readRegistry(combined).contents;
    const auto firstTools=std::ranges::find(combined.objects,L"First tools",&SavedObject::name);
    const auto secondTools=std::ranges::find(combined.objects,L"Second tools",&SavedObject::name);
    expect(combinedIds.size()==2 && combinedIds.front()==existingSecond &&
        objectAt(combined,combinedIds.back()).name==L"Tools" &&
        firstTools!=combined.objects.end() && firstTools->basic.clickAction==open(L"Tools") &&
        secondTools!=combined.objects.end() && secondTools->basic.clickAction==open(L"Tools (2)") &&
        readRegistry(apply(siblingsId,combined)).contents==combinedIds,
        "reuse an exact numbered name before a sibling can take it as a fallback");

    auto controls=adopted(create(emptyState(),L"Controls"));
    controls=adopted(create(controls,L"Display"));
    const auto controlIds=readRegistry(controls).contents;
    const auto display=append(controls,L"Display member");
    controls.links.push_back({controlIds.back(),display});
    const auto alternate=append(controls,L"Other display member");
    controls.links.push_back({controlIds.back(),alternate});
    const auto control=append(controls,L"Control",makeObjectAction({display,ObjectActionMode::Toggle}));
    controls.links.push_back({controlIds.front(),control});
    expect(SUCCEEDED(prepareSceneCandidate(controls)) &&
        SUCCEEDED(library.execute({{"action","preset.save"},{"name","Cross-detail controls"}},controls,{}).code),
        "save a local subscene targeting an object in another subscene");
    const auto controlsId=library.model().at("presets").back().at("id").get<std::string>();
    const auto restored=apply(controlsId,blank);
    const auto restoredControls=readRegistry(restored).contents;
    const auto repeated=apply(controlsId,restored);
    expect(readRegistry(repeated).contents==restoredControls &&
        objectAt(repeated,control).basic.clickAction==makeObjectAction({display,ObjectActionMode::Toggle}),
        "a cross-detail object reference reuses both unchanged sections");
    auto redirected=restored;
    objectAt(redirected,control).basic.clickAction=makeObjectAction({alternate,ObjectActionMode::Toggle});
    expect(SUCCEEDED(prepareSceneCandidate(redirected)),"redirect the existing control to a different member");
    const auto branched=apply(controlsId,redirected);
    const auto branchedIds=readRegistry(branched).contents;
    expect(branchedIds.size()==3 && objectAt(branched,branchedIds.back()).name==L"Controls (2)" &&
        objectAt(branched,control).basic.clickAction==makeObjectAction({alternate,ObjectActionMode::Toggle}) &&
        std::ranges::any_of(branched.links,[&](const ObjectLink& link) {
            return link.parent==branchedIds.back() && objectAt(branched,link.child).basic.clickAction==
                makeObjectAction({display,ObjectActionMode::Toggle});
        }) && readRegistry(apply(controlsId,branched)).contents==branchedIds,
        "different object targets preserve the edited control and reuse a separate numbered copy");
}

struct WicApartment {
    WicApartment() { expect(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)),"initialize WIC for the preset fixture"); }
    ~WicApartment() { CoUninitialize(); }
};

void writeFixtureBitmap(const std::filesystem::path& image,LONG width,LONG height) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize=sizeof(info);
    info.biWidth=width;
    info.biHeight=height;
    info.biPlanes=1;
    info.biBitCount=24;
    info.biSizeImage=((width*3+3)&~3)*height;
    file.bfType=0x4d42;
    file.bfOffBits=sizeof(file)+sizeof(info);
    file.bfSize=file.bfOffBits+info.biSizeImage;
    std::string pixels(info.biSizeImage,'\0');
    std::uint32_t entropy=0x50ff55;
    for (auto& channel:pixels) {
        entropy=1664525u*entropy+1013904223u;
        channel=static_cast<char>(entropy>>24);
    }
    std::ofstream output(profile_detail::ioPath(image),std::ios::binary);
    output.exceptions(std::ios::badbit|std::ios::failbit);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file));
    output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    output.write(pixels.data(),static_cast<std::streamsize>(pixels.size()));
}

void portablePresetThumbnail(const std::filesystem::path& profile) {
    const WicApartment apartment;
    const auto producerProfile=profile/L"썸네일 원본 😶";
    LibraryManager producer(producerProfile);
    const auto state=emptyState();
    expect(SUCCEEDED(producer.execute({{"action","preset.saveEmpty"},{"name","Portable thumbnail"}},state,{}).code),
        "register an empty preset for thumbnail editing");
    const auto card=producer.model().at("presets").front();
    const auto id=card.at("id").get<std::string>();
    const auto revision=card.at("devRevision").get<std::string>();
    const auto presetPath=producerProfile/preset_format::storageDirectory/profile_detail::path(id);
    const auto installed=presetPath/L"revisions"/(profile_detail::path(revision).wstring()+preset_format::packageExtension);
    const auto readFile=[](const std::filesystem::path& path) {
        std::ifstream stream(profile_detail::ioPath(path),std::ios::binary);
        expect(bool(stream),"read fixture bytes from the isolated profile");
        return std::string(std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>());
    };
    const auto before=readFile(installed);

    const auto image=profile/L"큰 이미지 😶.bmp";
    writeFixtureBitmap(image,600,420);
    const auto pathText=[](const std::filesystem::path& path) { return profile_detail::utf8(path.wstring()); };
    const auto change=producer.execute({{"action","preset.changeThumbnail"},{"id",id},{"path",pathText(image)},
        {"devRevision",revision},{"hash",card.at("revisions").front().at("hash")}},state,{});
    expect(SUCCEEDED(change.code) && std::ranges::any_of(change.diagnostics,[](const auto& row) {
        return row.value("kind",std::string{})=="preset-thumbnail" && row.value("lossy",false);
    }),"thumbnail change reports the successful lossy fallback for an oversized image");
    expect(readFile(installed)==before,"thumbnail editing leaves the registered archive intact");
    LibraryManager previousFormatReader(profile/L"기존 프리셋 읽기 😶");
    expect(SUCCEEDED(previousFormatReader.execute({{"action","preset.importLocal"},{"path",pathText(installed)}},state,{}).code),
        "the previous preset format still imports without an embedded thumbnail");

    const auto exported=profile/L"썸네일 내보내기 😶.hudpreset";
    const auto result=producer.execute({{"action","preset.exportLocal"},{"id",id},{"path",pathText(exported)}},state,{});
    expect(SUCCEEDED(result.code),"export the thumbnail with the preset file");
    library_detail::ZipReader archive(profile_detail::ioPath(exported));
    const auto exportedManifest=json::parse(archive.read("manifest.json"));
    expect(exportedManifest.at("thumbnail").at("path")=="thumbnail.png","the archive declares its thumbnail");
    constexpr std::size_t limit=256*1024;
    const auto png=archive.read("thumbnail.png",limit);
    const auto dimension=[&](std::size_t offset) {
        unsigned value=0;
        for (unsigned index=0;index<4;++index) value=(value<<8)|static_cast<unsigned char>(png.at(offset+index));
        return value;
    };
    const int width=dimension(16),height=dimension(20);
    expect(png.starts_with("\x89PNG\r\n\x1a\n") && width>0 && height>0 && width<=500 && std::abs(10*height-7*width)<=10,
        "exported thumbnail is a size-limited PNG that retains the original aspect ratio");
    profile_detail::Digest digest;
    digest.add(png.data(),png.size());
    expect(exportedManifest.at("thumbnail").at("sha256")==digest.finish(),"the descriptor verifies the exported PNG bytes");

    const auto readerProfile=profile/L"썸네일 읽기 😶";
    LibraryManager reader(readerProfile);
    const auto imported=reader.execute({{"action","preset.importLocal"},{"path",pathText(exported)}},state,{});
    expect(SUCCEEDED(imported.code),"import the thumbnail-bearing preset in another isolated profile");
    const auto importedId=reader.model().at("presets").front().at("id").get<std::string>();
    expect(readFile(readerProfile/preset_format::storageDirectory/profile_detail::path(importedId)/L"thumbnail.png")==png,
        "the thumbnail is registered with the imported preset without another encoding pass");

    const auto source=profile/L"프리셋 원본 디렉터리 😶";
    std::filesystem::create_directory(profile_detail::ioPath(source));
    archive.extract("manifest.json",profile_detail::ioPath(source/L"manifest.json"));
    archive.extract("thumbnail.png",profile_detail::ioPath(source/L"thumbnail.png"));
    const auto sourceProfile=profile/L"프리셋 원본 등록 😶";
    LibraryManager sourceReader(sourceProfile);
    const auto sourceCommand=json{{"action","preset.importSource"},{"path",pathText(source)}};
    expect(SUCCEEDED(sourceReader.execute(sourceCommand,state,{}).code),"register a Studio source with an embedded thumbnail");
    const auto sourceCard=sourceReader.model().at("presets").front();
    const auto sourceRoot=sourceProfile/preset_format::storageDirectory/profile_detail::path(id);
    const auto sourceThumbnail=sourceRoot/L"thumbnail.png";
    const auto sourceArchive=sourceRoot/L"revisions"/installed.filename();
    const auto sourceBytes=readFile(sourceArchive);
    expect(sourceCard.at("hash")==exportedManifest.at("hash") && readFile(sourceThumbnail)==png,
        "Studio source registration retains the thumbnail bytes and verified manifest identity");
    expect(std::filesystem::remove(profile_detail::ioPath(sourceThumbnail)),"simulate an earlier registration without a thumbnail sidecar");
    expect(SUCCEEDED(sourceReader.execute(sourceCommand,state,{}).code) && readFile(sourceThumbnail)==png,
        "same-revision registration repairs the missing thumbnail without rewriting the archive");
    const auto customImage=profile/L"개인 썸네일 😶.bmp";
    writeFixtureBitmap(customImage,64,64);
    expect(SUCCEEDED(sourceReader.execute({{"action","preset.changeThumbnail"},{"id",id},{"path",pathText(customImage)},
        {"devRevision",revision},{"hash",sourceCard.at("hash")}},state,{}).code),"set a distinct personal thumbnail");
    const auto customPng=readFile(sourceThumbnail);
    expect(customPng!=png && SUCCEEDED(sourceReader.execute(sourceCommand,state,{}).code) &&
        readFile(sourceThumbnail)==customPng && readFile(sourceArchive)==sourceBytes,
        "re-registering retains the personal thumbnail and the original archive bytes");
}

void selectivePortableSettings(const std::filesystem::path& profile,const std::filesystem::path& portable,
    const std::filesystem::path& asset) {
    const auto pathText=[](const std::filesystem::path& path) {return profile_detail::utf8(path.wstring());};
    const auto digest=[](const std::string& bytes) {
        profile_detail::Digest hash;
        hash.add(bytes.data(),bytes.size());
        return hash.finish();
    };
    library_detail::ZipReader original(profile_detail::ioPath(portable));
    const auto originalManifest=json::parse(original.read("manifest.json"));
    expect(originalManifest.at("version")==6 && !originalManifest.contains("localScene") &&
        !originalManifest.contains("settings"),"start with the current portable writer's actual archive");
    const auto importAsset=[&](LibraryManager& library,const ProbeState& current) {
        expect(SUCCEEDED(library.execute({{"action","asset.importLocal"},{"path",pathText(asset)}},current,{}).code),
            "install the exact asset referenced by the portable preset");
    };
    for (const auto version:{1,2}) {
        // These two settings members are synthetic variants of the current writer's portable archive.
        const auto fixture=profile/(L"포터블 부분 설정 "+std::to_wstring(version));
        std::filesystem::create_directory(profile_detail::ioPath(fixture));
        const auto variant=fixture/L"설정 원문.hudpreset";
        const auto output=fixture/L"부분 내보내기.hudpreset";
        const auto member=fixture/L"payload";
        const std::string settings="{\r\n  \"format\" : \"WallpaperHUD.HudPresetSettings\",\r\n  \"version\" : "+
            std::to_string(version)+", \"optionalExtension\" : \"원문과 공백 😶\", \"tabs\" : []\r\n}\r\n";
        auto synthetic=originalManifest;
        synthetic["settings"]={{"path","settings.json"},{"sha256",digest(settings)}};
        synthetic.erase("hash");
        synthetic["hash"]=digest(synthetic.dump());
        {
            library_detail::ZipWriter zip(profile_detail::ioPath(variant));
            for (const auto& [name,_]:original.entries()) {
                if (name=="manifest.json") continue;
                original.extract(name,profile_detail::ioPath(member));
                zip.addFile(name,profile_detail::ioPath(member));
            }
            profile_detail::write(member,settings);
            zip.addFile("settings.json",profile_detail::ioPath(member));
            profile_detail::write(member,synthetic.dump());
            zip.addFile("manifest.json",profile_detail::ioPath(member));
            zip.finish();
        }
        const auto sourceDigest=profile_detail::hash(variant);
        const auto blank=emptyState();
        const auto authorProfile=fixture/L"원본 프로필";
        LibraryManager author(authorProfile);
        importAsset(author,blank);
        const auto imported=author.execute({{"action","preset.importLocal"},{"path",pathText(variant)}},blank,{});
        expect(SUCCEEDED(imported.code),"register the portable archive with its hashed settings member");
        const auto id=imported.diagnostics.front().at("id").get<std::string>();
        const auto plan=author.execute({{"action","preset.planExport"},{"id",id}},blank,{});
        expect(SUCCEEDED(plan.code),"read the portable detail selection plan");
        const auto& choices=plan.diagnostics.front().at("detailScenes");
        const auto kept=std::ranges::find_if(choices,[](const auto& row){return row.at("name")=="기존 장면";});
        expect(choices.size()==2 && kept!=choices.end(),"pick one actual detail from the portable writer");
        const auto exportSelection=[&](const std::filesystem::path& destination) {
            return author.execute({{"action","preset.exportLocal"},{"id",id},{"path",pathText(destination)},
                {"hash",plan.diagnostics.front().at("hash")},{"detailSceneIds",json::array({kept->at("id")})}},blank,{});
        };
        if (version==1) {
            const auto installed=profile_detail::path(author.model().at("presets").front().at("file").get<std::string>());
            const auto installedDigest=profile_detail::hash(installed);
            const auto catalog=authorProfile/L"library/catalog.json";
            const auto catalogDigest=profile_detail::hash(catalog);
            for (const bool duringMaterialization:{true,false}) {
                const auto directory=fixture/(duringMaterialization?L"장면 읽기 취소":L"파일 확정 취소");
                std::filesystem::create_directory(profile_detail::ioPath(directory));
                const auto destination=directory/L"취소.hudpreset";
                const auto hasPending=[&] {
                    for (const auto& entry:std::filesystem::directory_iterator(profile_detail::ioPath(directory))) {
                        const auto name=entry.path().filename().wstring();
                        if (name.starts_with(L".hudpreset-") && name.ends_with(L".pending")) return true;
                    }
                    return false;
                };
                bool reached=false;
                const auto canceled=[&] {
                    struct RestoreProbe {
                        std::function<bool()> previous;
                        ~RestoreProbe() {profileCancellationProbe=std::move(previous);}
                    } restore{std::move(profileCancellationProbe)};
                    profileCancellationProbe=[&] {
                        const bool materializing=activeProfileTransaction()!=nullptr;
                        const bool atBoundary=duringMaterialization?materializing:!materializing && hasPending();
                        reached|=atBoundary;
                        return atBoundary;
                    };
                    return exportSelection(destination);
                }();
                expect(reached,duringMaterialization?"reach the portable materialization transaction before canceling":
                    "reach the final pending file after rollback before canceling");
                expect(canceled.code==HRESULT_FROM_WIN32(ERROR_CANCELLED) && !canceled.scene && canceled.diagnostics.empty() &&
                    !std::filesystem::exists(profile_detail::ioPath(destination)) && !hasPending(),
                    "cancel selective export without returning or leaving an output");
                expect(profile_detail::hash(variant)==sourceDigest && profile_detail::hash(installed)==installedDigest &&
                    profile_detail::hash(catalog)==catalogDigest,"cancellation preserves the portable source, registered archive and catalog");
            }
        }
        const auto exported=exportSelection(output);
        if (FAILED(exported.code)) {
            std::string phase="absent";
            const auto journals=profile_detail::ioPath(authorProfile/L".transactions");
            if (std::filesystem::exists(journals)) for (const auto& entry:std::filesystem::directory_iterator(journals)) {
                std::ifstream stream(entry.path()/L"journal.json",std::ios::binary);
                if (!stream) continue;
                const auto journal=json::parse(stream,nullptr,false);
                if (journal.is_object() && journal.value("operation",std::string{})=="preset.selectExport")
                    phase=journal.value("phase",std::string{});
            }
            throw std::runtime_error("export selected portable detail with settings v"+std::to_string(version)+
                " failed (HRESULT "+std::to_string(exported.code)+", "+exported.status+", "+exported.errorCode+
                ", journal phase "+phase+"): "+profile_detail::utf8(exported.message)+" "+exported.diagnostics.dump());
        }
        library_detail::ZipReader filtered(profile_detail::ioPath(output));
        const auto manifest=json::parse(filtered.read("manifest.json"));
        auto logical=manifest;
        logical.erase("hash");
        expect(manifest.at("localScene").at("detailScenes").size()==1 &&
            manifest.at("settings")==synthetic.at("settings") && filtered.read("settings.json")==settings &&
            manifest.at("hash")==digest(logical.dump()) && exported.diagnostics.front().at("hash")==manifest.at("hash") &&
            profile_detail::hash(variant)==sourceDigest,"the selected archive preserves the exact source settings bytes and checksum");

        LibraryManager receiver(fixture/L"수신 프로필");
        importAsset(receiver,blank);
        expect(SUCCEEDED(receiver.execute({{"action","preset.importLocal"},{"path",pathText(output)}},blank,{}).code),
            "register the filtered portable archive in a separate profile");
        const auto prepared=receiver.execute({{"action","preset.planApply"},{"id",id}},blank,{});
        expect(SUCCEEDED(prepared.code),"plan the filtered archive with optional settings");
        auto applied=receiver.execute({{"action","preset.apply"},{"id",id},
            {"planToken",prepared.diagnostics.front().at("planToken")}},blank,{});
        expect(SUCCEEDED(applied.code) && applied.scene,"apply the filtered archive across setting versions");
        const auto registry=readRegistry(*applied.scene);
        const auto retained=findContent(registry,*applied.scene,L"기존 장면");
        const auto& caps=manifest.at("contentContract").at("requirements").at("requiredCapabilities");
        expect(registry.contents.size()==1 && retained && !registry.openEffectEnabled(*retained) &&
            std::ranges::find(caps,"detail-scene-open-effect-settings")!=caps.end(),
            "apply only the selected portable detail and retain its disabled effect");
        const auto binding=json::parse(applied.scene->libraryMetadata).at("presetBinding");
        if (version==1) {
            auto projected=json::parse(settings);
            projected.erase("optionalExtension");
            expect(binding.at("settings")==projected,"apply the supported settings fields to the scene binding");
        } else {
            expect(!binding.contains("settings"),"retain future settings in the archive without applying them to the scene binding");
        }
    }
}

void developmentHeadPreservation(const std::filesystem::path& profile) {
    const WicApartment apartment;
    const auto authorRoot=profile/L"개발 에셋 작성 😶";
    LibraryManager author(authorRoot);
    const std::string oldName="개발 에셋 원본 😶",newName="이름이 바뀐 개발 에셋 😶",alias="개인 이름 😶";
    auto draft=emptyState();
    const auto object=append(draft,L"Development layout object");
    objectAt(draft,object).basic.rectangle=RectangleComponent{16,24,0x0055ff,1};
    const auto shared=append(draft,L"Development root target");
    objectAt(draft,shared).basic.rectangle=RectangleComponent{24,16,0x0055ff,1};
    const auto saved=author.execute({{"action","asset.saveSelection"},{"name",oldName}},draft,{object,shared});
    expect(SUCCEEDED(saved.code) && saved.scene,"write the original asset with the Studio authoring command");
    const auto originalCard=author.model().at("assets").front();
    const auto id=originalCard.at("id").get<std::string>();
    const auto oldHash=originalCard.at("hash").get<std::string>();
    const auto package=std::filesystem::path(L"library/assets")/profile_detail::path(id)/L"versions/40";
    const auto oldSource=profile/L"첫 소스 개정";
    const auto newSource=profile/L"바뀐 소스 개정";
    const auto copySource=[&](const std::filesystem::path& destination) {
        std::filesystem::copy(profile_detail::ioPath(authorRoot/package),profile_detail::ioPath(destination),
            std::filesystem::copy_options::recursive);
    };
    const auto manifest=[](const std::filesystem::path& directory) {
        std::ifstream stream(profile_detail::ioPath(directory/L"manifest.json"),std::ios::binary);
        expect(bool(stream),"read the development asset manifest");
        return json::parse(stream);
    };
    copySource(oldSource);
    const auto opened=author.execute({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}},*saved.scene,{});
    expect(SUCCEEDED(opened.code) && opened.scene,"open the asset for native layout authoring");
    auto moved=*opened.scene;
    auto& placed=moved.objects.front();
    placed.transform.x+=25;
    const auto layout=author.execute({{"action","asset.saveLayout"},{"id",id},{"name","Layout variant"}},moved,{placed.id});
    expect(SUCCEEDED(layout.code) && layout.scene,"write a second logical hash at the same development revision");
    copySource(newSource);
    auto nextManifest=manifest(newSource);
    const auto newHash=nextManifest.at("hash").get<std::string>();
    expect(nextManifest.at("assetId")==id && nextManifest.at("devRevision")=="r1.dev.40" && newHash!=oldHash,
        "the native writer keeps the UUID and head while changing the logical hash");
    nextManifest["name"]=newName;
    profile_detail::write(newSource/L"manifest.json",nextManifest.dump());

    const auto instance=[](const ProbeState& scene) {return json::parse(scene.libraryMetadata).at("instances").front();};
    {
        const auto receiver=profile/L"이전 에셋을 참조하는 프리셋";
        LibraryManager library(receiver);
        const auto import=[&](const std::filesystem::path& directory,const ProbeState& scene) {
            expect(SUCCEEDED(library.execute({{"action","asset.importSource"},
                {"path",profile_detail::utf8(directory.wstring())}},scene,{}).code),"register the exact development package");
        };
        const auto blank=emptyState();
        import(oldSource,blank);
        const auto capture=[&](const std::string& name) {
            auto placement=library.execute({{"action","asset.add"},{"id",id}},blank,{});
            expect(SUCCEEDED(placement.code) && placement.scene,"place the saved package before capturing the preset");
            auto authored=adopted(create(*placement.scene,L"보존할 장면"));
            const auto detail=readRegistry(authored).contents.front();
            authored.links.push_back({detail,authored.objects.front().id});
            append(authored,L"Preset launcher",open(L"보존할 장면"));
            expect(SUCCEEDED(prepareSceneCandidate(authored)),"prepare a preset with an asset member in its subscene");
            expect(SUCCEEDED(library.execute({{"action","preset.save"},{"name",name}},authored,{}).code),
                "capture a local preset with the first exact development hash");
            const auto model=library.model();
            const auto& cards=model.at("presets");
            const auto card=std::ranges::find_if(cards,[&](const auto& row) {return row.at("name")==name;});
            expect(card!=cards.end(),"the captured preset is registered");
            return card->at("id").get<std::string>();
        };
        const auto presetId=capture("Development detail preset");
        const auto otherPresetId=capture("Independent development detail preset");
        const auto savedPreset=receiver/L"hud-presets"/profile_detail::path(presetId)/L"revisions/r1.dev.40.hudpreset";
        const auto savedDigest=profile_detail::hash(savedPreset);
        const auto applyPreset=[&](const std::string& target,const ProbeState& current) {
            const auto plan=library.execute({{"action","preset.planApply"},{"id",target}},current,{});
            expect(SUCCEEDED(plan.code),"plan the saved development preset");
            auto applied=library.execute({{"action","preset.apply"},{"id",target},
                {"planToken",plan.diagnostics.front().at("planToken")}},current,{});
            if (FAILED(applied.code) || !applied.scene)
                throw std::runtime_error("reapply the saved development preset: "+applied.errorCode+" "+applied.diagnostics.dump());
            return std::move(*applied.scene);
        };
        auto active=applyPreset(presetId,blank);
        import(newSource,active);
        auto updated=library.execute({{"action","asset.update"},{"id",id},{"instanceId",instance(active).at("id")}},active,{});
        if (FAILED(updated.code) || !updated.scene)
            throw std::runtime_error("update the active fixture: "+updated.errorCode+" "+updated.diagnostics.dump());
        expect(SUCCEEDED(updated.code) && updated.scene && instance(*updated.scene).at("hash")==newHash,
            "update the active instance to the second hash without rewriting the saved preset");
        active=std::move(*updated.scene);
        const auto retained=readRegistry(active).contents.front();
        const auto member=instance(active).at("elements").begin()->get<ObjectId>();
        active=adopted(rename(active,retained,L"편집한 장면"));
        objectAt(active,member).transform.x=123;
        const auto rootTarget=std::ranges::find(active.objects,L"Development root target",&SavedObject::name);
        expect(rootTarget!=active.objects.end(),"locate the previous root object before saving a retained reference");
        const auto retainedChild=append(active,L"Personal detail member",makeObjectAction({rootTarget->id,ObjectActionMode::Enable}));
        active.links.push_back({retained,retainedChild});
        auto info=json::parse(active.libraryMetadata);
        info.erase(detail_scene::presetOriginsKey);
        active.libraryMetadata=info.dump();
        expect(SUCCEEDED(prepareSceneCandidate(active)),"prepare an older applied scene without the subscene origin index");
        const auto linksToRoot=[&](const ProbeState& result) {
            const auto target=std::ranges::find(result.objects,L"Development root target",&SavedObject::name);
            return target!=result.objects.end() && objectAt(result,retainedChild).basic.clickAction==
                makeObjectAction({target->id,ObjectActionMode::Enable});
        };
        const auto verify=[&](const ProbeState& result) {
            const auto launcher=std::ranges::find(result.objects,L"Preset launcher",&SavedObject::name);
            const auto rooms=readRegistry(result).contents;
            expect(result.sceneId==active.sceneId && rooms.size()==2 && rooms.front()==retained &&
                objectAt(result,retained).name==L"편집한 장면" &&
                objectAt(result,member).transform.x==123 && objectAt(result,retainedChild).name==L"Personal detail member" &&
                launcher!=result.objects.end() && launcher->basic.clickAction==open(L"보존할 장면") && linksToRoot(result) &&
                instance(result).at("hash")==oldHash && profile_detail::hash(savedPreset)==savedDigest,
                "preserve the edited subscene and restore a separate copy from the exact archived asset");
        };
        const auto merged=applyPreset(presetId,active);
        verify(merged);
        const auto stateFile=receiver/L"probe-state.bin";
        expect(SUCCEEDED(saveVerifiedProbeState(stateFile,merged)),"persist the exact merged development preset");
        const auto reopened=loadProbeState(stateFile);
        expect(SUCCEEDED(reopened.code) && reopened.found,"cold-read the merged development preset");
        verify(applyPreset(presetId,reopened.state));

        const auto independent=applyPreset(otherPresetId,active);
        const auto rooms=readRegistry(independent).contents;
        const auto savedMember=instance(independent).at("elements").begin()->get<ObjectId>();
        const auto launcher=std::ranges::find(independent.objects,L"Preset launcher",&SavedObject::name);
        expect(rooms.size()==2 && rooms.front()==retained && savedMember!=member &&
            std::ranges::find(independent.links,ObjectLink{rooms.back(),savedMember})!=independent.links.end() &&
            std::ranges::find(independent.links,ObjectLink{retained,member})!=independent.links.end() &&
            objectAt(independent,member).transform.x==123 && objectAt(independent,retainedChild).id==retainedChild &&
            launcher!=independent.objects.end() && launcher->basic.clickAction==open(L"보존할 장면") && linksToRoot(independent) &&
            json::parse(independent.libraryMetadata).at("instances").size()==1 && instance(independent).at("hash")==oldHash,
            "independent presets preserve both placements and the intended launcher under one exact owner");
        expect(readRegistry(applyPreset(otherPresetId,independent)).contents==rooms,
            "reapplying an independent preset reuses its existing subscene");
    }
    for (const bool useAlias:{false,true}) {
        const auto root=profile/(useAlias?L"개인 이름 프로필":L"기본 이름 프로필");
        LibraryManager consumer(root);
        const auto blank=emptyState();
        const auto import=[&](const std::filesystem::path& directory) {
            const auto result=consumer.execute({{"action","asset.importSource"},{"path",profile_detail::utf8(directory.wstring())}},blank,{});
            expect(SUCCEEDED(result.code),"register both authoring inputs through Studio source import");
        };
        const auto place=[&](ObjectId first,const std::string& hash) {
            auto target=emptyState();
            target.nextObjectId=first;
            auto result=consumer.execute({{"action","asset.add"},{"id",id},{"expectedHash",hash}},target,{});
            expect(SUCCEEDED(result.code) && result.scene,"create a separately allocated instance of the exact installed hash");
            return std::move(*result.scene);
        };
        import(oldSource);
        expect(consumer.model().at("assets").front().at("name")==oldName,"start with the source's default name");
        if (useAlias) expect(SUCCEEDED(consumer.execute({{"action","asset.rename"},{"id",id},{"name",alias}},blank,{}).code),
            "assign a user alias before registering the changed source");
        const auto peer=place(1,oldHash);
        const auto peerFile=root/L"probe-state.bin";
        const auto saveScene=[](const std::filesystem::path& file,const ProbeState& scene,const char* message) {
            const auto code=saveVerifiedProbeState(file,scene);
            if (FAILED(code)) std::cerr<<message<<": 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';
            expect(SUCCEEDED(code),message);
        };
        if (!useAlias) saveScene(peerFile,peer,"save a supported v62 peer before replacing its installed head");
        import(newSource);
        const auto card=consumer.model().at("assets").front();
        expect(card.at("name")== (useAlias?alias:newName) && card.at("hash")==newHash &&
            card.at("devRevision")=="r1.dev.40" && manifest(root/package)==nextManifest,
            "a name-and-hash source replacement updates the default card and preserves aliases");
        if (useAlias) continue;

        const auto activeFile=root/L"활성 장면.bin";
        const auto peerDigest=profile_detail::hash(peerFile);
        auto resolved=peer;
        consumer.resolveRecoveryPackages(resolved);
        const auto archive=profile_detail::path(instance(resolved).at("packagePath").get<std::string>());
        expect(archive!=root/package && instance(resolved).at("hash")==oldHash && manifest(archive).at("hash")==oldHash,
            "the previous exact package is archived before testing retirement");

        // The duplicate state is synthesized from actual placements with distinct runtime IDs and the current codec.
        auto duplicate=place(100,newHash);
        duplicate.objects.insert(duplicate.objects.end(),peer.objects.begin(),peer.objects.end());
        duplicate.links.insert(duplicate.links.end(),peer.links.begin(),peer.links.end());
        auto info=json::parse(duplicate.libraryMetadata);
        info.at("instances").push_back(instance(resolved));
        duplicate.libraryMetadata=info.dump();
        const auto normalize=[&] {
            saveScene(activeFile,duplicate,"write simulated duplicate current-format placements to the alternate scene");
            auto candidate=loadProbeState(activeFile);
            expect(SUCCEEDED(candidate.code) && candidate.found,"reopen the v62 duplicate fixture before normalizing");
            LibraryManager::normalizeSavedAssetInstances(activeFile,candidate.state,{});
            const auto reread=loadProbeState(activeFile);
            expect(SUCCEEDED(reread.code) && reread.found &&
                json::parse(reread.state.libraryMetadata).at("instances").size()==1 && instance(reread.state).at("hash")==newHash,
                "startup normalization durably keeps only the installed development head");
        };
        normalize();
        auto reopened=loadProbeState(peerFile);
        expect(SUCCEEDED(reopened.code) && reopened.found && profile_detail::hash(peerFile)==peerDigest,
            "normalizing the alternate scene leaves the default peer's bytes intact");
        consumer.resolveRecoveryPackages(reopened.state);
        expect(instance(reopened.state).at("packagePath")==profile_detail::utf8(archive.wstring()) &&
            manifest(archive).at("hash")==oldHash,"the reopened peer still resolves its exact old package");
        profile_detail::write(peerFile,"unreadable scene fixture");
        normalize();
        expect(std::filesystem::exists(profile_detail::ioPath(archive)),"an unreadable peer conservatively retains the archive");
        expect(std::filesystem::remove(profile_detail::ioPath(peerFile)),"remove the test-owned peer to test unreferenced retirement");
        normalize();
        expect(!std::filesystem::exists(profile_detail::ioPath(archive)),"the same merge retires the old package after its final peer is removed");
    }
}

void bundledPresetKeepsExactAsset(const std::filesystem::path& profile,const std::filesystem::path& bundle,json descriptor) {
    const auto assetPin=descriptor.at("assets").front();
    const auto asset=bundle/profile_detail::path(assetPin.at("file").get<std::string>());
    const auto preset=bundle/profile_detail::path(descriptor.at("preset").at("file").get<std::string>());
    const auto presetId=descriptor.at("preset").at("id").get<std::string>();
    expect(assetPin.at("devRevision")=="r1.dev.40","the real bundle supplies the development head");
    const auto pathText=[](const std::filesystem::path& path) { return profile_detail::utf8(path.wstring()); };
    const auto digest=[](const json& value) {
        const auto bytes=value.dump();
        profile_detail::Digest hash;
        hash.add(bytes.data(),bytes.size());
        return hash.finish();
    };
    LibraryManager consumer(profile/L"번들 정확한 개정");
    const auto blank=emptyState();
    const auto synthetic=profile/L"합성 비교 개정 41.hudasset";
    const auto source=profile/L"합성 비교 에셋 소스";
    const auto compiled=profile/L"비교 에셋 원본 정의";
    std::string syntheticHash;
    {
        library_detail::ZipReader input(profile_detail::ioPath(asset));
        for (const auto& [name,_]:input.entries())
            input.extract(name,profile_detail::ioPath(source/profile_detail::path(name)));
        auto manifest=json::parse(input.read("manifest.json"));
        auto scriptHashes=json::array();
        for (const auto& script:manifest.at("scripts")) {
            const auto path=script.at("path").get<std::string>();
            scriptHashes.push_back({{"path",path},{"sha256",profile_detail::hash(source/profile_detail::path(path))}});
        }
        const auto original=consumer.execute({{"action","asset.recompileSource"},{"path",pathText(source)},
            {"output",pathText(compiled)},{"expectedManifestSha256",profile_detail::hash(source/L"manifest.json")},
            {"expectedScripts",std::move(scriptHashes)}},blank,{});
        expect(SUCCEEDED(original.code) && original.diagnostics.at(0).at("hash")==assetPin.at("hash"),
            "the native source reader reproduces the bundled asset's logical hash");
        const auto& definitions=original.diagnostics.at(0).at("assetPublicDefinitions");
        expect(!definitions.empty(),"the bundled asset supplies the original public definitions");
        // Only the isolated synthetic upgrade retains the original definitions under both revision keys.
        auto retained=json::array();
        for (const auto& definition:definitions)
            retained.push_back({{"sourceRevision",definition.at("sourceRevision")},{"prefabId",definition.at("prefabId")},
                {"hash",definition.at("hash")}});
        for (auto& script:manifest.at("scripts")) {
            const auto path=script.at("path").get<std::string>();
            auto document=json::parse(input.read(path));
            if (!document.contains("editMode")) continue;
            document.at("editMode")["retainedDefinitions"]=std::move(retained);
            script["sha256"]=digest(document);
            profile_detail::write(source/profile_detail::path(path),document.dump());
            break;
        }
        auto logical=json::object();
        for (const auto* field:{"scripts","layouts","runtime","resources","nextStableId","objectOrder",
                "imageGallery","publicDefinitionTransformSource","objectEditorLayouts"})
            if (manifest.contains(field)) logical[field]=manifest.at(field);
        syntheticHash=digest(logical);
        expect(syntheticHash!=assetPin.at("hash").get_ref<const std::string&>(),
            "the retained definitions produce a separate logical asset hash");
        manifest["revision"]=41;
        manifest["devRevision"]="r1.dev.41";
        manifest["hash"]=syntheticHash;
        profile_detail::write(source/L"manifest.json",manifest.dump());
        library_detail::ZipWriter output(profile_detail::ioPath(synthetic));
        for (const auto& [name,_]:input.entries())
            output.addFile(name,profile_detail::ioPath(source/profile_detail::path(name)));
        output.finish();
    }

    for (const auto& package:{asset,synthetic})
        expect(SUCCEEDED(consumer.execute({{"action","asset.importLocal"},{"path",pathText(package)},
            {"catalogOnly",true}},blank,{}).code),"register each competing asset revision in the isolated library");
    expect(SUCCEEDED(consumer.execute({{"action","preset.importLocal"},{"path",pathText(preset)}},blank,{}).code),
        "register the bundle's real preset for an ordinary apply control");
    const auto checkPin=[&](const ProbeState& scene,unsigned revision,const std::string& hash,const char* message) {
        const auto instances=json::parse(scene.libraryMetadata).at("instances");
        expect(instances.size()==1,"one asset instance supplies the fixture scene");
        const auto& pin=instances.front();
        expect(pin.at("assetId")==assetPin.at("assetId") && pin.at("revision")==revision &&
            pin.at("devRevision")=="r1.dev."+std::to_string(revision) && pin.at("hash")==hash,message);
    };
    const auto plan=consumer.execute({{"action","preset.planApply"},{"id",presetId}},blank,{});
    expect(SUCCEEDED(plan.code),"plan the ordinary preset against both revisions");
    const auto ordinary=consumer.execute({{"action","preset.apply"},{"id",presetId},
        {"planToken",plan.diagnostics.at(0).at("planToken")}},blank,{});
    expect(SUCCEEDED(ordinary.code) && ordinary.scene,"apply the ordinary preset control");
    checkPin(*ordinary.scene,41,syntheticHash,"ordinary apply chooses the higher compatible revision");

    const auto bundledHash=assetPin.at("hash").get<std::string>();
    const auto bundleManifest=bundle/L"bundle.json";
    descriptor.erase("kind");
    descriptor["format"]="WallpaperHUD.Bundle";
    descriptor["version"]=preset_format::bundleVersion;
    descriptor["buildId"]=newStateIdentity();
    profile_detail::write(bundleManifest,descriptor.dump());
    const auto apply=json{{"action","app.applyBundledPreset"},{"path",pathText(bundleManifest)}};
    auto first=consumer.execute(apply,blank,{});
    expect(SUCCEEDED(first.code) && first.scene,"apply the first bundle in a profile with the higher revision installed");
    checkPin(*first.scene,40,bundledHash,"first bundle apply keeps the descriptor's exact asset pin");

    auto edited=std::move(*first.scene);
    const auto launcher=std::ranges::find(edited.objects,L"Portable launcher",&SavedObject::name);
    expect(launcher!=edited.objects.end(),"the applied bundle has an editable placement");
    const auto objectId=launcher->id;
    launcher->transform.x+=47;
    launcher->transform.y-=13;
    const auto x=launcher->transform.x,y=launcher->transform.y;
    const auto repeated=consumer.execute(apply,edited,{});
    expect(SUCCEEDED(repeated.code) && !repeated.scene,"the same bundle build ID needs no scene replacement");

    descriptor["buildId"]=newStateIdentity();
    profile_detail::write(bundleManifest,descriptor.dump());
    auto rebuilt=consumer.execute(apply,edited,{});
    expect(SUCCEEDED(rebuilt.code) && rebuilt.scene && rebuilt.scene->sceneId==edited.sceneId,
        "a new build of the same composition preserves the existing scene");
    checkPin(*rebuilt.scene,40,bundledHash,"a rebuilt bundle preserves the exact instance pin");
    const auto& moved=objectAt(*rebuilt.scene,objectId);
    expect(moved.transform.x==x && moved.transform.y==y,"a rebuilt bundle preserves the user's edited position");
}

void rejectPriorPresetFormats(const std::filesystem::path& profile,const json& current) {
    LibraryManager library(profile/L"이전 형식 거부");
    const auto blank=emptyState();
    const auto before=library.model().at("presets");
    for (const auto version:{4,5}) {
        auto prior=current;
        prior["version"]=version;
        prior.erase("hash");
        auto& caps=prior.at("contentContract").at("requirements").at("requiredCapabilities");
        caps.erase(std::remove(caps.begin(),caps.end(),json("preset-v6")),caps.end());
        if (version==4) {
            prior["resources"]=prior.at("custom");
            for (const auto* key:{"custom","resourceRequirements","scopedResourceSelections"}) prior.erase(key);
        }
        const auto bytes=prior.dump();
        profile_detail::Digest digest;
        digest.add(bytes.data(),bytes.size());
        prior["hash"]=digest.finish();
        const auto payload=profile/L"이전 형식.json";
        const auto archive=profile/(L"이전 형식 v"+std::to_wstring(version)+L".hudpreset");
        profile_detail::write(payload,prior.dump());
        {
            library_detail::ZipWriter output(profile_detail::ioPath(archive));
            output.addFile("manifest.json",profile_detail::ioPath(payload));
            output.finish();
        }
        const auto hash=profile_detail::hash(archive);
        const auto result=library.execute({{"action","preset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}},blank,{});
        expect(FAILED(result.code) && !result.scene && library.model().at("presets")==before && profile_detail::hash(archive)==hash,
            "reject pre-v6 presets before installing them or touching the source");
    }
}

void automaticEntrancePreset(const std::filesystem::path& profile,bool verifyBundleExports) {
    const WicApartment apartment;
    const auto producerProfile=profile/L"자동 등장 작성";
    LibraryManager producer(producerProfile);
    const auto bitmap=profile/L"번들 이미지 😶.bmp";
    writeFixtureBitmap(bitmap,64,64);
    ImageCache images(producerProfile/L"images");
    const auto decoded=images.load(bitmap.wstring());
    expect(bool(decoded),"load the original resource into the isolated image store");
    auto original=adopted(create(emptyState(),L"자동 등장 😶"));
    const auto automatic=readRegistry(original).contents.front();
    const auto legacy=append(original,L"기존 장면");
    const std::array legacyRoots{legacy};
    attachIncoming(original,legacyRoots,legacyRoots);
    expect(readRegistry(original).openEffectEnabled(automatic) && readRegistry(original).openEffectEnabled(legacy),
        "subscenes enable the opening effect by default");
    original=adopted(setOpenEffect(original,legacy,false));
    expect(setOpenEffect(original,legacy,false).code==S_FALSE &&
        !readRegistry(adopted(rename(original,legacy,L"이름 바꾼 장면"))).openEffectEnabled(legacy) &&
        readRegistry(adopted(erase(original,legacy))).disabledOpenEffectIds.empty(),
        "renaming preserves the disabled effect and deletion prunes its setting");
    const auto rectangle=append(original,L"Portable rectangle");
    objectAt(original,rectangle).basic.rectangle=RectangleComponent{64,64,0x90caff,1};
    objectAt(original,rectangle).basic.image=SavedImage{decoded->storagePath,64,64};
    objectAt(original,rectangle).basic.editExposure.emplace();
    const auto opener=append(original,L"Portable launcher");
    objectAt(original,opener).basic.rectangle=RectangleComponent{32,32,0x0055ff,1};
    objectAt(original,opener).basic.editExposure.emplace();
    expect(SUCCEEDED(prepareSceneCandidate(original)),"prepare an automatic subscene beside an unmarked one");
    auto registered=producer.execute({{"action","asset.saveSelection"},{"name","Subscene fixture"}},original,{rectangle,opener});
    expect(SUCCEEDED(registered.code) && registered.scene,"register the preset's exposed fixture rectangle");
    original=std::move(*registered.scene);
    original.links.push_back({automatic,rectangle});
    objectAt(original,opener).basic.clickAction=open(L"자동 등장 😶");
    expect(SUCCEEDED(prepareSceneCandidate(original)),"place the portable rectangle in the automatic subscene");
    const auto saved=producer.execute({{"action","preset.save"},{"name","Subscene entrance"}},original,{});
    expect(SUCCEEDED(saved.code),"save the preset containing both subscene modes");
    const auto card=producer.model().at("presets").at(0);
    const auto id=card.at("id").get<std::string>();
    const auto revision=card.at("devRevision").get<std::string>();
    const auto installed=producerProfile/preset_format::storageDirectory/profile_detail::path(id)/L"revisions"/
        (profile_detail::path(revision).wstring()+preset_format::packageExtension);
    const auto manifest=[](const std::filesystem::path& package) {
        library_detail::ZipReader archive(profile_detail::ioPath(package));
        return json::parse(archive.read("manifest.json"));
    };
    const auto requiresOpenEffectSettings=[](const json& manifest) {
        const auto& capabilities=manifest.at("contentContract").at("requirements").at("requiredCapabilities");
        return std::ranges::find(capabilities,"detail-scene-open-effect-settings")!=capabilities.end();
    };
    const auto archiveBytes=[](const std::filesystem::path& package) {
        std::ifstream stream(profile_detail::ioPath(package),std::ios::binary);
        expect(bool(stream),"read the isolated preset archive");
        return std::string(std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>());
    };
    const auto originalManifest=manifest(installed);
    const auto originalBytes=archiveBytes(installed);
    const auto originalExport=profile/L"이름 변경 전.hudpreset";
    expect(SUCCEEDED(producer.execute({{"action","preset.exportLocal"},{"id",id},
        {"path",profile_detail::utf8(originalExport.wstring())}},original,{}).code) &&
        archiveBytes(originalExport)==originalBytes,"an unchanged name preserves the verified archive bytes");
    const std::string renamed="이름을 바꾼 프리셋 😶";
    expect(SUCCEEDED(producer.execute({{"action","preset.rename"},{"id",id},{"name",renamed}},original,{}).code),
        "rename the preset card without writing a new revision");
    const auto standalone=profile/L"이름을 바꾼 프리셋 😶.hudpreset";
    const auto standaloneExport=producer.execute({{"action","preset.exportLocal"},{"id",id},{"devRevision",revision},
        {"path",profile_detail::utf8(standalone.wstring())}},original,{});
    expect(SUCCEEDED(standaloneExport.code),"export the standalone automatic-entrance preset");
    const auto bundle=profile/L"자동 등장 번들";
    const auto bundleExport=producer.execute({{"action","preset.exportBundle"},{"id",id},
        {"path",profile_detail::utf8(bundle.wstring())}},original,{});
    expect(SUCCEEDED(bundleExport.code),"export the automatic-entrance preset bundle");
    const auto bundled=bundle/profile_detail::path(bundleExport.diagnostics.at(0).at("preset").at("file").get<std::string>());
    const auto asset=bundle/profile_detail::path(bundleExport.diagnostics.at(0).at("assets").at(0).at("file").get<std::string>());
    const auto exported=manifest(standalone);
    const auto bundledManifest=manifest(bundled);
    expect(exported.contains("localScene") && exported.at("name")==renamed &&
        exported.at("hash")!=originalManifest.at("hash") && standaloneExport.diagnostics.at(0).at("hash")==exported.at("hash"),
        "the standalone file keeps the local scene and reports the renamed archive's hash");
    expect(!bundledManifest.contains("localScene") && bundledManifest.at("detailScenes").at("sections").size()==2 &&
        bundledManifest.at("detailScenes").at("launches").size()==1 && bundledManifest.at("placements").size()==2 &&
        bundledManifest.at("id")==id && bundledManifest.at("devRevision")==revision && bundledManifest.at("name")==renamed &&
        bundledManifest.at("hash")!=exported.at("hash") &&
        bundleExport.diagnostics.at(0).at("preset").at("hash")==bundledManifest.at("hash"),
        "the bundle projects the portable objects and links into its own verified manifest");
    const auto& sections=bundledManifest.at("detailScenes").at("sections");
    expect(requiresOpenEffectSettings(exported) && requiresOpenEffectSettings(bundledManifest) &&
        !sections.at(0).contains("openEffectEnabled") && sections.at(1).at("openEffectEnabled")==false,
        "local and portable files declare the setting and the portable file writes only the explicitly disabled subscene");
    expect(bundled.filename()==profile_detail::path(id+"-"+bundledManifest.at("revision").dump()+".hudpreset"),
        "the bundle's final basename carries the projected manifest ID and revision");
    library_detail::ZipReader assetArchive(profile_detail::ioPath(asset));
    const auto assetManifest=json::parse(assetArchive.read("manifest.json"));
    const auto& assetPin=bundleExport.diagnostics.at(0).at("assets").front();
    expect(assetPin.at("assetId")==assetManifest.at("assetId") && assetPin.at("devRevision")==assetManifest.at("devRevision") &&
        assetPin.at("hash")==assetManifest.at("hash"),"the bundle pins the exact packaged asset");
    const auto& resource=assetManifest.at("resources").front();
    const auto resourceBytes=assetArchive.read(resource.at("path").get<std::string>());
    profile_detail::Digest assetDigest;
    assetDigest.add(resourceBytes.data(),resourceBytes.size());
    expect(resource.at("sha256")==assetDigest.finish(),"the packaged asset resource matches its verified digest");
    if (verifyBundleExports) {
        bundledPresetKeepsExactAsset(profile,bundle,bundleExport.diagnostics.front());
        rejectPriorPresetFormats(profile,bundledManifest);
    }
    auto unchangedPayload=originalManifest;
    unchangedPayload["name"]=renamed;
    unchangedPayload["hash"]=exported.at("hash");
    expect(exported==unchangedPayload && archiveBytes(installed)==originalBytes &&
        producer.model().at("presets").at(0).at("revisions")==card.at("revisions"),
        "the copied name preserves exact dependencies and leaves the registered revision untouched");
    const auto existing=producer.execute({{"action","preset.exportLocal"},{"id",id},
        {"path",profile_detail::utf8(standalone.wstring())}},original,{});
    expect(FAILED(existing.code) && manifest(standalone)==exported,"an existing export destination is preserved");
    const auto read=[&](const std::filesystem::path& package,const std::filesystem::path& readerProfile,
        const std::string& expectedName,const std::string* thumbnail=nullptr) {
        LibraryManager reader(readerProfile);
        auto blank=emptyState();
        blank.nextObjectId=100;
        expect(SUCCEEDED(reader.execute({{"action","asset.importLocal"},
            {"path",profile_detail::utf8(asset.wstring())}},blank,{}).code),"install the exported fixture asset");
        const auto imported=reader.execute({{"action","preset.importLocal"},
            {"path",profile_detail::utf8(package.wstring())}},blank,{});
        expect(SUCCEEDED(imported.code),"import the exported preset through the current reader");
        const auto importedCard=reader.model().at("presets").front();
        const auto importedThumb=readerProfile/preset_format::storageDirectory/profile_detail::path(id)/L"thumbnail.png";
        expect(imported.diagnostics.at(0).at("name")==expectedName && imported.diagnostics.at(0).at("id")==id &&
            imported.diagnostics.at(0).at("devRevision")==revision && importedCard.at("hash")==manifest(package).at("hash"),
            "the exported Unicode name and final manifest identity survive fresh import");
        expect(thumbnail?archiveBytes(importedThumb)==*thumbnail:
            !std::filesystem::exists(profile_detail::ioPath(importedThumb)),"import retains the thumbnail or its absence");
        const auto apply=[&](const ProbeState& current) {
            const auto plan=reader.execute({{"action","preset.planApply"},{"id",id}},current,{});
            expect(SUCCEEDED(plan.code),"plan the validated exported preset");
            auto result=reader.execute({{"action","preset.apply"},{"id",id},
                {"planToken",plan.diagnostics.at(0).at("planToken")}},current,{});
            expect(SUCCEEDED(result.code) && result.scene,"apply the exported preset");
            return std::move(*result.scene);
        };
        const auto applied=apply(blank);
        const auto registry=readRegistry(applied);
        const auto active=findContent(registry,applied,L"자동 등장 😶");
        const auto disabled=findContent(registry,applied,L"기존 장면");
        expect(active && disabled && registry.automaticEntrance==std::set<ObjectId>{*active} &&
            registry.disabledOpenEffectIds==std::set<ObjectId>{*disabled},
            "each independent subscene setting survives under its imported ID");
        const auto child=std::ranges::find(applied.objects,L"Portable rectangle",&SavedObject::name);
        const auto launcher=std::ranges::find(applied.objects,L"Portable launcher",&SavedObject::name);
        expect(child!=applied.objects.end() && child->basic.rectangle && child->basic.rectangle->color==0x90caff &&
            child->basic.image &&
            std::ranges::any_of(applied.links,[&](const ObjectLink& link){return link.parent==*active && link.child==child->id;}) &&
            launcher!=applied.objects.end() && launcher->basic.clickAction==open(L"자동 등장 😶"),
            "the imported child retains its appearance and parent, and the launcher opens that detail");
        const auto storedImage=std::filesystem::path(child->basic.image->path);
        const auto relative=storedImage.lexically_relative(readerProfile);
        expect(storedImage.is_absolute() && !relative.empty() && *relative.begin()!=L".." && archiveBytes(storedImage)==resourceBytes,
            "the imported image is restored in the receiving profile with the same packaged bytes");
        if (!verifyBundleExports || thumbnail) return;
        const auto changed=adopted(setOpenEffect(applied,*disabled,true));
        const auto merged=apply(changed);
        const auto mergedRegistry=readRegistry(merged);
        const auto copied=findContent(mergedRegistry,merged,L"기존 장면 (2)");
        expect(copied && mergedRegistry.contents.size()==3 && mergedRegistry.openEffectEnabled(*disabled) &&
            mergedRegistry.disabledOpenEffectIds==std::set<ObjectId>{*copied} &&
            readRegistry(apply(merged)).contents==mergedRegistry.contents,
            "a different effect setting preserves the existing subscene and reapplies to one numbered copy");
        if (!manifest(package).contains("localScene")) return;
        const auto exportPlan=reader.execute({{"action","preset.planExport"},{"id",id}},blank,{});
        expect(SUCCEEDED(exportPlan.code),"plan selective export of the effect settings");
        const auto& summary=exportPlan.diagnostics.front();
        const auto& choices=summary.at("detailScenes");
        const auto keep=std::ranges::find_if(choices,[](const auto& row){return row.at("name")=="자동 등장 😶";});
        expect(keep!=choices.end(),"find the default-on subscene for selective export");
        const auto selection=readerProfile/L"효과 기본 장면.hudpreset";
        const auto selected=reader.execute({{"action","preset.exportLocal"},{"id",id},{"hash",summary.at("hash")},
            {"path",profile_detail::utf8(selection.wstring())},{"detailSceneIds",json::array({keep->at("id")})}},blank,{});
        if (FAILED(selected.code)) throw std::runtime_error("export the retained subscene: "+
            std::to_string(static_cast<std::uint32_t>(selected.code))+" "+selected.errorCode+" "+
            profile_detail::utf8(selected.message)+" "+selected.diagnostics.dump());
        expect(!requiresOpenEffectSettings(manifest(selection)),
            "excluding the disabled subscene removes the effect capability");
    };
    read(standalone,profile/L"단일 프리셋 읽기",renamed);
    read(bundled,profile/L"번들 프리셋 읽기",renamed);
    if (verifyBundleExports) selectivePortableSettings(profile,bundled,asset);

    const auto assetId=assetManifest.at("assetId").get<std::string>();
    const auto assetTail=std::filesystem::path(L"library/assets")/profile_detail::path(assetId)/L"versions/40";
    const auto sourceAsset=profile/L"개발 에셋 원본 😶";
    std::filesystem::copy(profile_detail::ioPath(producerProfile/assetTail),profile_detail::ioPath(sourceAsset),
        std::filesystem::copy_options::recursive);
    const auto assetProfile=profile/L"개발 에셋 재등록 😶";
    LibraryManager assetReader(assetProfile);
    const auto importAsset=json{{"action","asset.importSource"},{"path",profile_detail::utf8(sourceAsset.wstring())}};
    const auto blank=emptyState();
    expect(SUCCEEDED(assetReader.execute(importAsset,blank,{}).code),"register the original development asset source");
    const auto oldAsset=assetReader.model().at("assets").front();
    auto sourceManifest=json::parse(archiveBytes(sourceAsset/L"manifest.json"));
    const auto reimportAsset=[&](const std::string& name,const std::string& displayName) {
        sourceManifest["name"]=name;
        profile_detail::write(sourceAsset/L"manifest.json",sourceManifest.dump());
        expect(SUCCEEDED(assetReader.execute(importAsset,blank,{}).code),"re-register the same development pin with a new source name");
        const auto card=assetReader.model().at("assets").front();
        const auto saved=json::parse(archiveBytes(assetProfile/assetTail/L"manifest.json"));
        expect(card.at("name")==displayName && card.at("hash")==oldAsset.at("hash") &&
            card.at("devRevision")=="r1.dev.40" && saved==sourceManifest,
            "same-pin Studio source import updates the installed name, preserves its identity and respects the card alias");
    };
    reimportAsset("새 개발 에셋 😶","새 개발 에셋 😶");
    const std::string alias="별칭 😶";
    expect(SUCCEEDED(assetReader.execute({{"action","asset.rename"},{"id",assetId},{"name",alias}},blank,{}).code),
        "set a personal alias for the existing development asset");
    reimportAsset("두 번째 원본 이름 😶",alias);

    const auto collision=producer.execute({{"action","preset.importLocal"},
        {"path",profile_detail::utf8(standalone.wstring())}},original,{});
    expect(SUCCEEDED(collision.code) && collision.diagnostics.at(0).at("status")=="imported" &&
        collision.diagnostics.at(0).at("id")!=id && collision.diagnostics.at(0).at("name")==renamed+" 2" &&
        producer.model().at("presets").size()==2 && archiveBytes(installed)==originalBytes,
        "same-profile import creates a uniquely named card and preserves the original preset");

    const std::string maximum(256,'a');
    const auto rename=[&](const std::string& name) {
        return producer.execute({{"action","preset.rename"},{"id",id},{"name",name}},original,{});
    };
    expect(SUCCEEDED(rename(maximum).code),"allow a name of 256 UTF-16 code units");
    const auto catalogFile=producerProfile/L"library/catalog.json";
    const auto maximumCatalog=archiveBytes(catalogFile);
    const auto rejected=rename(maximum+'a');
    expect(FAILED(rejected.code) && rejected.errorCode=="PRESET_NAME_INVALID" &&
        archiveBytes(catalogFile)==maximumCatalog && archiveBytes(installed)==originalBytes,
        "a name of 257 code units cannot change the catalog or registered archive");
    const auto maximumFile=profile/L"256.hudpreset";
    const auto maximumExport=producer.execute({{"action","preset.exportLocal"},{"id",id},
        {"path",profile_detail::utf8(maximumFile.wstring())}},original,{});
    expect(SUCCEEDED(maximumExport.code) && maximumExport.diagnostics.size()==1 &&
        maximumExport.diagnostics.at(0).at("name")==maximum && manifest(maximumFile).at("name")==maximum,
        "a maximum-length name is reported and stored in the export");
    LibraryManager maximumReader(profile/L"최대 길이 이름 읽기");
    const auto maximumImport=maximumReader.execute({{"action","preset.importLocal"},
        {"path",profile_detail::utf8(maximumFile.wstring())}},original,{});
    expect(SUCCEEDED(maximumImport.code) && maximumImport.diagnostics.at(0).at("name")==maximum,
        "the file reader accepts the maximum-length exported name");

    auto priorCatalog=json::parse(maximumCatalog);
    for (auto& preset:priorCatalog.at("presets")) if (preset.at("id")==id) preset["name"]=maximum+'a';
    {
        std::ofstream stream(profile_detail::ioPath(catalogFile),std::ios::binary|std::ios::trunc);
        stream.exceptions(std::ios::badbit|std::ios::failbit);
        stream<<priorCatalog.dump();
        stream.close();
    }
    const auto priorCatalogBytes=archiveBytes(catalogFile);
    LibraryManager priorWriter(producerProfile);
    const auto fallback=profile/L"원본 이름.hudpreset";
    const auto localFallback=priorWriter.execute({{"action","preset.exportLocal"},{"id",id},
        {"path",profile_detail::utf8(fallback.wstring())}},original,{});
    const auto matchesWarning=[&](const json& warning) {
        return warning.at("kind")=="safe-skip" && warning.at("warningCode")=="PRESET_EXPORT_CATALOG_NAME_INVALID" &&
            warning.at("name")==originalManifest.at("name") && !warning.at("message").get<std::string>().empty();
    };
    expect(SUCCEEDED(localFallback.code) && localFallback.diagnostics.at(0).at("name")==originalManifest.at("name") &&
        matchesWarning(localFallback.diagnostics.at(1)) && archiveBytes(fallback)==originalBytes,
        "a stored invalid name exports the verified original and reports the actual name");
    const auto fallbackBundle=profile/L"원본 이름 번들";
    const auto bundleFallback=priorWriter.execute({{"action","preset.exportBundle"},{"id",id},
        {"path",profile_detail::utf8(fallbackBundle.wstring())}},original,{});
    expect(SUCCEEDED(bundleFallback.code) && matchesWarning(bundleFallback.diagnostics.at(1)),
        "the bundle also reports using the verified original name");
    const auto& fallbackDescriptor=bundleFallback.diagnostics.at(0).at("preset");
    const auto fallbackManifest=manifest(fallbackBundle/profile_detail::path(fallbackDescriptor.at("file").get<std::string>()));
    expect(fallbackDescriptor.at("name")==originalManifest.at("name") && fallbackManifest.at("name")==originalManifest.at("name") &&
        fallbackDescriptor.at("hash")==fallbackManifest.at("hash") && !fallbackManifest.contains("localScene") &&
        fallbackManifest.at("detailScenes")==bundledManifest.at("detailScenes") &&
        archiveBytes(catalogFile)==priorCatalogBytes && archiveBytes(installed)==originalBytes,
        "bundle paths and installed bytes preserve their original identity and the stored card name is untouched");

    const auto picture=priorWriter.execute({{"action","preset.changeThumbnail"},{"id",id},{"devRevision",revision},
        {"hash",originalManifest.at("hash")},{"path",profile_detail::utf8(bitmap.wstring())}},original,{});
    expect(SUCCEEDED(picture.code),"register a thumbnail for the local preset");
    const auto illustrated=profile/L"썸네일 번들";
    const auto illustratedResult=priorWriter.execute({{"action","preset.exportBundle"},{"id",id},
        {"path",profile_detail::utf8(illustrated.wstring())}},original,{});
    expect(SUCCEEDED(illustratedResult.code),"export the local preset's thumbnail with its projected bundle");
    const auto& illustratedPin=illustratedResult.diagnostics.at(0).at("preset");
    const auto illustratedPath=illustrated/profile_detail::path(illustratedPin.at("file").get<std::string>());
    library_detail::ZipReader illustratedArchive(profile_detail::ioPath(illustratedPath));
    const auto illustratedManifest=json::parse(illustratedArchive.read("manifest.json"));
    const auto thumbnailFile=installed.parent_path().parent_path()/L"thumbnail.png";
    const auto thumbnailBytes=archiveBytes(thumbnailFile);
    profile_detail::Digest thumbnailDigest;
    thumbnailDigest.add(thumbnailBytes.data(),thumbnailBytes.size());
    expect(illustratedArchive.read("thumbnail.png",256*1024)==thumbnailBytes &&
        illustratedManifest.at("thumbnail").at("path")=="thumbnail.png" &&
        illustratedManifest.at("thumbnail").at("sha256")==thumbnailDigest.finish() &&
        illustratedPath.filename()==profile_detail::path(id+"-"+illustratedManifest.at("revision").dump()+".hudpreset") &&
        illustratedManifest.at("hash")==illustratedPin.at("hash") && archiveBytes(installed)==originalBytes,
        "the bundle carries the selected thumbnail and its own updated hash without altering the registered preset");
    read(illustratedPath,profile/L"썸네일 번들 읽기",originalManifest.at("name").get_ref<const std::string&>(),&thumbnailBytes);

    auto colored=original;
    objectAt(colored,rectangle).basic.image->colorFill={true,0x0055ff,60};
    expect(SUCCEEDED(priorWriter.execute({{"action","preset.save"},{"name","Private color override"}},colored,{}).code),
        "save a private image fill in the local preset");
    const auto coloredId=priorWriter.model().at("presets").back().at("id").get<std::string>();
    const auto rejectedBundle=profile/L"공개할 수 없는 색상";
    const auto colorProjection=priorWriter.execute({{"action","preset.exportBundle"},{"id",coloredId},
        {"path",profile_detail::utf8(rejectedBundle.wstring())}},colored,{});
    expect(FAILED(colorProjection.code) && colorProjection.errorCode=="PRESET_BUNDLE_COLOR_FILL_UNSUPPORTED" &&
        !std::filesystem::exists(profile_detail::ioPath(rejectedBundle)),
        "bundle projection rejects a private image fill it cannot represent before writing output");
}

void mixedObjectLibrary(const std::filesystem::path& profile) {
    const auto statePath=profile/L"mixed-object-library.bin";
    const auto libraryPath=profile/L"혼합 객체 보관함";
    auto scene=adopted(create(emptyState(),L"Composition"));
    scene=adopted(create(scene,L"Launch destination"));
    const auto detail=readRegistry(scene).contents.front();
    const auto first=append(scene,L"Desktop layer object");
    const auto second=append(scene,L"Inventory layer object");
    std::string storedId;
    const auto resultText=[](const LibraryResult& result) {
        return result.errorCode+" "+profile_detail::utf8(result.message)+" "+result.diagnostics.dump();
    };
    {
        LibraryManager library(libraryPath);
        for (const auto id:{first,second}) {
            auto& object=objectAt(scene,id);
            object.basic.rectangle=RectangleComponent{48,36,0x90caff,1};
            object.basic.editExposure.emplace();
            object.transform.leftClickAllowed=true;
            object.transform.sortingLayer=id==first?SortingLayer::Desktop:SortingLayer::Inventory;
        }
        expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare the separate shelf sources");
        for (const auto id:{first,second}) {
            auto asset=library.execute({{"action","asset.saveSelection"},
                {"name",profile_detail::utf8(objectAt(scene,id).name)}},scene,{id});
            if (FAILED(asset.code) || !asset.scene) throw std::runtime_error("save mixed shelf source: "+resultText(asset));
            scene=std::move(*asset.scene);
        }
        for (const auto id:{first,second}) scene.links.push_back({detail,id});
        objectAt(scene,first).basic.clickAction=open(L"Launch destination");
        // A layer change outranks the numeric order. Storing only the raw
        // labels and flattening at placement would reverse these members.
        objectAt(scene,first).transform.loadOrder=90000;
        objectAt(scene,second).transform.loadOrder=-90000;
        expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare the mixed selection in a single detail scene");
        const auto saved=library.execute({{"action","objectLibrary.save"},{"name","Mixed layers and sources"}},scene,
            {first,second});
        if (FAILED(saved.code)) throw std::runtime_error("save mixed shelf group: "+resultText(saved));
        const auto row=library.model().at("objectLibrary").at("rows").front();
        expect(row.at("kind")=="group" && row.at("memberCount")==2,"store both separately sourced objects as a normal group");
        storedId=row.at("id").get<std::string>();
        const auto itemPath=libraryPath/L"library/object-library-v2/items"/profile_detail::path(storedId)/L"item.json";
        const auto stored=json::parse(std::ifstream(profile_detail::ioPath(itemPath),std::ios::binary));
        const auto& objects=stored.at("objects");
        expect(stored.at("version")==2 && objects.size()==2 && objects.front().at("id")==first &&
            objects.back().at("id")==second && std::ranges::all_of(objects,[](const auto& row) {
                return !row.at("transform").contains("sortingLayer") && !row.at("transform").contains("loadOrder");
            }),"the stored group has an internal paint order and no scene layer or global order");
        const auto decoded=object_library::decodeItem(stored);
        expect(object_library::encodeItem(decoded.scene,decoded.context)==stored,
            "the item codec round-trips the object graph and its verified sources");
        expect(SUCCEEDED(saveProbeState(statePath,scene)),"persist the mixed shelf source scene");
    }
    auto cold=loadProbeState(statePath);
    expect(SUCCEEDED(cold.code) && cold.found,"cold-read the mixed shelf source scene");
    LibraryManager library(libraryPath);
    auto added=library.execute({{"action","objectLibrary.add"},{"id",storedId},
        {"placement",{{"x",120},{"y",160},{"monitor",""},{"detail",detail}}}},cold.state,{});
    if (FAILED(added.code) || !added.scene) throw std::runtime_error("place mixed shelf group in detail: "+resultText(added));
    std::vector<ObjectId> selection;
    for (const auto& value:added.diagnostics.front().at("selection")) selection.push_back(stateUnsigned(value));
    expect(selection.size()==2,"select both members of the restored mixed shelf group");
    const auto bindings=library.compileUserEditBindings(*added.scene);
    const auto checkOrder=[&](const LibraryResult& result,SortingLayer layer) {
        const auto& ids=result.diagnostics.front().at("selection");
        const auto& back=objectAt(*result.scene,stateUnsigned(ids.at(0)));
        const auto& front=objectAt(*result.scene,stateUnsigned(ids.at(1)));
        expect(back.transform.sortingLayer==layer && front.transform.sortingLayer==layer &&
            back.name==L"Desktop layer object" && front.name==L"Inventory layer object" &&
            back.transform.loadOrder<front.transform.loadOrder,
            "shelf members take the destination layer and retain their relative order");
    };
    checkOrder(added,SortingLayer::Inventory);
    std::set<std::string> owners;
    for (const auto id:selection) {
        const auto& object=objectAt(*added.scene,id);
        const auto parent=std::ranges::find(added.scene->links,id,&ObjectLink::child);
        expect(id!=first && id!=second && parent!=added.scene->links.end() && parent->parent==detail &&
            bindings && bindings->editModeSources.contains(id),"the restored member has a fresh editable ID in the detail scene");
        owners.insert(bindings->editModeOwners.at(id));
        const auto isLauncher=object.name==L"Desktop layer object";
        if (isLauncher) expect(object.basic.clickAction==open(L"Launch destination"),"restore the linked detail action");
    }
    expect(owners.size()==2,"the two restored objects retain independent verified sources");
    selection.push_back(second);
    const auto resaved=library.execute({{"action","objectLibrary.save"},{"name","Regrouped shelf objects"}},*added.scene,selection);
    if (FAILED(resaved.code)) throw std::runtime_error("resave mixed shelf group: "+resultText(resaved));
    const auto cards=library.model().at("objectLibrary").at("rows");
    expect(std::ranges::any_of(cards,[](const auto& card) {
        return card.at("name")=="Regrouped shelf objects" && card.at("memberCount")==3;
    }),"a restored group can be grouped and stored with another ordinary scene object");

    const auto fresh=library.execute({{"action","objectLibrary.add"},{"id",storedId},
        {"placement",{{"x",120},{"y",160},{"monitor",""}}}},emptyState(),{});
    if (FAILED(fresh.code) || !fresh.scene) throw std::runtime_error("place mixed shelf group in fresh scene: "+resultText(fresh));
    checkOrder(fresh,SortingLayer::Desktop);
    const auto freshBindings=library.compileUserEditBindings(*fresh.scene);
    expect(freshBindings && fresh.diagnostics.front().at("selection").size()==2 &&
        std::ranges::all_of(fresh.diagnostics.front().at("selection"),[&](const auto& value) {
            return freshBindings->editModeSources.contains(stateUnsigned(value));
        }),"installed source packages can supply both editable members in a fresh scene");
    expect(fresh.diagnostics.front().at("hasWarning").get<bool>(),"a missing detail target is reported when placing in a fresh scene");
}

void selectivePresetExport(const std::filesystem::path& profile) {
    const WicApartment apartment;
    const auto producerProfile=profile/L"선택 내보내기 😶";
    const auto consumerProfile=profile/L"선택 내보내기 재등록 😶";
    const auto pathText=[](const std::filesystem::path& path) {return profile_detail::utf8(path.wstring());};
    const auto readFile=[](const std::filesystem::path& path) {
        std::ifstream stream(profile_detail::ioPath(path),std::ios::binary);
        expect(bool(stream),"read the isolated preset fixture bytes");
        return std::string(std::istreambuf_iterator<char>(stream),std::istreambuf_iterator<char>());
    };
    const auto digest=[](const std::string& bytes) {
        profile_detail::Digest hash;
        hash.add(bytes.data(),bytes.size());
        return hash.finish();
    };
    const auto rows=[](const LibraryManager& library) {return library.model().at("objectLibrary").at("rows");};
    const auto shelf=[&](LibraryManager& library,const ProbeState& scene,ObjectId object,const std::string& name) {
        const auto result=library.execute({{"action","objectLibrary.save"},{"name",name}},scene,{object});
        expect(SUCCEEDED(result.code),"save the verified exposed object in the isolated shelf");
        const auto card=rows(library).front();
        expect(card.at("name")==name,"preserve the valid shelf name at save");
        return card.at("id").get<std::string>();
    };

    const std::string emoji="😶";
    std::string longName;
    for (unsigned index=0;index<256;++index) longName+=emoji;
    expect(longName.size()==1024,"the shelf name reaches its UTF-8 byte limit");
    const auto suffixed=longName.substr(0,longName.size()-emoji.size())+" 2";
    const std::wstring label=L"다시 쓰는 이름";
    const auto labelKey=profile_detail::utf8(label);
    const auto bitmap=profile/L"선택 리소스 😶.bmp";
    writeFixtureBitmap(bitmap,48,36);
    LibraryManager producer(producerProfile);
    ImageCache images(producerProfile/L"images");
    const auto image=images.load(bitmap.wstring());
    expect(bool(image),"import a managed image for the selective preset");
    const auto galleryBitmap=profile/L"개인 갤러리 리소스 😶.bmp";
    writeFixtureBitmap(galleryBitmap,43,29);
    const auto galleryImage=images.load(galleryBitmap.wstring());
    expect(bool(galleryImage),"import a distinct managed personal-gallery image");
    auto scene=adopted(create(emptyState(),label));
    const auto retained=readRegistry(scene).contents.front();
    const auto keepOpener=append(scene,L"Retained launcher");
    const auto dropOpener=append(scene,L"Omitted-target launcher");
    const auto omitShelf=append(scene,L"Excluded shelf object");
    for (const auto id:{keepOpener,dropOpener,omitShelf}) {
        auto& object=objectAt(scene,id);
        object.basic.rectangle=RectangleComponent{48,36,0x90caff,1};
        object.basic.editExposure.emplace();
    }
    objectAt(scene,keepOpener).basic.image=SavedImage{image->storagePath,48,36};
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare the exposed selective preset asset");
    auto registered=producer.execute({{"action","asset.saveSelection"},{"name","Selective preset fixture asset"}},
        scene,{keepOpener,dropOpener,omitShelf});
    expect(SUCCEEDED(registered.code) && registered.scene,"register the exposed objects through Studio authoring");
    scene=std::move(*registered.scene);
    const auto assetCard=producer.model().at("assets").front();
    const auto assetId=assetCard.at("id").get<std::string>();

    objectAt(scene,keepOpener).basic.clickAction=open(label);
    const auto baseObject=objectAt(scene,keepOpener);
    const auto galleryPath=std::filesystem::path(galleryImage->storagePath);
    const auto galleryRelative=galleryPath.lexically_relative(producerProfile);
    const auto galleryBytes=readFile(galleryPath);
    auto galleryObject=baseObject;
    galleryObject.basic.image->path=galleryImage->storagePath;
    const auto baseInfo=json::parse(scene.libraryMetadata);
    auto displayedInfo=baseInfo;
    gallery_scene::recordLayer(displayedInfo[gallery_scene::metadataKey],{galleryObject},{keepOpener},
        {{"galleryAssetId",assetId},{"galleryKey",assetId+":custom/images/"+profile_detail::utf8(galleryPath.filename().wstring())}},
        [&](ObjectId){return &baseObject;});
    objectAt(scene,keepOpener)=std::move(galleryObject);
    scene.libraryMetadata=displayedInfo.dump();
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare the first reference to the shared label");
    const auto retainedShelf=shelf(producer,scene,keepOpener,longName);
    objectAt(scene,keepOpener)=baseObject;
    scene.libraryMetadata=baseInfo.dump();
    scene=adopted(rename(scene,retained,L"잠시 이름 변경"));
    scene=adopted(create(scene,label));
    const auto omitted=readRegistry(scene).contents.back();
    objectAt(scene,dropOpener).basic.clickAction=open(label);
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare a distinct stable target with the reused label");
    const auto clearedShelf=shelf(producer,scene,dropOpener,"Clear the old target");
    const auto omittedShelf=shelf(producer,scene,omitShelf,"Omit this card");
    scene=adopted(rename(scene,omitted,L"제외할 하위 장면"));
    scene=adopted(rename(scene,retained,label));

    expect(SUCCEEDED(producer.execute({{"action","preset.save"},{"name","Selective export fixture"}},scene,{}).code),
        "save a local v6 package whose shelf uses the full supported name length");
    const auto card=producer.model().at("presets").front();
    const auto id=card.at("id").get<std::string>();
    const auto revision=card.at("devRevision").get<std::string>();
    const auto relativePreset=preset_format::storageDirectory/profile_detail::path(id);
    const auto relativeVersion=relativePreset/L"revisions"/(profile_detail::path(revision).wstring()+preset_format::packageExtension);
    const auto sourceArchive=producerProfile/relativeVersion;
    const auto sourceCatalog=producerProfile/L"library/catalog.json";
    const auto sourceShelf=producerProfile/L"library/object-library-v2/index.json";
    const auto sourceScene=producerProfile/L"probe-state-fixture.bin";
    expect(SUCCEEDED(saveProbeState(sourceScene,scene)),"persist original scene bytes for comparison");
    expect(SUCCEEDED(producer.execute({{"action","preset.changeThumbnail"},{"id",id},{"devRevision",revision},
        {"hash",card.at("hash")},{"path",pathText(bitmap)}},scene,{}).code),"store a raw profile thumbnail before export");
    const auto originalBytes=readFile(sourceArchive),catalogBytes=readFile(sourceCatalog),shelfBytes=readFile(sourceShelf);
    const auto sceneBytes=readFile(sourceScene),thumbnail=readFile(producerProfile/relativePreset/L"thumbnail.png");
    const auto plan=producer.execute({{"action","preset.planExport"},{"id",id},{"devRevision",revision}},scene,{});
    expect(SUCCEEDED(plan.code),"plan selective native export");
    const auto& choice=plan.diagnostics.front();
    expect(choice.at("hash")==card.at("hash") && choice.at("detailScenes").size()==2 &&
        choice.at("detailScenes").at(0).at("id")==std::to_string(retained) &&
        choice.at("detailScenes").at(1).at("id")==std::to_string(omitted) && choice.at("objectLibrary").size()==3,
        "plan identifies all choices by stable IDs and the source hash");
    const auto output=profile/L"선택 사본 😶.hudpreset";
    const auto selection=producer.execute({{"action","preset.exportLocal"},{"id",id},{"devRevision",revision},
        {"hash",choice.at("hash")},{"path",pathText(output)},{"objectLibraryIds",{retainedShelf,clearedShelf}},
        {"detailSceneIds",{std::to_string(retained)}}},scene,{});
    expect(SUCCEEDED(selection.code),"export only the requested detail and shelf entries");
    const auto outputBytes=readFile(output),archiveDigest=digest(outputBytes);
    library_detail::ZipReader archive(profile_detail::ioPath(output));
    const auto manifest=json::parse(archive.read("manifest.json"));
    auto logical=manifest;
    logical.erase("hash");
    const auto& local=manifest.at("localScene");
    const auto& assetPin=local.at("assetPins").front();
    expect(manifest.at("id")==id && manifest.at("devRevision")==revision && manifest.at("hash")==digest(logical.dump()) &&
        selection.diagnostics.front().at("hash")==manifest.at("hash") && archiveDigest!=digest(originalBytes),
        "the filtered archive retains its source identity and reports its own verified manifest");
    expect(local.at("assetPins").size()==1 && assetPin.at("assetId")==assetId && assetPin.at("devRevision")==assetCard.at("devRevision") &&
        assetPin.at("hash")==assetCard.at("hash") && local.at("detailScenes").size()==1 &&
        local.at("detailScenes").front().at("id")==std::to_string(retained) && local.at("objectLibrary").size()==2,
        "the output lists only the selected detail and shelf items with the original exact asset pin");
    const auto member=[](const std::string& item,const char* leaf) {return "local/objects/"+item+"/"+leaf;};
    const auto retainedContext=json::parse(archive.read(member(retainedShelf,"item.json"))).at("context");
    const auto clearedContext=json::parse(archive.read(member(clearedShelf,"item.json"))).at("context");
    expect(retainedContext.at("detailReferences").at(labelKey).at("id")==retained &&
        !clearedContext.at("detailReferences").contains(labelKey) && !archive.contains(member(omittedShelf,"item.json")),
        "the same captured name keeps the retained stable ID and clears the removed stable ID");
    expect(archive.read("thumbnail.png")==thumbnail && manifest.at("thumbnail").at("sha256")==digest(thumbnail),
        "selective output preserves the raw thumbnail and its manifest checksum");
    const auto displayImage=std::filesystem::path(objectAt(scene,keepOpener).basic.image->path);
    const auto imageRelative=displayImage.lexically_relative(producerProfile);
    const auto imageBytes=readFile(displayImage);
    expect(local.at("resources").at(profile_detail::utf8(imageRelative.generic_wstring()))==digest(imageBytes) &&
        archive.read("local/resources/"+digest(imageBytes))==imageBytes,"preserve the selected resource bytes and hash");
    expect(local.at("resources").at(profile_detail::utf8(galleryRelative.generic_wstring()))==digest(galleryBytes) &&
        archive.read("local/resources/"+digest(galleryBytes))==galleryBytes,"preserve the shelf's distinct personal-gallery image");
    expect(readFile(sourceArchive)==originalBytes && readFile(sourceCatalog)==catalogBytes &&
        readFile(sourceShelf)==shelfBytes && readFile(sourceScene)==sceneBytes,"export leaves all original fixture bytes intact");

    const auto asset=profile/L"선택 에셋 😶.hudasset";
    expect(SUCCEEDED(producer.execute({{"action","asset.exportLocal"},{"id",assetId},{"path",pathText(asset)}},scene,{}).code),
        "export the exact asset for a cold consumer");
    const auto apply=[&](LibraryManager& library,const ProbeState& current) {
        const auto planned=library.execute({{"action","preset.planApply"},{"id",id}},current,{});
        expect(SUCCEEDED(planned.code),"plan the registered selective export against the receiving scene");
        auto applied=library.execute({{"action","preset.apply"},{"id",id},
            {"planToken",planned.diagnostics.front().at("planToken")}},current,{});
        expect(SUCCEEDED(applied.code) && applied.scene,"apply the registered selection");
        return std::move(*applied.scene);
    };
    const auto coldPath=consumerProfile/L"선택 적용 재열기.bin";
    std::string collision,restoredShelf;
    std::vector<ObjectId> retainedIds;
    {
        LibraryManager reader(consumerProfile);
        const auto blank=emptyState();
        expect(SUCCEEDED(reader.execute({{"action","asset.importLocal"},{"path",pathText(asset)}},blank,{}).code),
            "install the exact asset in the isolated receiver");
        auto placed=reader.execute({{"action","asset.add"},{"id",assetId}},blank,{});
        expect(SUCCEEDED(placed.code) && placed.scene,"create a distinct receiving object with the same shelf name");
        const auto object=std::ranges::find(placed.scene->objects,L"Excluded shelf object",&SavedObject::name);
        expect(object!=placed.scene->objects.end(),"find the existing shelf object's verified source");
        collision=shelf(reader,*placed.scene,object->id,longName);
        const auto imported=reader.execute({{"action","preset.importLocal"},{"path",pathText(output)}},blank,{});
        expect(SUCCEEDED(imported.code) && imported.diagnostics.front().at("status")=="imported" &&
            reader.model().at("presets").front().at("hash")==manifest.at("hash") &&
            digest(readFile(consumerProfile/relativeVersion))==archiveDigest,"register the exact exported archive in the receiver");
        const auto duplicate=reader.execute({{"action","preset.importLocal"},{"path",pathText(output)}},blank,{});
        expect(SUCCEEDED(duplicate.code) && duplicate.diagnostics.front().at("status")=="duplicate" &&
            reader.model().at("presets").size()==1,"re-register the same file without adding another preset");
        auto first=apply(reader,blank);
        retainedIds=readRegistry(first).contents;
        const auto cards=rows(reader);
        const auto restored=std::ranges::find_if(cards,[&](const auto& row){return row.at("name")==suffixed;});
        expect(retainedIds.size()==1 && objectAt(first,retainedIds.front()).name==label && cards.size()==3 &&
            restored!=cards.end() && readFile(consumerProfile/imageRelative)==imageBytes &&
            readFile(consumerProfile/relativePreset/L"thumbnail.png")==thumbnail,
            "apply restores the selected scene and files and resolves the long-name collision at a UTF-8 boundary");
        restoredShelf=restored->at("id").get<std::string>();
        expect(SUCCEEDED(saveProbeState(coldPath,first)),"persist the applied selection for a cold reopen");
    }
    auto cold=loadProbeState(coldPath);
    expect(SUCCEEDED(cold.code) && cold.found,"cold-read the applied selective preset scene");
    LibraryManager reopened(consumerProfile);
    auto reapplied=apply(reopened,cold.state);
    const auto cards=rows(reopened);
    const auto hasCard=[&](const std::string& key,const std::string& name) {
        return std::ranges::any_of(cards,[&](const auto& row){return row.at("id")==key && row.at("name")==name;});
    };
    expect(readRegistry(reapplied).contents==retainedIds && cards.size()==3 && hasCard(collision,longName) &&
        hasCard(restoredShelf,suffixed),"cold reapply reuses the scene and shelf entries and preserves the recipient's original name");
    const auto place=[&](const std::string& item) {
        return reopened.execute({{"action","objectLibrary.add"},{"id",item},
            {"placement",{{"x",120},{"y",160},{"monitor",""}}}},reapplied,{});
    };
    auto retainedResult=place(restoredShelf);
    expect(SUCCEEDED(retainedResult.code) && retainedResult.scene,"place the restored shelf launcher after cold reapply");
    const auto placedId=stateUnsigned(retainedResult.diagnostics.front().at("selection").front());
    expect(objectAt(*retainedResult.scene,placedId).basic.clickAction==open(label),"the retained stable launch target still resolves");
    const auto displayed=gallery_scene::metadata(*retainedResult.scene);
    const auto* layer=gallery_scene::selection(displayed,placedId);
    const auto displayedImage=consumerProfile/galleryRelative;
    const auto baseImage=consumerProfile/imageRelative;
    const auto sameFixturePath=[](const std::filesystem::path& actual,const std::filesystem::path& expected) {
        auto actualPath=profile_detail::normalized(actual);
        auto expectedPath=profile_detail::normalized(expected);
        return profile_detail::same(actualPath.make_preferred(),expectedPath.make_preferred());
    };
    const auto& placed=objectAt(*retainedResult.scene,placedId);
    expect(layer && placed.basic.image,"cold shelf placement retains the personal-gallery layer");
    expect(sameFixturePath(profile_detail::path(layer->at("base").get<std::string>()),baseImage),
        "the gallery underlay refers to the receiving profile");
    expect(layer->at("applied")==gallery_scene::imagePath(placed) &&
        sameFixturePath(std::filesystem::path(placed.basic.image->path),displayedImage),
        "the applied gallery resource matches the placed image in the receiving profile");
    expect(readFile(baseImage)==imageBytes && readFile(displayedImage)==galleryBytes,
        "the receiving profile retains the underlay and applied resource bytes");
    auto authored=gallery_scene::authoring(*retainedResult.scene);
    const auto& authoredImage=objectAt(authored,placedId).basic.image;
    expect(authoredImage && sameFixturePath(std::filesystem::path(authoredImage->path),baseImage),
        "the restored gallery layer can resolve its underlay for authoring");
    const auto cleared=std::ranges::find_if(cards,[](const auto& row){return row.at("name")=="Clear the old target";});
    expect(cleared!=cards.end(),"find the restored shelf item with the omitted target");
    auto clearedResult=place(cleared->at("id").get<std::string>());
    expect(SUCCEEDED(clearedResult.code) && clearedResult.scene,"place the shelf item whose target was excluded");
    const auto clearedId=stateUnsigned(clearedResult.diagnostics.front().at("selection").front());
    expect(objectAt(*clearedResult.scene,clearedId).basic.clickAction==LaunchAction{},"the omitted launch is unspecified after placement");
}

void verifyPortableShelfExport(const std::filesystem::path& profile,const std::filesystem::path& preset,
    const std::filesystem::path& asset,std::size_t itemCount) {
    const WicApartment apartment;
    const auto pathText=[](const std::filesystem::path& path) {return profile_detail::utf8(path.wstring());};
    const auto checked=[](const LibraryResult& result,const char* description) {
        if (FAILED(result.code)) throw std::runtime_error(std::string(description)+": "+result.status+" "+
            result.errorCode+" "+profile_detail::utf8(result.message)+" "+result.diagnostics.dump());
    };
    const auto blank=emptyState();
    const auto importAsset=[&](LibraryManager& library) {
        checked(library.execute({{"action","asset.importLocal"},{"path",pathText(asset)},{"catalogOnly",true}},blank,{}),
            "install the exact portable asset");
    };
    const auto presetDigest=profile_detail::hash(preset);
    library_detail::ZipReader original(profile_detail::ioPath(preset));
    const auto manifest=json::parse(original.read("manifest.json"));
    const auto& records=manifest.at("objectLibrary");
    expect(manifest.at("version")==6 && !manifest.contains("localScene") && records.size()==itemCount && itemCount>1,
        "verify a portable archive with the expected shelf entries");
    for (const auto& record:records) {
        expect(!record.contains("recipe") && !record.at("objects").empty(),
            "a public shelf item does not include a nested preset");
        for (const auto& object:record.at("objects"))
            expect(!object.at("transform").contains("sortingLayer") && !object.at("transform").contains("loadOrder"),
                "public shelf members have no source scene layers or labels");
    }
    library_detail::ZipReader definition(profile_detail::ioPath(asset));
    const auto assetPin=json::parse(definition.read("manifest.json"));
    const auto& id=manifest.at("id");
    const auto& revision=manifest.at("devRevision");

    const auto bundle=profile/L"Portable shelf starter";
    std::filesystem::create_directory(profile_detail::ioPath(bundle));
    std::filesystem::copy_file(profile_detail::ioPath(preset),profile_detail::ioPath(bundle/L"starter.hudpreset"));
    std::filesystem::copy_file(profile_detail::ioPath(asset),profile_detail::ioPath(bundle/L"starter.hudasset"));
    auto descriptor=json{{"format","WallpaperHUD.Bundle"},{"version",preset_format::bundleVersion},{"buildId",newStateIdentity()},
        {"preset",{{"id",id},{"devRevision",revision},{"hash",manifest.at("hash")},{"file","starter.hudpreset"}}},
        {"assets",json::array({{{"assetId",assetPin.at("assetId")},{"devRevision",assetPin.at("devRevision")},
            {"hash",assetPin.at("hash")},{"file","starter.hudasset"}}})}};
    const auto bundleCommand=json{{"action","app.applyBundledPreset"},{"path",pathText(bundle/L"bundle.json")}};
    profile_detail::write(bundle/L"bundle.json",descriptor.dump());
    const auto destinationProfile=profile/L"Portable shelf starter receiver";
    auto edited=blank;
    {
        LibraryManager receiver(destinationProfile);
        auto initial=receiver.execute(bundleCommand,blank,{});
        checked(initial,"apply a starter with shelf entries");
        expect(initial.scene && initial.diagnostics.front().at("applicableObjectLibraryItems")==itemCount &&
            std::ranges::any_of(initial.diagnostics,[&](const auto& row) {
                return row.at("kind")=="preset-object-library-merge" && row.at("added")==itemCount;
            }),"the first bundle application commits every planned card");
        edited=std::move(*initial.scene);
    }
    LibraryManager starter(destinationProfile);
    const auto originalCards=starter.model().at("objectLibrary").at("rows");
    expect(originalCards.size()==itemCount,"cold-read every bundled shelf entry");
    const auto registry=readRegistry(edited);
    const auto position=std::ranges::find_if(edited.objects,[&](const auto& object) {
        return !registry.isStructural(object.id);
    });
    expect(position!=edited.objects.end(),"find an editable bundled placement");
    const auto movedId=position->id;
    position->transform.x+=47;
    const auto movedX=position->transform.x;
    const auto repeated=starter.execute(bundleCommand,edited,{});
    expect(SUCCEEDED(repeated.code) && !repeated.scene && starter.model().at("objectLibrary").at("rows")==originalCards,
        "skip the same build without replacing shelf entries");
    descriptor["buildId"]=newStateIdentity();
    profile_detail::write(bundle/L"bundle.json",descriptor.dump());
    const auto rebuilt=starter.execute(bundleCommand,edited,{});
    expect(SUCCEEDED(rebuilt.code) && rebuilt.scene && objectAt(*rebuilt.scene,movedId).transform.x==movedX &&
        starter.model().at("objectLibrary").at("rows")==originalCards,"a rebuild preserves edited positions and shelf identities");

    const auto authorPath=profile/L"Portable shelf export";
    LibraryManager author(authorPath);
    importAsset(author);
    auto unrelated=emptyState();
    const auto object=append(unrelated,L"Unrelated local object");
    objectAt(unrelated,object).basic.rectangle=RectangleComponent{20,20,0x90caff,1};
    objectAt(unrelated,object).basic.editExposure.emplace();
    expect(SUCCEEDED(prepareSceneCandidate(unrelated)),"prepare the export profile's independent shelf object");
    const auto registered=author.execute({{"action","asset.saveSelection"},{"name","Unrelated local asset"}},unrelated,{object});
    checked(registered,"register the export profile's independent asset");
    expect(registered.scene.has_value(),"read the registered independent scene");
    checked(author.execute({{"action","objectLibrary.save"},{"name","Unrelated local shelf card"}},*registered.scene,{object}),
        "save the export profile's independent shelf object");
    const auto shelf=authorPath/L"library/object-library-v2/index.json";
    const auto shelfDigest=profile_detail::hash(shelf);
    checked(author.execute({{"action","preset.importLocal"},{"path",pathText(preset)}},blank,{}),"register the source portable preset");
    const auto installed=profile_detail::path(author.model().at("presets").front().at("file").get<std::string>());
    const auto choices=author.execute({{"action","preset.planExport"},{"id",id},{"devRevision",revision}},blank,{});
    checked(choices,"plan export from the registered portable archive");
    const auto& selection=choices.diagnostics.front();
    expect(selection.at("hash")==manifest.at("hash") && selection.at("objectLibrary").size()==itemCount &&
        !selection.at("detailScenes").empty(),
        "list portable shelf items and details in the export plan");
    for (std::size_t index=0;index<itemCount;++index) {
        const auto& row=selection.at("objectLibrary").at(index);
        expect(row.at("id")==records.at(index).at("id") && row.at("name")==records.at(index).at("name"),
            "the plan exposes the portable shelf's original IDs and names");
    }
    const auto linked=std::ranges::find_if(records,[](const auto& item){return !item.at("detailLinks").empty();});
    if (itemCount==2) expect(linked!=records.end(),"the projected fixture includes a shelf launch reference");
    const auto& selected=linked==records.end()?records.front():*linked;

    std::size_t appearancePatches=0;
    for (const bool chooseShelf:{false,true}) {
        const auto output=profile/(chooseShelf?L"Portable explicit shelf.hudpreset":L"Portable default shelf.hudpreset");
        auto command=json{{"action","preset.exportLocal"},{"id",id},{"devRevision",revision},
            {"path",pathText(output)},{"hash",selection.at("hash")}};
        if (chooseShelf) command["objectLibraryIds"]=json::array({selected.at("id")});
        else command["detailSceneIds"]=json::array();
        const auto result=author.execute(command,blank,{});
        checked(result,"export the portable partial selection");
        library_detail::ZipReader filtered(profile_detail::ioPath(output));
        const auto copy=json::parse(filtered.read("manifest.json"));
        const auto& local=copy.at("localScene");
        const auto count=chooseShelf?std::size_t{1}:itemCount;
        expect(copy.at("id")==id && copy.at("devRevision")==revision &&
            result.diagnostics.front().at("hash")==copy.at("hash") && local.at("objectLibrary").size()==count &&
            local.at("detailScenes").size()==(chooseShelf?selection.at("detailScenes").size():0),
            "the local partial copy keeps exactly the requested shelf and detail entries");
        expect(local.at("assetPins").size()==1 && local.at("assetPins").front().at("assetId")==assetPin.at("assetId") &&
            local.at("assetPins").front().at("devRevision")==assetPin.at("devRevision") &&
            local.at("assetPins").front().at("hash")==assetPin.at("hash"),"the copy keeps the exact source asset pin");
        for (const auto* member:{"settings","thumbnail"}) if (manifest.contains(member)) {
            const auto name=manifest.at(member).at("path").get<std::string>();
            expect(copy.at(member)==manifest.at(member) && filtered.read(name)==original.read(name),
                "the copy preserves the source settings or preset thumbnail bytes and hash");
        }
        for (std::size_t index=0;index<count;++index) {
            const auto& record=chooseShelf?selected:records.at(index);
            const auto& item=local.at("objectLibrary").at(index);
            expect(item.at("id")==record.at("id") && item.at("name")==record.at("name"),
                "the copy preserves the source shelf identity and excludes receiving cards");
            const auto key=item.at("id").get<std::string>();
            const auto prefix="local/objects/"+key+"/";
            if (record.contains("previewHash"))
                expect(item.at("previewHash")==record.at("previewHash") &&
                    filtered.read(prefix+"preview.png")==original.read("object-library/"+key+".png"),
                    "the shelf preview retains its original PNG bytes and hash");
            const auto context=json::parse(filtered.read(prefix+"item.json")).at("context");
            expect(context.value("useAssetDisplayHelpers",false)==record.value("useAssetDisplayHelpers",false),
                "the local copy retains the recipe's shared display helpers contract");
            for (const auto& link:record.at("detailLinks"))
                expect(context.at("detailReferences").contains(link.at("name").get<std::string>())==chooseShelf,
                    "the shelf context keeps only references to retained details");
        }
        const auto destination=profile/(chooseShelf?L"Explicit shelf receiver":L"Default shelf receiver");
        {
            LibraryManager receiver(destination);
            importAsset(receiver);
            checked(receiver.execute({{"action","preset.importLocal"},{"path",pathText(output)}},blank,{}),"register the selective copy");
            expect(receiver.model().at("presets").front().at("hash")==copy.at("hash"),"register the filtered archive's verified hash");
        }
        LibraryManager reopened(destination);
        const auto planned=reopened.execute({{"action","preset.planApply"},{"id",id},{"devRevision",revision}},blank,{});
        checked(planned,"plan the selective copy after reopening the profile");
        const auto applied=reopened.execute({{"action","preset.apply"},{"id",id},{"devRevision",revision},
            {"planToken",planned.diagnostics.front().at("planToken")}},blank,{});
        checked(applied,"apply the selective copy in the cold profile");
        expect(applied.scene && readRegistry(*applied.scene).contents.size()==local.at("detailScenes").size(),
            "the applied scene contains exactly the saved details");
        const auto rows=reopened.model().at("objectLibrary").at("rows");
        expect(rows.size()==count,"the cold apply merges all retained cards and no others");
        for (std::size_t index=0;index<count;++index) {
            const auto& record=chooseShelf?selected:records.at(index);
            const auto row=std::ranges::find_if(rows,[&](const auto& saved){return saved.at("name")==record.at("name");});
            expect(row!=rows.end(),"the restored shelf card retains its name");
            const auto& placements=record.at("objects");
            if (std::ranges::any_of(placements,[](const auto& value){return value.at("publicValues").contains("appearance");})) {
                const auto stored=object_library::decodeItem(json::parse(std::ifstream(profile_detail::ioPath(
                    destination/L"library/object-library-v2/items"/profile_detail::path(row->at("id").get<std::string>())/
                    L"item.json"),std::ios::binary)));
                const auto storedInfo=json::parse(stored.scene.libraryMetadata);
                const auto origins=edit_mode::readSceneEdits(stored.scene.libraryMetadata,&storedInfo);
                for (const auto& placement:placements) {
                    const auto& values=placement.at("publicValues");
                    const auto appearance=values.find("appearance");
                    if (appearance==values.end()) continue;
                    const auto name=profile_detail::path(placement.at("name").get<std::string>()).wstring();
                    const auto& source=placement.at("source");
                    const auto isOriginal=[&](const edit_mode::ObjectOrigin& origin,ObjectId candidate) {
                        const auto& instances=storedInfo.at("instances");
                        const auto owner=std::ranges::find_if(instances,[&](const auto& value){return value.at("id")==origin.instanceId;});
                        return owner!=instances.end() &&
                            std::ranges::any_of(owner->at("elements"),[&](const auto& value){return stateUnsigned(value)==candidate;});
                    };
                    const auto findSource=[&](const SavedObject& candidate) {
                        const auto origin=origins.objects.find(candidate.id);
                        return origin!=origins.objects.end() && origin->second.source.assetId==source.at("assetId").get_ref<const std::string&>() &&
                            origin->second.source.prefabId==source.at("prefabId").get_ref<const std::string&>() &&
                            "r1.dev."+std::to_string(origin->second.source.revision)==source.at("sourceRevision").get_ref<const std::string&>() &&
                            placement.at("bindOriginal").get<bool>()==isOriginal(origin->second,candidate.id);
                    };
                    const auto target=std::ranges::find_if(stored.scene.objects,findSource);
                    if (target==stored.scene.objects.end() || !target->basic.image ||
                        std::ranges::count_if(stored.scene.objects,findSource)!=1) {
                        auto observed=json::array();
                        for (const auto& candidate:stored.scene.objects) {
                            const auto origin=origins.objects.find(candidate.id);
                            if (candidate.name!=name && (origin==origins.objects.end() ||
                                origin->second.source.prefabId!=source.at("prefabId").get_ref<const std::string&>())) continue;
                            json row={{"id",candidate.id},{"name",profile_detail::utf8(candidate.name)}};
                            if (origin!=origins.objects.end()) {
                                row["prefabId"]=origin->second.source.prefabId;
                                row["revision"]=origin->second.source.revision;
                                row["original"]=isOriginal(origin->second,candidate.id);
                            }
                            if (candidate.basic.image) {
                                const auto& shadow=candidate.basic.image->shadow;
                                row["shadow"]={shadow.angle,shadow.distance,shadow.opacity};
                            }
                            observed.push_back(std::move(row));
                        }
                        throw std::runtime_error("locate stored appearance for "+placement.at("id").get<std::string>()+
                            ": "+source.dump()+" candidates "+observed.dump());
                    }
                    if (const auto outline=appearance->find("outline");outline!=appearance->end()) {
                        expect(target->basic.outline.has_value(),"restore the shelf outline component");
                        const auto& actual=*target->basic.outline;
                        expect((!outline->contains("color") || outline->at("color")==actual.options.value.color) &&
                            (!outline->contains("width") || outline->at("width")==actual.options.value.width) &&
                            (!outline->contains("enabled") || outline->at("enabled")==actual.enabled) &&
                            (!outline->contains("explicitOptions") || outline->at("explicitOptions")==actual.options.explicitOptions),
                            "preserve the declared outline override in the cold shelf");
                    }
                    if (const auto shadow=appearance->find("imageShadow");shadow!=appearance->end())
                        for (const auto& field:imageShadowFields)
                            if (const auto value=shadow->find(std::string(field.name.substr(std::string_view("image.shadow.").size())));
                                value!=shadow->end())
                                expect(imageShadowValue(target->basic.image->shadow,field.property)==
                                    parseImageShadowPatch(field.property,*value).value,
                                    "preserve the declared image shadow override in the cold shelf");
                    ++appearancePatches;
                }
            }
            const auto& links=record.at("detailLinks");
            if (links.size()!=1 || record.at("roots").size()!=1 || !links.contains(record.at("roots").front().get<std::string>())) continue;
            auto inserted=reopened.execute({{"action","objectLibrary.add"},{"id",row->at("id")},
                {"placement",{{"x",120},{"y",160},{"monitor",""}}}},*applied.scene,{});
            checked(inserted,"place the saved launcher after cold apply");
            expect(inserted.scene.has_value(),"read the placed shelf launcher");
            const auto objectId=stateUnsigned(inserted.diagnostics.front().at("selection").front());
            const auto launch=chooseShelf?open(profile_detail::path(links.begin()->at("name").get<std::string>()).wstring()):LaunchAction{};
            expect(objectAt(*inserted.scene,objectId).basic.clickAction==launch,
                "the restored launcher keeps its target when present and is unspecified when omitted");
        }
    }
    expect(profile_detail::hash(preset)==presetDigest && profile_detail::hash(installed)==presetDigest &&
        profile_detail::hash(shelf)==shelfDigest,"selection leaves the source archives and receiving shelf unchanged");
    std::cout<<"Portable selective export verified with "<<itemCount<<" source shelf entries and "<<
        appearancePatches<<" retained appearance patches.\n";
}

void portableShelfFixture(const std::filesystem::path& profile) {
    const WicApartment apartment;
    LibraryManager writer(profile/L"Portable shelf writer");
    auto scene=adopted(create(emptyState(),L"Shelf tools"));
    const auto launcher=append(scene,L"Shelf launcher");
    const auto spare=append(scene,L"Spare object");
    for (const auto id:{launcher,spare}) {
        objectAt(scene,id).basic.rectangle=RectangleComponent{24,24,0x90caff,1};
        objectAt(scene,id).basic.editExposure.emplace();
    }
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"prepare the portable shelf source scene");
    auto saved=writer.execute({{"action","asset.saveSelection"},{"name","Portable shelf source"}},scene,{launcher,spare});
    expect(SUCCEEDED(saved.code) && saved.scene,"register the portable shelf source asset");
    scene=std::move(*saved.scene);
    objectAt(scene,launcher).basic.clickAction=open(L"Shelf tools");
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"connect the portable shelf launcher to its source detail");
    expect(SUCCEEDED(writer.execute({{"action","objectLibrary.save"},{"name","Portable linked object"}},scene,{launcher}).code) &&
        SUCCEEDED(writer.execute({{"action","objectLibrary.save"},{"name","Portable second object"}},scene,{spare}).code),
        "capture linked and unlinked cards for the portable writer");
    expect(SUCCEEDED(writer.execute({{"action","preset.save"},{"name","Portable shelf fixture"}},scene,{}).code),
        "save the local source before portable projection");
    const auto bundle=profile/L"Portable shelf bundle";
    const auto source=writer.model().at("presets").front();
    const auto exported=writer.execute({{"action","preset.exportBundle"},{"id",source.at("id")},
        {"path",profile_detail::utf8(bundle.wstring())},{"includeObjectLibrary",true}},scene,{});
    expect(SUCCEEDED(exported.code),"project the fixture with the portable writer and its shelf recipes");
    const auto& package=exported.diagnostics.front();
    const auto preset=bundle/profile_detail::path(package.at("preset").at("file").get<std::string>());
    const auto asset=bundle/profile_detail::path(package.at("assets").front().at("file").get<std::string>());
    verifyPortableShelfExport(profile,preset,asset,2);

    LibraryManager consumer(profile/L"Portable linked card receiver");
    const auto blank=emptyState();
    expect(SUCCEEDED(consumer.execute({{"action","asset.importLocal"},{"catalogOnly",true},
        {"path",profile_detail::utf8(asset.wstring())}},blank,{}).code),"install the linked card asset");
    const auto imported=consumer.execute({{"action","preset.importLocal"},{"path",profile_detail::utf8(preset.wstring())}},blank,{});
    expect(SUCCEEDED(imported.code),"register the linked card preset");
    const auto id=imported.diagnostics.front().at("id");
    const auto apply=[&](const ProbeState& current) {
        const auto plan=consumer.execute({{"action","preset.planApply"},{"id",id}},current,{});
        expect(SUCCEEDED(plan.code),"plan the linked card preset");
        auto applied=consumer.execute({{"action","preset.apply"},{"id",id},
            {"planToken",plan.diagnostics.front().at("planToken")}},current,{});
        expect(SUCCEEDED(applied.code) && applied.scene,"apply the linked card preset");
        return std::move(*applied.scene);
    };
    const auto cards=[&]{return consumer.model().at("objectLibrary").at("rows");};
    auto current=apply(blank);
    const auto first=cards();
    const auto linked=std::ranges::find_if(first,[](const auto& row){return row.at("name")=="Portable linked object";});
    expect(first.size()==2 && linked!=first.end(),"identify the original linked card");
    const auto reused=[&] {
        const auto rows=cards();
        expect(rows.size()==2 && std::ranges::any_of(rows,[&](const auto& row){return row.at("id")==linked->at("id");}),
            "reuse the linked card when its previous target is no longer live");
    };
    const auto previousScene=current.sceneId;
    current=apply(blank);
    expect(current.sceneId!=previousScene,"the next apply starts in a different scene");
    reused();
    current=adopted(create(current,L"Unrelated"));
    const auto removed=findContent(readRegistry(current),current,L"Shelf tools");
    expect(removed.has_value(),"locate the previous target before removal");
    current=apply(adopted(detail_scene::erase(current,*removed)));
    reused();
    const auto original=findContent(readRegistry(current),current,L"Shelf tools");
    expect(original && *original!=*removed,"replace the retired detail ID in the same scene");
    current=apply(adopted(rename(current,*original,L"Renamed tools")));
    const auto second=findContent(readRegistry(current),current,L"Shelf tools");
    expect(second && *second!=*original && objectAt(current,*original).name==L"Renamed tools",
        "the original target and the new detail coexist");
    const auto verifyTargets=[&] {
        const auto rows=cards();
        std::size_t checked=0;
        for (const auto& row:rows) {
            if (row.at("name")=="Portable second object") continue;
            const auto placed=consumer.execute({{"action","objectLibrary.add"},{"id",row.at("id")},
                {"placement",{{"x",120},{"y",160},{"monitor",""}}}},current,{});
            expect(SUCCEEDED(placed.code) && placed.scene,"place the linked card");
            const auto object=stateUnsigned(placed.diagnostics.front().at("selection").front());
            expect(objectAt(*placed.scene,object).basic.clickAction==open(row.at("id")==linked->at("id")?
                L"Renamed tools":L"Shelf tools"),"each portable card keeps its own live detail target");
            ++checked;
        }
        expect(checked==2 && rows.size()==3,"reuse only the cards with equivalent targets");
    };
    verifyTargets();
    current=apply(current);
    verifyTargets();
}

// Recreate the five name collisions written by the previous release in the
// isolated installation, then use exactly the startup repair used by LibraryService.
void verifySpongeGalleryUpgrade(const std::filesystem::path& root) {
    namespace repository=asset_resource_repository;
    const auto expected=repository::readIndex(root);
    auto previous=expected;
    std::size_t collisions{};
    for (auto& row:previous.at("entries")) {
        if (!row.contains("gallery")) continue;
        auto& gallery=row.at("gallery");
        if (!gallery.contains("linkedResources")) continue;
        const auto& links=gallery.at("linkedResources");
        expect(links.size()==1,"each affected Sponge gallery entry has one retained member");
        row["runtimeFile"]=links.begin().key();
        row["sha256"]=links.begin().value();
        row.erase("gallery");
        ++collisions;
    }
    expect(collisions==5,"the published Sponge archive has five verified same-name collisions");
    const auto catalog=root/L"library/catalog.json";
    auto state=json::parse(std::ifstream(profile_detail::ioPath(catalog),std::ios::binary));
    state["assetResourceRepositoryVersion"]=1;
    profile_detail::write(repository::indexPath(root),previous.dump());
    profile_detail::write(catalog,state.dump());
    {
        LibraryManager upgrade(root);
        upgrade.initializeAssetResourceRepository();
    }
    expect(repository::readIndex(root)==expected,"startup restores exactly the fresh asset resource index");
    const auto restored=json::parse(std::ifstream(profile_detail::ioPath(catalog),std::ios::binary));
    expect(restored.at("assetResourceRepositoryVersion")==2,"the completed repair is persistent");
    std::cout<<"Verified cold repair of five previous-release gallery registrations.\n"<<std::flush;
}

void verifySpongeGallery(const std::filesystem::path& root,const std::filesystem::path& asset,const ProbeState& scene) {
    library_detail::ZipReader package(profile_detail::ioPath(asset));
    const auto manifest=json::parse(package.read("manifest.json"));
    const auto defaults=std::make_shared<asset_gallery::Defaults>(asset_gallery::readPackage(manifest));
    const auto gallery=object_editor_gallery::scan(defaults,root,{},{});
    const auto verify=[&](const SavedObject& object) {
        expect(object.basic.image.has_value(),"a Sponge image object has a display image");
        const auto& path=object.basic.image->path;
        const auto entry=gallery.idForRuntime(path);
        const auto* image=entry?gallery.find(*entry):nullptr;
        expect(image && image->assetId==defaults->assetId &&
            profile_detail::same(profile_detail::normalized(image->path),profile_detail::normalized(path)),
            "the preview opens the exact current asset gallery entry, without a retained-image fallback");
    };
    const auto group=std::ranges::find_if(scene.objects,[](const auto& object) {
        return object.custom.objectGroup && object.custom.objectGroup->cells.size()==9;
    });
    expect(group!=scene.objects.end(),"find the nine-slot Sponge grid");
    for (const auto& [_,slot]:group->custom.objectGroup->cells) {
        const auto child=std::ranges::find_if(scene.links,[&](const auto& link) {
            return link.parent==slot && objectAt(scene,link.child).custom.item;
        });
        expect(child!=scene.links.end(),"each hotbar slot contains an image item");
        verify(objectAt(scene,child->child));
    }
    const auto details=readRegistry(scene).contents;
    std::size_t detailImages{};
    for (const auto& link:scene.links) {
        if (std::ranges::find(details,link.parent)!=details.end()) {
            const auto& item=objectAt(scene,link.child);
            if (item.basic.image && (item.custom.item || gallery.idForRuntime(item.basic.image->path))) {
                verify(item);
                ++detailImages;
            }
        }
    }
    expect(detailImages==7,"check all seven public placements in the More scene, including the ground");
    const auto shelf=root/L"library/object-library-v2";
    const auto read=[](const auto& file) {
        return json::parse(std::ifstream(profile_detail::ioPath(file),std::ios::binary));
    };
    const auto index=read(shelf/L"index.json");
    std::size_t images{};
    for (const auto& row:index.at("entries")) {
        const auto item=object_library::decodeItem(read(shelf/L"items"/profile_detail::path(row.at("id").get<std::string>())/L"item.json"));
        for (const auto& object:item.scene.objects) if (object.basic.image) {
            verify(object);
            ++images;
        }
    }
    expect(index.at("entries").size()==5 && images==35,"check every image in the five published shelf groups");
    std::cout<<"Verified exact gallery entries for nine hotbar items, "<<detailImages<<" detail items and "<<images<<" shelf images.\n";
}

void verifySpongeCoexistence(const std::filesystem::path& root,const std::filesystem::path& asset,
                             const std::filesystem::path& source,bool publishedFirst) {
    const auto blank=emptyState();
    const auto document=[](const auto& path) {
        return json::parse(std::ifstream(profile_detail::ioPath(path),std::ios::binary));
    };
    const auto dev=document(source/L"manifest.json");
    library_detail::ZipReader package(profile_detail::ioPath(asset));
    const auto release=json::parse(package.read("manifest.json"));
    const json local={{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}};
    const json published={{"action","asset.importLocal"},{"catalogOnly",true},{"path",profile_detail::utf8(asset.wstring())}};
    {
        LibraryManager installer(root);
        for (const auto* request:{publishedFirst?&published:&local,publishedFirst?&local:&published}) {
            const auto result=installer.execute(*request,blank,{});
            if (FAILED(result.code)) throw std::runtime_error("install both asset origins: "+profile_detail::utf8(result.message));
        }
    }
    const auto catalog=document(root/L"library/catalog.json");
    const auto& card=catalog.at("assets").front();
    expect(card.at("latestRevision")==dev.at("revision") && card.at("revisions").size()==2,
        "Studio keeps the editable head selected regardless of import order");
    for (const auto* parsed:{&dev,&release})
        expect(std::ranges::any_of(card.at("revisions"),[&](const auto& row) {
            return row.at("revision")==parsed->at("revision") && row.at("hash")==parsed->at("hash");
        }),"both immutable release and editable source retain their exact hashes");
}

void verifyPortableResourceExport(const std::filesystem::path& profile,const std::filesystem::path& preset,
    const std::filesystem::path& asset) {
    const auto pathText=[](const auto& file){return profile_detail::utf8(file.wstring());};
    const auto producer=profile/L"Image supplier";
    LibraryManager writer(producer);
    const auto bitmap=profile/L"외부 공급 이미지 😶.bmp";
    writeFixtureBitmap(bitmap,64,64);
    ImageCache images(producer/L"images");
    const auto decoded=images.load(bitmap.wstring());
    expect(bool(decoded),"decode the independent image supply");
    auto base=emptyState();
    const auto object=append(base,L"Image supplier");
    objectAt(base,object).basic.image=SavedImage{decoded->storagePath,64,64};
    objectAt(base,object).basic.editExposure.emplace();
    expect(SUCCEEDED(prepareSceneCandidate(base)),"prepare the supplying asset");
    const auto supplied=writer.execute({{"action","asset.saveSelection"},{"name","Image supplier"}},base,{object});
    expect(SUCCEEDED(supplied.code) && supplied.scene,"save the supplying asset");
    const auto entries=asset_resource_repository::read(producer).entries();
    expect(!entries.empty() && entries.front().kind=="image","read the actual supplier key");
    const auto& supply=entries.front();
    const auto supplier=profile/L"외부 공급.hudasset";
    expect(SUCCEEDED(writer.execute({{"action","asset.exportLocal"},{"id",supply.assetId},
        {"path",pathText(supplier)}},*supplied.scene,{}).code),"export the independent supplier");
    library_detail::ZipReader source(profile_detail::ioPath(preset));
    for (const auto target:{"shelf","main","detail","scope"}) {
        // Derive local fixtures from the same public file. The original stays untouched.
        const auto directory=profile/profile_detail::path(target);
        std::filesystem::create_directory(profile_detail::ioPath(directory));
        auto manifest=json::parse(source.read("manifest.json"));
        const bool detail=std::string_view(target)=="detail";
        const bool scope=std::string_view(target)=="scope";
        const bool shelf=std::string_view(target)=="shelf";
        auto& owner=shelf?manifest.at("objectLibrary").front():manifest;
        auto requirement=json{{"assetId",supply.assetId},{"type","image"},{"name",supply.name}};
        owner.at("resourceRequirements").push_back(requirement);
        requirement["source"]="asset";
        if (scope) manifest.at("scopedResourceSelections").front().at("selection")=requirement;
        else {
            auto& placements=owner.at(shelf?"objects":"placements");
            const auto selected=std::ranges::find_if(placements,[&](const auto& placement) {
                return placement.at("id")==(shelf?"object-4361":detail?"object-4641":"object-4620");
            });
            expect(selected!=placements.end(),"find the actual public main or detail placement");
            (*selected)["resourceSelections"]["image"]=requirement;
        }
        manifest.erase("hash");
        const auto payload=directory/L"payload";
        profile_detail::write(payload,manifest.dump());
        manifest["hash"]=profile_detail::hash(payload);
        const auto variant=directory/L"original.hudpreset";
        {
            library_detail::ZipWriter zip(profile_detail::ioPath(variant));
            for (const auto& [name,_]:source.entries()) {
                if (name=="manifest.json") continue;
                source.extract(name,profile_detail::ioPath(payload));
                zip.addFile(name,profile_detail::ioPath(payload));
            }
            profile_detail::write(payload,manifest.dump());
            zip.addFile("manifest.json",profile_detail::ioPath(payload));
            zip.finish();
        }
        const auto digest=profile_detail::hash(variant);
        const auto blank=emptyState();
        LibraryManager receiver(directory/L"Receiver");
        const auto install=[&](const auto& file) {
            expect(SUCCEEDED(receiver.execute({{"action","asset.importLocal"},{"path",pathText(file)},
                {"catalogOnly",true}},blank,{}).code),"install a resource fixture asset");
        };
        install(asset);
        const auto imported=receiver.execute({{"action","preset.importLocal"},{"path",pathText(variant)}},blank,{});
        expect(SUCCEEDED(imported.code),"register the portable independent supplier fixture");
        const auto id=imported.diagnostics.front().at("id");
        const auto plan=receiver.execute({{"action","preset.planApply"},{"id",id}},blank,{});
        if (shelf) {
            expect(FAILED(plan.code) && plan.errorCode=="PRESET_OBJECT_LIBRARY_UNAVAILABLE",
                "ordinary apply requires the complete portable shelf");
            const auto selected=directory/L"selected.hudpreset";
            const auto include=[&]{return receiver.execute({{"action","preset.exportLocal"},{"id",id},
                {"path",pathText(selected)},{"hash",manifest.at("hash")},{"objectLibraryIds",json::array({owner.at("id")})}},blank,{});};
            const auto missing=include();
            expect(FAILED(missing.code) && missing.errorCode=="PRESET_OBJECT_LIBRARY_UNAVAILABLE" &&
                !std::filesystem::exists(profile_detail::ioPath(selected)),"a selected card requires its actual supply");
            const auto omitted=directory/L"omitted.hudpreset";
            auto retained=json::array();
            for (const auto& card:manifest.at("objectLibrary")) if (card.at("id")!=owner.at("id")) retained.push_back(card.at("id"));
            const auto filtered=receiver.execute({{"action","preset.exportLocal"},{"id",id},{"path",pathText(omitted)},
                {"hash",manifest.at("hash")},{"objectLibraryIds",retained}},blank,{});
            if (FAILED(filtered.code)) throw std::runtime_error("omit only the unavailable shelf card: "+filtered.errorCode);
            library_detail::ZipReader result(profile_detail::ioPath(omitted));
            const auto records=json::parse(result.read("manifest.json")).at("localScene").at("objectLibrary");
            auto actual=json::array();
            for (const auto& record:records) actual.push_back(record.at("id"));
            expect(actual==retained,"keep all other cards and their original IDs");
            install(supplier);
            expect(SUCCEEDED(include().code) && profile_detail::hash(variant)==digest,
                "restore the exact selected card after installing its supply");
            std::cout<<"Verified selected and omitted portable shelf supply"<<std::endl;
            continue;
        }
        const auto fallback=[&](const auto& row) {
            return row.at("kind")=="preset-resource" && row.at("assetId")==supply.assetId && row.at("status")=="fallback";
        };
        expect(SUCCEEDED(plan.code) && plan.diagnostics.front().at("requiresConfirmation")==true &&
            plan.diagnostics.front().at("skippedPlacements")==0 && std::ranges::any_of(plan.diagnostics,fallback),
            "the normal application plan reports only a recoverable missing supply");
        const auto full=directory/L"full.hudpreset";
        expect(SUCCEEDED(receiver.execute({{"action","preset.exportLocal"},{"id",id},{"path",pathText(full)}},blank,{}).code)
            && profile_detail::hash(full)==digest,"a full copy preserves the original selection");
        const auto output=directory/L"partial.hudpreset";
        const auto partial=[&]{return receiver.execute({{"action","preset.exportLocal"},{"id",id},
            {"path",pathText(output)},{"hash",manifest.at("hash")},{"detailSceneIds",json::array()}},blank,{});};
        const auto result=partial();
        if (detail) {
            expect(SUCCEEDED(result.code),"a missing image on an omitted detail does not block export");
        } else {
            expect(FAILED(result.code) && result.errorCode=="PRESET_EXPORT_RESOURCE_UNAVAILABLE" &&
                std::ranges::any_of(result.diagnostics,fallback) && !std::filesystem::exists(profile_detail::ioPath(output)) &&
                std::ranges::none_of(std::filesystem::directory_iterator(profile_detail::ioPath(directory)),[](const auto& file){
                    return file.path().extension()==L".pending";
                }),"never persist a fallback for a retained placement or independent scope");
            install(supplier);
            expect(SUCCEEDED(partial().code),"retry selective export after installing the missing supply");
        }
        library_detail::ZipReader copy(profile_detail::ioPath(output));
        const auto local=json::parse(copy.read("manifest.json")).at("localScene");
        expect(local.at("detailScenes").empty() && profile_detail::hash(variant)==digest &&
            std::ranges::any_of(local.at("resources"),[&](const auto& hash){return hash==supply.sha256;})==!detail,
            "preserve only the selected resource bytes in the exported scene");
        std::cout<<"Verified optional portable supply: "<<target<<std::endl;
    }
}

void verifySpongeTemplateBindings(LibraryManager& library,const ProbeState& scene) {
    const auto info=json::parse(scene.libraryMetadata);
    const auto& member=info.at("instances").front();
    const auto& deployed=member.at("elements");
    const auto full=library.execute({{"action","asset.add"},{"id",member.at("assetId")},
        {"revision",member.at("revision")},{"expectedHash",member.at("hash")}},emptyState(),{});
    expect(SUCCEEDED(full.code) && full.scene,"add the complete Sponge asset separately from the preset");
    const auto direct=library.compileUserEditBindings(*full.scene);
    const auto all=json::parse(full.scene->libraryMetadata).at("instances").front().at("elements");
    expect(!deployed.empty() && deployed.size()<all.size() && direct->model.at("diagnostics").empty() &&
        !direct->editorBindings.empty(),"bind every mapped object in the direct asset");
    const auto projected=library.compileUserEditBindings(scene);
    std::cout<<"Sponge preset mappings "<<deployed.size()<<"/"<<all.size()
        <<", diagnostics "<<projected->model.at("diagnostics").size()<<std::endl;
    expect(projected->model.at("diagnostics").empty() && !projected->editorBindings.empty(),
        "omit only undeployed component templates and retain portable bindings");
    auto variant=scene;
    auto metadata=info;
    auto& elements=metadata.at("instances").front().at("elements");
    elements=json::object();
    variant.libraryMetadata=metadata.dump();
    const auto empty=library.compileUserEditBindings(variant);
    const auto& warnings=empty->model.at("diagnostics");
    expect(warnings.size()==1 && warnings.front().at("warningCode")=="USER_EDIT_CONTROL_SKIPPED" &&
        warnings.front().at("controlId")=="more-open-bubble-effects" && !empty->editorBindings.empty(),
        "empty mappings omit templates but still diagnose the explicit control for stable object 337");
    const auto missing=std::ranges::find_if(direct->editorBindings,[](const auto& pair) {
        return pair.first.second.starts_with("cc-");
    });
    expect(missing!=direct->editorBindings.end(),"locate a verified component template on the direct asset");
    const auto& declaration=missing->second.declaration;
    const auto key=std::to_string(stateUnsigned(declaration.at("target").at("objectId")));
    elements[key]=scene.nextObjectId+100;
    variant.libraryMetadata=metadata.dump();
    const auto broken=library.compileUserEditBindings(variant);
    expect(std::ranges::any_of(broken->model.at("diagnostics"),[&](const auto& row) {
        return row.at("warningCode")=="USER_EDIT_COMPONENT_CONTROL_SKIPPED" && row.at("controlId")==missing->first.second;
    }),"report a mapped template whose runtime object is missing");
}

void spongePresetDetailOrigin(const std::filesystem::path& profile,const std::filesystem::path& preset,
    const std::filesystem::path& asset,bool placementOnly=false,const std::filesystem::path& source={},bool effectsOnly=false) {
    const WicApartment apartment;
    const auto presetHash=profile_detail::hash(preset);
    const auto root=profile/L"Sponge detail origin";
    auto scene=emptyState();
    if (!source.empty()) {
        verifySpongeCoexistence(profile/L"Published first",asset,source,true);
        verifySpongeCoexistence(root,asset,source,false);
    } else {
        {
            LibraryManager installer(root);
            const auto installed=installer.execute({{"action","asset.importLocal"},{"catalogOnly",true},
                {"path",profile_detail::utf8(asset.wstring())}},scene,{});
            expect(SUCCEEDED(installed.code),"install the exact Sponge dependency");
        }
        if (!placementOnly && !effectsOnly) verifySpongeGalleryUpgrade(root);
    }
    LibraryManager library(root);
    const auto imported=library.execute({{"action","preset.importLocal"},{"path",profile_detail::utf8(preset.wstring())}},scene,{});
    expect(SUCCEEDED(imported.code),"register the exact published Sponge preset");
    const auto id=imported.diagnostics.front().at("id");
    const auto apply=[&](const ProbeState& current) {
        const auto plan=library.execute({{"action","preset.planApply"},{"id",id}},current,{});
        expect(SUCCEEDED(plan.code),"plan the original Sponge preset");
        auto result=library.execute({{"action","preset.apply"},{"id",id},
            {"planToken",plan.diagnostics.front().at("planToken")}},current,{});
        if (FAILED(result.code) || !result.scene) throw std::runtime_error("apply Sponge preset: "+result.diagnostics.dump());
        return std::move(*result.scene);
    };
    scene=apply(scene);
    const auto detail=findContent(readRegistry(scene),scene,L"더보기");
    expect(detail.has_value(),"first apply creates the More detail");
    if (effectsOnly) {
        const auto instanceId=json::parse(scene.libraryMetadata).at("instances").front().at("id");
        auto enabled=library.execute({{"action","userEdit.set"},{"instanceId",instanceId},
            {"controlId","more-open-bubble-effects"},{"value",true},{"sceneId",scene.sceneId},
            {"expectedGeneration",scene.generation}},scene,{});
        expect(SUCCEEDED(enabled.code) && enabled.scene,"turn on the exact Sponge option in the isolated public preset");
        scene=std::move(*enabled.scene);
        const auto& info=json::parse(scene.libraryMetadata);
        const auto effectId=info.at("instances").front().at("elements").at("337").get<ObjectId>();
        expect(objectAt(scene,effectId).transform.active,"the Sponge option activates its stable effect object");
        scene=adopted(create(scene,L"새 빈 하위 장면"));
        scene=adopted(create(scene,L"객체가 있는 하위 장면"));
        const auto localDetail=readRegistry(scene).contents.back();
        const auto playlist=std::ranges::find(scene.audio.playlists,"bubble-sfx",&AssetAudioPlaylist::id);
        expect(playlist!=scene.audio.playlists.end() && !playlist->tracks.empty(),"use an installed audio resource");
        const auto local=append(scene,L"장면 전용 효과음");
        objectAt(scene,local).basic.audioPlayback=AudioPlaybackComponent{playlist->tracks.front()};
        scene.audio.events.push_back({local,PlaybackEvent::DetailSceneOpen});
        scene.links.push_back({localDetail,local});
        const auto path=root/L"scene.bin";
        expect(SUCCEEDED(prepareSceneCandidate(scene)) && SUCCEEDED(saveProbeState(path,scene)),
            "save the Sponge effect and two new details to the isolated profile");
        probe_test::NativeProbeHost host;
        host.start(path,SW_HIDE,true,{}, {},false);
        host.checkSpongeDetailOpenEffects(local);
        expect(host.close(),"close the isolated Sponge opening-effect scene");
        return;
    }
    if (source.empty() && !placementOnly) {
        verifySpongeTemplateBindings(library,scene);
        verifyPortableResourceExport(profile,preset,asset);
    }
    if (!source.empty()) {
        library_detail::ZipReader package(profile_detail::ioPath(asset));
        const auto release=json::parse(package.read("manifest.json"));
        const auto applied=json::parse(scene.libraryMetadata).at("instances");
        expect(applied.size()==1 && applied.front().at("hash")==release.at("hash"),
            "the imported public preset uses its exact public asset, leaving the authoring head intact");
        std::cout<<"Verified both import orders and exact public scene binding.\n"<<std::flush;
    }
    if (!placementOnly) verifySpongeGallery(root,asset,scene);
    if (placementOnly) {
        const auto sand=std::ranges::find_if(scene.links,[&](const auto& link) {
            const auto& object=objectAt(scene,link.child);
            return link.parent==*detail && object.custom.item && object.transform.leftClickAllowed &&
                object.transform.rightClickAllowed && object.transform.sortingLayer==SortingLayer::Inventory;
        });
        expect(sand!=scene.links.end(),"find a verified sand launch object in the original More scene");
        const auto rows=library.model().at("objectLibrary").at("rows");
        const auto shelf=std::ranges::find_if(rows,[](const auto& row) {return row.at("name")=="불가사리 집";});
        expect(shelf!=rows.end(),"read the real preset's saved sand objects");
        const auto path=profile/L"Sponge detail origin"/L"probe-state.bin";
        expect(SUCCEEDED(saveProbeState(path,scene)),"save the isolated real preset for the native menu fixture");
        probe_test::NativeProbeHost host;
        host.start(path,SW_HIDE,true,{}, {},false);
        host.checkDetailObjectPlacement(*detail,sand->child,shelf->at("id").get<std::string>());
        const auto after=host.acceptedScene();
        expect(host.close(),"close the isolated More placement session");
        auto cold=loadProbeState(path);
        expect(cold.found && SUCCEEDED(cold.code) && cold.state.objects.size()==after.objects.size() &&
            cold.state.links==after.links,"cold-read the same detail and root placements");
        for (const auto& object:after.objects) {
            const auto& saved=objectAt(cold.state,object.id);
            expect(saved.transform.loadOrder==object.transform.loadOrder && saved.transform.sortingLayer==object.transform.sortingLayer,
                "cold-read the exact order and layer of each placed object");
        }
        for (const auto& previous:scene.objects)
            expect(objectAt(cold.state,previous.id).transform.sortingLayer==previous.transform.sortingLayer,
                "placing objects leaves existing Desktop and highlight layers intact");
        expect(profile_detail::hash(preset)==presetHash,"the placement fixture leaves the original public preset intact");
        return;
    }
    scene=apply(scene);
    expect(readRegistry(scene).contents==std::vector{*detail},"reapply reuses the unchanged More detail");
    const auto member=std::ranges::find_if(scene.links,[&](const auto& link) {
        const auto& item=objectAt(scene,link.child).custom.item;
        return link.parent==*detail && item && item->tooltip && item->tooltip->enabled;
    });
    expect(member!=scene.links.end(),"the archived Sponge More detail has a direct Item");
    const auto memberId=member->child;
    auto& edited=objectAt(scene,memberId);
    const auto buttonEnabled=!edited.transform.rightClickAllowed;
    edited.transform.rightClickAllowed=buttonEnabled;
    expect(SUCCEEDED(prepareSceneCandidate(scene)),"validate the changed archived Sponge detail");
    const auto path=profile/L"Sponge More 😶.bin";
    std::optional<ObjectId> numbered;
    for (int pass=0;pass<2;++pass) {
        expect(SUCCEEDED(saveProbeState(path,scene)),"commit the edited Sponge detail before reapply");
        const auto reopened=loadProbeState(path);
        expect(reopened.found && SUCCEEDED(reopened.code),"reopen the edited Sponge detail");
        scene=apply(reopened.state);
        const auto registry=readRegistry(scene);
        if (!numbered) numbered=findContent(registry,scene,L"더보기 (2)");
        expect(numbered && registry.contents==std::vector{*detail,*numbered} && objectAt(scene,*detail).name==L"더보기" &&
            objectAt(scene,memberId).transform.rightClickAllowed==buttonEnabled,
            "reapply protects the edited More and reuses its unchanged numbered copy");
        expect(std::ranges::any_of(scene.objects,[&](const auto& object) {
            return object.basic.clickAction && object.basic.clickAction->type==LaunchType::DetailScene &&
                object.basic.clickAction->path==L"더보기 (2)";
        }),"the preset's More launcher resolves to the numbered copy");
    }
    const auto cards=library.model().at("objectLibrary").at("rows");
    const auto card=std::ranges::find_if(cards,[](const auto& row) {return row.at("name")=="불가사리 집";});
    expect(card!=cards.end(),"locate a shelf group with an asset tooltip in the public preset");
    const edit_mode::scene_detail::SceneIndex originalIndex(scene);
    const auto bindings=library.compileUserEditBindings(scene);
    expect(bindings!=nullptr,"compile the actual copied preset's editing policies");
    for (const auto parent:{*detail,*numbered}) {
        const auto originalItem=std::ranges::find_if(scene.objects,[&](const SavedObject& object) {
            return originalIndex.graph.parent(object.id)==parent && object.custom.item &&
                object.custom.item->tooltip && object.custom.item->tooltip->enabled;
        });
        expect(originalItem!=scene.objects.end(),"find the existing detail tooltip in each copy");
        const auto& tooltip=*originalItem->custom.item->tooltip;
        expect(contentAncestor(readRegistry(scene),originalIndex.graph,tooltip.displayObjectId)==parent &&
            contentAncestor(readRegistry(scene),originalIndex.graph,tooltip.textObjectId)==parent,
            "each copy has its own existing shared balloon and text");
        const auto placed=library.execute({{"action","objectLibrary.add"},{"id",card->at("id")},
            {"placement",{{"x",120},{"y",160},{"monitor",""},{"detail",parent}}}},scene,{});
        if (FAILED(placed.code) || !placed.scene) throw std::runtime_error("place public shelf group in detail "+
            std::to_string(parent)+": "+profile_detail::utf8(placed.message));
        std::size_t linked=0;
        for (const auto& selectedId:placed.diagnostics.front().at("selection")) {
            const auto& object=objectAt(*placed.scene,stateUnsigned(selectedId));
            if (!object.custom.item || !object.custom.item->tooltip || !object.custom.item->tooltip->enabled) continue;
            const auto& target=*object.custom.item->tooltip;
            expect(target.displayObjectId==tooltip.displayObjectId && target.textObjectId==tooltip.textObjectId,
                "the shelf Item reuses the verified helpers of the requested detail");
            ++linked;
        }
        expect(linked>0,"place at least one Item with a shared tooltip in each copy");
        const auto& owner=bindings->editModeOwners.at(originalItem->id);
        const auto& policy=*bindings->editModePolicies.at(owner);
        const auto& stableTooltip=policy.declaration.detailSceneItemTooltip;
        expect(stableTooltip && policy.runtimeObjects.at(stableTooltip->display)==
            objectAt(scene,memberId).custom.item->tooltip->displayObjectId &&
            policy.runtimeObjects.at(stableTooltip->text)==objectAt(scene,memberId).custom.item->tooltip->textObjectId,
            "the primary asset helper IDs continue to identify the original detail");
        const auto recipe=std::ranges::find(policy.declaration.prefabs,edit_mode::launchPrefabId,&edit_mode::PrefabDefinition::id);
        expect(recipe!=policy.declaration.prefabs.end(),"locate the public launch object recipe");
        const edit_mode::Placement placement{owner,parent,{120,160},ObjectPosition::Desktop,SortingLayer::Inventory};
        const auto node=edit_mode::prepareCreationRecipeNode(policy,*recipe,scene,originalIndex.graph,placement,true);
        edit_mode::SceneScope scope;
        scope.sceneId=scene.sceneId;
        scope.verifiedCreationInstance=edit_mode::SceneScope::VerifiedCreationInstance{owner,policy.assetId};
        policy.addPlacementOwners(scope.owners,owner);
        const auto made=adopted(edit_mode::insertObjects(scene,scope,std::span(&node,1),placement,{}));
        const auto checkCreated=[&](const ProbeState& candidate,ObjectId newItem) {
            const auto& item=objectAt(candidate,newItem).custom.item;
            expect(item && item->tooltip && item->tooltip->displayObjectId==tooltip.displayObjectId &&
                item->tooltip->textObjectId==tooltip.textObjectId,
                "new launch objects use the same shared tooltip as that detail's existing Items");
        };
        checkCreated(made,made.selectedId);
        const auto& verified=*bindings->verifiedInstances.at(owner);
        ProfileTransaction placementView(profile/L"Sponge detail origin",newStateIdentity());
        const auto prepared=library.execute({{"action",edit_mode::placeInstalledPrefabAction},{"id",policy.assetId},
            {"instanceId",owner},{"prefabId",recipe->id},{"hash",verified.packageHash},{"revision",policy.revision},
            {"sceneId",scene.sceneId},{"expectedGeneration",stateWireUnsigned(scene.generation)},{"english",true},
            {"placement",{{"x",120},{"y",160},{"monitor",""},{"detail",parent},
                {"layer",static_cast<unsigned>(placement.sortingLayer)},{"position",static_cast<unsigned>(placement.position)},
                {"behindDesktopIcons",false}}}},scene,{});
        if (FAILED(prepared.code) || !prepared.scene) throw std::runtime_error("place public recipe in detail: "+
            profile_detail::utf8(prepared.message));
        checkCreated(*prepared.scene,stateUnsigned(prepared.diagnostics.front().at("selection").front()));
        placementView.rollback();
    }
    auto changedHelper=scene;
    const auto& copies=bindings->editModePolicies.at(bindings->editModeOwners.at(memberId))->detailTooltips;
    const auto copiedText=copies.at(*numbered).text;
    objectAt(changedHelper,copiedText).basic.text->content=L"독립 편집";
    expect(SUCCEEDED(prepareSceneCandidate(changedHelper)),"prepare a customized display graph in the numbered detail");
    const auto changedBindings=library.compileUserEditBindings(changedHelper);
    const auto& changedPolicy=*changedBindings->editModePolicies.at(bindings->editModeOwners.at(memberId));
    expect(!edit_mode::itemTooltipForPlacement(changedPolicy,readRegistry(changedHelper),originalIndex.graph,*numbered),
        "a modified copy does not fall back to another detail's tooltip");
    const auto blocked=library.execute({{"action","objectLibrary.add"},{"id",card->at("id")},
        {"placement",{{"x",120},{"y",160},{"monitor",""},{"detail",*numbered}}}},changedHelper,{});
    expect(FAILED(blocked.code) && !blocked.scene && objectAt(changedHelper,copiedText).basic.text->content==L"독립 편집",
        "a modified private graph is never substituted for the asset's verified tooltip");
    expect(profile_detail::hash(preset)==presetHash,"applying leaves the signed preset archive intact");
}

void sceneOpeningProtection() {
    auto scene=emptyState();
    const auto loose=append(scene,L"");
    const auto assetOwned=append(scene,L"");
    const auto galleryMissing=append(scene,L"");
    const auto draft=append(scene,L"");
    const auto supplied=append(scene,L"");
    const auto linked=append(scene,L"");
    const auto clicked=append(scene,L"");
    const auto hovered=append(scene,L"");
    const auto named=append(scene,L"의도적으로 비어 있음");
    const auto source=append(scene,L"Source",makeObjectAction({clicked,ObjectActionMode::Enable}));
    const auto brokenPath=append(scene,L"");
    const auto disabled=append(scene,L"");
    const auto slot=append(scene,L"");
    objectAt(scene,source).basic.hoverSend=HoverSendComponent{{hovered}};
    objectAt(scene,galleryMissing).basic.image.emplace();
    objectAt(scene,brokenPath).basic.image=SavedImage{L"missing-image.png"};
    objectAt(scene,disabled).basic.image.emplace();
    objectAt(scene,disabled).disabledComponents.insert(ComponentType::Image);
    objectAt(scene,slot).custom.slot.emplace();
    scene.links.push_back({linked,named});
    const json metadata={{"version",2},{"instances",json::array({{{"id","fixture"},{"elements",{{"1",assetOwned}}}}})},
        {personalGalleryMetadataKey,{{"images",{{std::to_string(galleryMissing),{{"missing",true}}}}},{"geometry",json::object()}}},
        {resource_layers::selectionKey,{{"authoredObjects",{{std::to_string(draft),json::object()}}}}},
        {resource_consumers::supplyMetadataKey,{{resource_consumers::supplySlot(supplied,"image",{}),{{"type","image"}}}}}};
    scene.libraryMetadata=metadata.dump();
    const auto removed=prepareSceneOpening(scene);
    expect(removed.removed==1 && removed.renamed==0 && std::ranges::find(scene.objects,loose,&SavedObject::id)==scene.objects.end(),
        "only the unreferenced and unowned blank is removed");
    for (const auto id:{assetOwned,galleryMissing,draft,supplied,linked,clicked,hovered,named,brokenPath,disabled,slot})
        (void)objectAt(scene,id);
    expect(scene.libraryMetadata==metadata.dump() && !prepareSceneOpening(scene).changed(),"protection is idempotent and keeps metadata intact");
}

void sceneOpeningRuntime(const std::filesystem::path& profile) {
    const auto runtime=profile/L"첫 로드 😶";
    std::filesystem::create_directory(runtime);
    const auto path=runtime/L"scene.bin";
    auto initial=adopted(create(emptyState(),L"세부 장면"));
    const auto registry=readRegistry(initial);
    objectAt(initial,registry.root).name=L"세부 장면";
    objectAt(initial,registry.backdrop).name=L"세부 장면 배경";
    const auto blank=append(initial,L"");
    const auto blankImage=append(initial,L"");
    const auto blankText=append(initial,L"");
    const auto visibleText=append(initial,L"");
    objectAt(initial,blankImage).basic.image.emplace();
    objectAt(initial,blankText).basic.text.emplace().content.clear();
    objectAt(initial,visibleText).basic.text.emplace().content=L"보이는 텍스트";
    initial.selectedId=blank;
    initial.responsiveLayout=ResponsiveLayout{};
    expect(SUCCEEDED(saveProbeState(path,initial)),"save isolated state with empty objects before startup");
    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true,{}, {},false);
    expect(host.waitScene([&](const ProbeState& saved) {
        return saved.generation==initial.generation+1 && saved.objects.size()==initial.objects.size()-3;
    },45000),"first load persists the removed blanks without waiting for an edit");
    auto saved=host.scene();
    expect(std::ranges::none_of(saved.objects,[&](const SavedObject& item) {
        return item.id==blank || item.id==blankImage || item.id==blankText;
    }) && saved.selectedId==UINT64_MAX && saved.nextObjectId==initial.nextObjectId,
        "empty layers, stale selection and allocator are handled on the normal path");
    expect(saved.objects.at(0).id==initial.objects.at(0).id &&
        findContent(registry,saved,L"세부 장면")==registry.contents.front(),"saved order and user-chosen scene name are preserved");
    expect(objectAt(saved,registry.root).name==rootDisplayName && objectAt(saved,registry.backdrop).name==backdropDisplayName &&
        objectAt(saved,visibleText).basic.text->content==L"보이는 텍스트","only names of the generated shell are replaced");
    expect(host.close(),"close the first isolated load normally");
    host.start(path,SW_HIDE,true,{}, {},false);
    expect(host.close(),"close the second isolated load normally");
    const auto reopened=loadProbeState(path);
    expect(reopened.found && SUCCEEDED(reopened.code) && reopened.state.generation==saved.generation &&
        reopened.state.objects.size()==saved.objects.size(),"the next load schedules no duplicate cleanup save");
}

void runtimeAndHistory(const std::filesystem::path& profile) {
    const auto runtime=profile/L"실행 상태 😶";
    std::filesystem::create_directory(runtime);
    const auto path=runtime/L"scene.bin";
    const auto initial=emptyState();
    expect(SUCCEEDED(saveProbeState(path,initial)),"save empty isolated runtime scene");
    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true,{}, {},false);
    // The hidden host skips requesting the binding model of an empty scene.
    auto bindings=std::make_shared<UserEditBindingPlan>();
    bindings->sceneId=initial.sceneId;
    bindings->token="detail-scene-empty-fixture";
    bindings->model={{"instances",json::array()},{"diagnostics",json::array()}};
    host.seedInteractiveBindings(std::move(bindings));
    host.checkDetailSceneRuntimeAndHistory();
    expect(host.close(),"close the isolated host after its save");
    const auto reopened=loadProbeState(path);
    expect(SUCCEEDED(reopened.code) && reopened.found &&
        findContent(readRegistry(reopened.state),reopened.state,L"첫 장면").has_value() &&
        !findContent(readRegistry(reopened.state),reopened.state,L"열린 장면 😶"),
        "restart retains approved settings mutations after closing the detail");
}

void automaticEntranceRuntime(const std::filesystem::path& profile) {
    const auto runtime=profile/L"자동 등장 실행 😶";
    std::filesystem::create_directory(runtime);
    auto state=adopted(create(emptyState(),L"자동 등장"));
    const auto detail=readRegistry(state).contents.front();
    const auto first=append(state,L"처음"), delayed=append(state,L"다음"), authored=append(state,L"수동");
    for (const auto id:{first,delayed,authored}) {
        auto& object=objectAt(state,id);
        object.transform.x=100+id*70.0;
        object.transform.y=100;
        object.basic.rectangle=RectangleComponent{48,48,0xffffcc,1};
        state.links.push_back({detail,id});
    }
    objectAt(state,authored).basic.animation.emplace().clips.emplace(AnimationTrigger::Show,AnimationClip{false});
    const auto path=runtime/L"scene.bin";
    expect(SUCCEEDED(prepareSceneCandidate(state)) && SUCCEEDED(saveProbeState(path,state)),"save the live automatic entrance fixture");
    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true,{}, {},false);
    host.checkAutomaticDetailEntrance(first,delayed,authored);
    expect(host.close(),"close the isolated automatic entrance host");
}

void spongeLegacyMoreLaunch(LibraryManager& library,ProbeState scene,const std::filesystem::path& profile) {
    auto info=json::parse(scene.libraryMetadata);
    auto& instance=info.at("instances").front();
    const auto instanceId=instance.at("id").get<std::string>();
    const auto& elements=instance.at("elements");
    const auto detail=stateUnsigned(elements.at("3"));
    const auto opener=stateUnsigned(elements.at("52"));
    expect(readRegistry(scene).isContent(detail),"the Sponge More target is this instance's registered stable content");
    const auto originalName=objectAt(scene,detail).name;
    auto oldAction=makeObjectAction({detail,ObjectActionMode::Enable});
    oldAction.confirmBeforeRun=true;
    objectAt(scene,opener).basic.clickAction=oldAction;
    const auto other=append(scene,L"Unrelated launch target",LaunchAction{L"https://example.invalid/"});
    const auto bindings=library.compileUserEditBindings(scene);
    const auto option=std::ranges::find_if(bindings->controls,[&](const auto& entry) {
        const auto& binding=entry.second;
        return binding.instanceId==instanceId && binding.objectId==opener && binding.field=="click.target" && binding.editable;
    });
    expect(option!=bindings->controls.end(),"compile the normal authorized launch control for the installed Sponge Item");
    const auto& binding=option->second;
    const json legacy={{"type","specialAction"},{"actionId","more.open"}};
    if (binding.packAuthoring) instance["controlOverrides"][binding.controlId]["defaultValue"]=legacy;
    else instance["userOverrides"][binding.controlId]=legacy;
    scene.libraryMetadata=info.dump();

    const auto path=profile/L"기존 더보기 실행 🧪.bin";
    expect(SUCCEEDED(saveProbeState(path,scene)),"save a legacy More action through normal ProbeState persistence");
    auto loaded=loadProbeState(path);
    expect(loaded.found && SUCCEEDED(loaded.code) && objectAt(loaded.state,opener).basic.clickAction==oldAction,
        "the reader preserves the original ObjectAction on disk until the verified edit");
    const auto snapshot=SceneSnapshot::fromState(loaded.state);
    const auto typed=launchValue(originalName);
    expect(userEditBindingValue(binding,*snapshot,bindings.get())==typed,
        "the editor projects the verified legacy action as the current detail scene name");
    const auto rejected=evaluateUserEditBinding(*bindings,*snapshot,instanceId,binding.controlId,legacy,true);
    expect(rejected.code==E_ACCESSDENIED && rejected.objects.empty(),"the native edit path rejects new special action submissions");
    auto otherOwner=*bindings;
    otherOwner.editModeOwners.insert_or_assign(detail,"different-instance");
    const auto wrongInstance=evaluateUserEditBinding(otherOwner,*snapshot,instanceId,binding.controlId,typed,true);
    expect(FAILED(wrongInstance.code) && wrongInstance.objects.empty(),"legacy projection cannot authorize another instance's subscene");

    const auto patch=evaluateUserEditBinding(*bindings,*snapshot,instanceId,binding.controlId,typed,true);
    expect(SUCCEEDED(patch.code) && patch.objects.size()==1 && patch.changesInstance && patch.objects.front().id==opener &&
        patch.objects.front().basic.clickAction->type==LaunchType::DetailScene &&
        patch.objects.front().basic.clickAction->path==originalName && patch.objects.front().basic.clickAction->confirmBeforeRun,
        "confirming the same visible target converts the actual stored object and preserves confirmation");
    const auto accepted=snapshot->patchObjectsAndOptions(patch.objects,patch.instanceId,patch.instance,snapshot->generation()+1);
    const std::wstring nextName=L"이름이 바뀐 더보기 🧪";
    auto renamed=adopted(rename(accepted->materialize(),detail,nextName));
    expect(SUCCEEDED(saveProbeState(path,renamed)),"save the native accepted rename and migrated field together");
    const auto reopened=loadProbeState(path);
    expect(reopened.found && SUCCEEDED(reopened.code),"cold-read the migrated launch configuration");
    auto restored=reopened.state;
    expect(findContent(readRegistry(restored),restored,nextName)==detail && objectAt(restored,opener).basic.clickAction->path==nextName &&
        objectAt(restored,opener).basic.clickAction->confirmBeforeRun &&
        objectAt(restored,other).basic.clickAction==LaunchAction{L"https://example.invalid/"},
        "the same registered content ID survives rename and reopen and the unrelated external action stays effective");
    const auto reopenedSnapshot=SceneSnapshot::fromState(restored);
    const auto* settings=reopenedSnapshot->instanceOptions(instanceId);
    expect(settings!=nullptr,"reopen the same verified instance options");
    const auto& launch=binding.packAuthoring?settings->at("controlOverrides").at(binding.controlId).at("defaultValue"):
        settings->at("userOverrides").at(binding.controlId);
    expect(launch==launchValue(nextName),"the persisted override uses the renamed standard detail scene value");
}

std::filesystem::path spongeFixtureSource() {
    return std::filesystem::absolute(profile_detail::path(__FILE__)).parent_path().parent_path()/
        L"content/assets/sponge-hud/revisions/r1.dev.40";
}

void spongeGridRuntime(const std::filesystem::path& profile,bool checkGrid) {
    const auto runtime=profile/L"스펀지 격자 😶";
    std::filesystem::create_directory(runtime);
    const auto source=spongeFixtureSource();
    LibraryManager library(runtime);
    const auto initial=emptyState();
    const auto imported=library.execute({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}},initial,{});
    expect(SUCCEEDED(imported.code),"import the authored Sponge source into the isolated profile");
    const auto asset=library.model().at("assets").at(0).at("id");
    const auto placed=library.execute({{"action","asset.add"},{"id",asset}},initial,{});
    expect(SUCCEEDED(placed.code) && placed.scene.has_value(),"place the authored Sponge in the isolated scene");
    const auto registry=readRegistry(*placed.scene);
    expect(registry.automaticEntrance.empty() && findContent(registry,*placed.scene,L"더보기"),
        "Sponge's authored More scene does not select automatic entrance");
    if (!checkGrid) return;
    spongeLegacyMoreLaunch(library,*placed.scene,runtime);
    const auto path=runtime/L"scene.bin";
    expect(SUCCEEDED(saveProbeState(path,*placed.scene)),"save the isolated installed Sponge scene");
    probe_test::NativeProbeHost host;
    host.start(path,SW_HIDE,true,{}, {},false);
    host.seedInteractiveBindings(library.compileUserEditBindings(*placed.scene));
    host.checkSpongeDetailSceneGridInput();
    std::wstring displayImage(32768,L'\0');
    const auto imageLength=GetEnvironmentVariableW(L"HUD_TEST_DISPLAY_IMAGE",displayImage.data(),static_cast<DWORD>(displayImage.size()));
    if (imageLength && imageLength<displayImage.size()) {
        displayImage.resize(imageLength);
        host.checkSubsceneSlotInputContinuity(false,displayImage);
    }
    const auto generation=host.acceptedScene().generation;
    host.flushInteractive();
    if (!host.waitScene([&](const ProbeState& saved) {
        return saved.generation==generation && host.interactiveStatus().at("durableGeneration")==generation;
    },45000)) {
        throw std::runtime_error("the isolated Sponge grid edit did not finish saving: "+host.interactiveStatus().dump());
    }
    expect(host.close(),"close the isolated Sponge after the grid regression");
}
}

int main(int argc,char** argv) {
    const bool automaticOnly=argc==2 && std::string_view(argv[1])=="--automatic-entrance";
    const bool spongeEffectsOnly=std::string_view(argc>1?argv[1]:"")=="--sponge-detail-open-effects";
    if (spongeEffectsOnly && argc!=4) {
        std::cerr<<"--sponge-detail-open-effects requires the Sponge preset and asset archives\n";
        return 1;
    }
    const bool presetExportOnly=argc==2 && std::string_view(argv[1])=="--preset-export-name";
    const bool presetMergeOnly=argc==2 && std::string_view(argv[1])=="--preset-detail-merge";
    const bool presetThumbnailOnly=argc==2 && std::string_view(argv[1])=="--preset-thumbnail";
    const bool presetSelectiveOnly=argc==2 && std::string_view(argv[1])=="--preset-selective-export";
    const bool portableShelfInput=argc==4 && std::string_view(argv[1])=="--portable-shelf-input";
    const bool spongePlacement=argc==4 && std::string_view(argv[1])=="--sponge-detail-placement";
    const bool mixedSponge=argc==5 && std::string_view(argv[1])=="--sponge-studio-coexistence";
    const bool spongeDetailOrigin=mixedSponge || spongePlacement || (argc==4 && std::string_view(argv[1])=="--sponge-detail-origin");
    const bool developmentHeadOnly=argc==2 && std::string_view(argv[1])=="--development-head-preservation";
    int status=0;
    const auto parent=hud::profile_detail::normalized(std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));
    const auto profile=parent/(L"WallpaperHUD 하위 장면 "+hud::profile_detail::path(hud::newStateIdentity()).wstring());
    try {
        hud::profile_detail::ordinaryPath(parent,profile);
        if (!std::filesystem::create_directory(hud::profile_detail::ioPath(profile))) {
            std::cerr<<"Could not create a fresh isolated detail scene profile\n";
            return 1;
        }
    } catch (const std::exception& error) {
        std::cerr<<"Could not create the isolated detail scene profile: "<<error.what()<<'\n';
        return 1;
    } catch (HRESULT error) {
        std::cerr<<"Invalid isolated detail scene profile: "<<std::hex<<error<<'\n';
        return 1;
    }
    try {
        if (spongeEffectsOnly) {
            spongePresetDetailOrigin(profile,std::filesystem::absolute(profile_detail::path(argv[2])),
                std::filesystem::absolute(profile_detail::path(argv[3])),false,{},true);
        } else if (spongeDetailOrigin) {
            spongePresetDetailOrigin(profile,std::filesystem::absolute(profile_detail::path(argv[2])),
                std::filesystem::absolute(profile_detail::path(argv[3])),spongePlacement,
                mixedSponge?std::filesystem::absolute(profile_detail::path(argv[4])):std::filesystem::path{});
        } else if (portableShelfInput) {
            verifyPortableShelfExport(profile,std::filesystem::absolute(profile_detail::path(argv[2])),
                std::filesystem::absolute(profile_detail::path(argv[3])),5);
        } else if (developmentHeadOnly) {
            developmentHeadPreservation(profile);
        } else if (presetMergeOnly) {
            mergePresetDetailScenes(profile);
        } else if (presetThumbnailOnly) {
            portablePresetThumbnail(profile);
        } else if (presetSelectiveOnly) {
            selectivePresetExport(profile);
            portableShelfFixture(profile);
            mixedObjectLibrary(profile);
        } else if (!presetExportOnly) {
            if (!automaticOnly) {
                canvasSwitchPress();
                allocation();
                sceneOpeningProtection();
                sceneOpeningRuntime(profile);
            }
            sourceScopedImport();
            persistence(profile);
            mergePresetDetailScenes(profile);
            portablePresetThumbnail(profile);
        }
        if (!spongeEffectsOnly && !developmentHeadOnly && !presetMergeOnly && !presetThumbnailOnly && !presetSelectiveOnly && !portableShelfInput && !spongeDetailOrigin)
            automaticEntrancePreset(profile,presetExportOnly);
        if (argc==1) {
            selectivePresetExport(profile);
            portableShelfFixture(profile);
            mixedObjectLibrary(profile);
            developmentHeadPreservation(profile);
        }
        if (!spongeEffectsOnly && !developmentHeadOnly && !presetExportOnly && !presetMergeOnly && !presetThumbnailOnly && !presetSelectiveOnly && !portableShelfInput && !spongeDetailOrigin) {
            runtimeAndHistory(profile);
            automaticEntranceRuntime(profile);
            spongeGridRuntime(profile,!automaticOnly);
        }
    } catch (const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        status=1;
    } catch (HRESULT error) {
        std::cerr<<"Unexpected HRESULT "<<std::hex<<error<<'\n';
        status=1;
    }
    // The WebView renderer may briefly hold isolated cache files after host shutdown.
    constexpr unsigned cleanupAttempts=100;
    for (unsigned attempt=0;attempt<cleanupAttempts;++attempt) {
        try {
            hud::profile_detail::removeOwned(parent,profile);
            return status;
        } catch (const std::filesystem::filesystem_error& error) {
            const auto code=error.code();
            if (attempt+1==cleanupAttempts || (code!=std::errc::permission_denied &&
                code.value()!=ERROR_SHARING_VIOLATION && code.value()!=ERROR_DIR_NOT_EMPTY)) {
                std::cerr<<"Could not remove the isolated detail scene profile: "<<error.what()<<'\n';
                return 1;
            }
            Sleep(100);
        } catch (HRESULT error) {
            std::cerr<<"Could not verify ownership of the isolated detail scene profile: "<<std::hex<<error<<'\n';
            return 1;
        }
    }
    return 1;
}
