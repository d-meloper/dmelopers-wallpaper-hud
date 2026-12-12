#include "content/content_contract.hpp"
#include "native/asset_edit_creation.hpp"
#include "native/domains/assets/asset_library.hpp"
#include "native/gallery_scene.hpp"
#include "native/image.hpp"
#include "native/domains/assets/library_service.hpp"
#include "native/package_zip.hpp"
#include "native/domains/assets/preset_package_format.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native_probe_host.hpp"
#include <objbase.h>
#include <array>
#include <fstream>
#include <iostream>
#include <stdexcept>

#if !defined(WALLPAPER_HUD_STUDIO) || !WALLPAPER_HUD_STUDIO
namespace hud {
std::optional<std::filesystem::path> linkedAssetImageSource(const std::filesystem::path&,const std::string&,
    ObjectId,const std::wstring&,DWORD,const std::filesystem::path&);
}
#endif

namespace {
using namespace hud;
using nlohmann::json;

void require(bool value,const char* message) {
    if (!value) throw std::runtime_error(message);
}
LibraryResult checked(LibraryResult result,const char* name) {
    if (FAILED(result.code)) {
        std::cerr<<name<<": "<<std::hex<<static_cast<unsigned long>(result.code)<<std::dec<<" "
            <<result.errorCode<<" "<<result.diagnostics.dump()<<"\n";
        throw std::runtime_error(name);
    }
    return result;
}
struct Fixture {
    std::filesystem::path parent=profile_detail::normalized(std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));
    std::filesystem::path root=parent/profile_detail::path("hud-edit-origin-"+profile_detail::token());
    Fixture() {
        profile_detail::ordinaryPath(parent,root);
        require(std::filesystem::create_directory(profile_detail::ioPath(root)),"create isolated Studio library");
    }
    ~Fixture() {
        // The hidden editor's WebView can release its cache handles after Studio exits.
        for (unsigned attempt=0;attempt<50;++attempt) {
            try { profile_detail::removeOwned(parent,root); return; }
            catch (const std::filesystem::filesystem_error& error) {
                if (error.code()!=std::errc::permission_denied && error.code().value()!=ERROR_SHARING_VIOLATION &&
                    error.code().value()!=ERROR_DIR_NOT_EMPTY) break;
                Sleep(100);
            }
            catch (...) { break; }
        }
        std::cerr<<"could not remove isolated Studio library\n";
        std::terminate();
    }
};

std::filesystem::path runningTestExecutable() {
    std::wstring buffer(32768,L'\0');
    const auto size=GetModuleFileNameW(nullptr,buffer.data(),static_cast<DWORD>(buffer.size()));
    require(size && size<buffer.size(),"find the edit-origin test executable");
    buffer.resize(size);
    return profile_detail::normalized(buffer);
}

void runInIsolatedProject(const std::filesystem::path& source,const std::filesystem::path& executable,
    std::wstring_view mode=L"--isolated-project") {
    Fixture fixture;
    const auto project=fixture.root/L"project";
    const auto copy=[&](const std::filesystem::path& from,const std::filesystem::path& to) {
        std::filesystem::create_directories(profile_detail::ioPath(to.parent_path()));
        std::filesystem::copy_file(profile_detail::ioPath(from),profile_detail::ioPath(to));
    };
    for (const auto* marker:{L"CMakeLists.txt",L"contracts/content/source.json"})
        copy(source/marker,project/marker);
    const auto images=source/L"@AssetResources/sponge-hud/default/images";
    copy(images/L"environment/ground/ground_sand_organic_wide.png",project/L"fixture-images/base.png");
    copy(images/L"ui/particle_bubble_round_clear_blue.png",project/L"fixture-images/gallery.png");
    copy(images/L"icons/a_dots.png",project/L"fixture-images/custom.png");
    for (const auto* asset:{L"sponge-hud",L"block-hud"}) {
        const auto revision=std::filesystem::path(L"content/assets")/asset/L"revisions/r1.dev.40";
        for (const auto* file:{L"manifest.json",L"scripts/edit-mode.ascrt"})
            copy(source/revision/file,project/revision/file);
    }

    // Studio locates the source root from the executable, independent of the
    // working directory and profile. Run the same test under the fixture root.
    const auto isolated=project/executable.filename();
    copy(executable,isolated);
    auto command=L"\""+isolated.wstring()+L"\" ";
    command+=mode;
    STARTUPINFOW startup{};
    startup.cb=sizeof(startup);
    startup.dwFlags=STARTF_USESTDHANDLES;
    startup.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput=GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError=GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    require(CreateProcessW(isolated.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,
        project.c_str(),&startup,&child)!=FALSE,"start the edit-origin test inside its source project");
    CloseHandle(child.hThread);
    const auto wait=WaitForSingleObject(child.hProcess,120000);
    DWORD code=1;
    const bool completed=wait==WAIT_OBJECT_0 && GetExitCodeProcess(child.hProcess,&code);
    if (wait!=WAIT_OBJECT_0) {
        TerminateProcess(child.hProcess,1);
        WaitForSingleObject(child.hProcess,5000);
    }
    CloseHandle(child.hProcess);
    require(completed && code==0,"the isolated edit-origin test must pass");
}

SavedObject fixtureObject(ObjectId id,bool exposed) {
    SavedObject object;
    object.id=id;
    object.name=L"Fixture "+std::to_wstring(id);
    object.transform.x=double(id)*105;
    object.transform.y=200;
    object.transform.loadOrder=static_cast<std::int64_t>(id)*1024;
    object.transform.position=ObjectPosition::Normal;
    object.transform.leftClickAllowed=object.transform.rightClickAllowed=object.transform.dragAllowed=true;
    object.basic.rectangle.emplace();
    if (exposed) object.basic.editExposure.emplace();
    return object;
}

ProbeState registerFixture(LibraryManager& library) {
    ProbeState scene;
    scene.sceneId=newStateIdentity();
    for (ObjectId id=1;id<=6;++id) scene.objects.push_back(fixtureObject(id,id!=1 && id!=6));
    scene.objects[0].basic.rectangle.reset();
    scene.objects[4].custom.slot.emplace();
    scene.objects[4].basic.inputGroup.emplace();
    scene.links={{1,2},{1,3},{1,4},{1,5},{1,6}};
    scene.nextObjectId=100;
    const json edit={{"version",1},{"anchors",json::array()},{"emptyMenu",json::array()},
        {"objectMenu",json::array({"copy","lock","edit-mode"})},{"slotItemPrefab","empty-slot-item"},
        {"prefabs",json::array({{{"id","empty-slot-item"},{"name",{{"en-US","Empty item"},{"ko-KR","Empty item"}}},
            {"components",{"edit-exposure","item"}}}})}};
    const auto scripts=json::array({{{"id","main"},{"order",0u},{"path","scripts/main.ascrt"},
        {"objectIds",{1u,2u,3u,4u,5u,6u}},{"userControls",json::array()},{"editMode",edit}}});
    auto result=checked(library.execute({{"action","asset.saveSelection"},{"name","Group and origin fixture"},
        {"assetScripts",scripts}},scene,{1}),"register synthetic asset through the native writer");
    require(result.scene.has_value(),"register the fixture's active asset instance");
    return std::move(*result.scene);
}

const SavedObject& object(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& value){return value.id==id;});
    if (found==scene.objects.end()) throw std::runtime_error("fixture object not present");
    return *found;
}
edit_mode::SceneScope editScope(const ProbeState& scene,const UserEditBindingPlan& plan) {
    return {scene.sceneId,plan.editModeOwners,plan.editWorkspaceMembers,plan.editWorkspaceMembers};
}
json instance(const ProbeState& scene) {
    return json::parse(scene.libraryMetadata).at("instances").front();
}

ProbeState fillVerifiedSlot(LibraryManager& library,const ProbeState& scene) {
    const auto bindings=library.compileUserEditBindings(scene);
    const auto scope=editScope(scene,*bindings);
    const auto prepared=asset_edit::prepareVerifiedSlotItem(scene,scope,*bindings,5,true);
    require(prepared && prepared->node.origin.source.prefabId=="empty-slot-item",
        "an exact installed blank Item is available for the exposed Slot");
    auto wrong=scope;
    wrong.owners.at(5)="another-instance";
    require(!asset_edit::prepareVerifiedSlotItem(scene,wrong,*bindings,5,true),"another owner cannot supply the Slot's Item");
    const std::array nodes{prepared->node};
    auto inserted=edit_mode::insertObjects(scene,scope,nodes,prepared->placement);
    require(SUCCEEDED(inserted.code) && inserted.candidate && inserted.selected &&
        inserted.affected==std::set<ObjectId>{5,*inserted.selected},"commit the blank Item and its parent together");
    const auto id=*inserted.selected;
    const auto& added=object(*inserted.candidate,id);
    const auto& sizeLink=object(*inserted.candidate,5).custom.slot->itemSizeLink;
    require(sizeLink && sizeLink->itemId==id && sizeLink->sizeEnabled && sizeLink->positionRatios,
        "new compatible Slot Items capture relative position with size linking on");
    require(added.custom.item && added.custom.item->name.empty() && !added.basic.image && !added.basic.clickAction,
        "verified Slot Item has an empty name, image and launch target");
    require(edit_mode::readSceneEdits(inserted.candidate->libraryMetadata).objects.at(id)==prepared->node.origin &&
        std::find(inserted.candidate->links.begin(),inserted.candidate->links.end(),ObjectLink{5,id})!=inserted.candidate->links.end(),
        "one accepted candidate holds the exact source and the Slot link");
    require(!asset_edit::prepareVerifiedSlotItem(*inserted.candidate,scope,*bindings,5,true),"an occupied Slot rejects repeat Add");
    return std::move(*inserted.candidate);
}

std::filesystem::path packPath(const Fixture& fixture,const std::string& id) {
    return fixture.root/preset_format::storageDirectory/profile_detail::path(id)/L"revisions/r1.dev.40.hudpreset";
}
std::string hashText(std::string_view bytes) {
    profile_detail::Digest hash;
    hash.add(bytes.data(),bytes.size());
    return hash.finish();
}
json readPack(const std::filesystem::path& path) {
    library_detail::ZipReader reader(profile_detail::ioPath(path));
    return json::parse(reader.read("manifest.json"));
}

void verifyPublicObjectGroupPreset(const std::filesystem::path& project) {
    Fixture fixture;
    LibraryManager library(fixture.root);
    ImageCache imageCache(fixture.root/L"images");
    const auto image=imageCache.load((project/L"fixture-images/base.png").wstring());
    require(bool(image),"load the public group fixture image");
    const auto assetImage="resources/"+profile_detail::utf8(std::filesystem::path(image->storagePath).filename().wstring());

    ProbeState scene;
    scene.sceneId=newStateIdentity();
    scene.objects.push_back(fixtureObject(1,true));
    scene.objects.front().basic.image=SavedImage{image->storagePath,60,40,{}};
    setObjectSizeFields(scene.objects.front().transform,scene.objects.front().basic,60,40,true,false);
    scene.nextObjectId=2;
    const auto prefab=[&](std::string id,json components) {
        json result{{"id",id},{"name",{{"en-US",id},{"ko-KR",id}}},{"components",std::move(components)}};
        if (id!="object-group") result["image"]={{"path",assetImage},{"width",60},{"height",40}};
        return result;
    };
    auto slot=prefab("bubble-slot",{"image","slot","edit-exposure"});
    slot["editAttachedItemThroughSlot"]=true;
    auto group=prefab("object-group",{"object-group","edit-exposure"});
    group["objectGroup"]={{"prefabs",{"image-object","general-object","bubble-slot"}},{"defaultPrefab","image-object"}};
    auto currentLaunch=prefab("general-object-current",{"image","item","edit-exposure"});
    currentLaunch["replacesPrefab"]="general-object";
    const json blankItem={{"id","empty-slot-item"},{"name",{{"en-US","Empty item"},{"ko-KR","Empty item"}}},
        {"components",{"item","edit-exposure"}}};
    const json edit={{"version",1},{"anchors",json::array()},{"emptyMenu",json::array()},{"objectMenu",json::array()},
        {"slotItemPrefab","empty-slot-item"},
        {"prefabs",json::array({prefab("image-object",{"image","edit-exposure"}),
            prefab("general-object",{"image","item","edit-exposure"}),std::move(currentLaunch),
            std::move(slot),std::move(group),blankItem})},
        {"prefabControls",{{"image-object",json::array({{{"component","image"},{"field","image.path"},
            {"group","object-editor/image"},{"id","image-replace"},{"kind","imageFile"},{"label","Image"},{"order",0}}})}}}};
    const auto scripts=json::array({
        {{"id","main"},{"order",0u},{"path","scripts/main.ascrt"},
            {"objectIds",{1u}},{"userControls",json::array()},{"editMode",edit}},
        {{"id","component"},{"order",1u},{"path","scripts/component.ascrt"},
            {"objectIds",json::array()},{"userControls",json::array()},{"componentControls",json::array({
                {{"id","image-offset"},{"component","image"},{"field","image.offsetX"},{"kind","number"},{"label","Image offset"}},
                {{"id","item-offset"},{"component","item"},{"field","image.offsetX"},{"kind","number"},{"label","Item offset"}}
            })}}});
    auto registered=checked(library.execute({{"action","asset.saveSelection"},{"name","Public object group fixture"},
        {"assetScripts",scripts}},scene,{1}),"register verified group and member definitions");
    require(registered.scene.has_value(),"fixture group asset was installed");
    scene=std::move(*registered.scene);
    const auto bindings=library.compileUserEditBindings(scene);
    const auto instanceId=instance(scene).at("id").get<std::string>();
    const auto& policy=*bindings->editModePolicies.at(instanceId);
    const auto groupRecipe=std::ranges::find(policy.declaration.prefabs,std::string("object-group"),&edit_mode::PrefabDefinition::id);
    const auto memberRecipe=std::ranges::find(policy.declaration.prefabs,std::string("image-object"),&edit_mode::PrefabDefinition::id);
    require(groupRecipe!=policy.declaration.prefabs.end() && memberRecipe!=policy.declaration.prefabs.end(),
        "verify the group's typed declaration");
    const auto* memberPath=policy.managedImagePath(*memberRecipe);
    require(memberPath!=nullptr,"verify the member's managed source image");
    edit_mode::PreparedNode node{edit_mode::instantiatePrefab(*groupRecipe,0,{},true),
        {instanceId,{policy.assetId,policy.revision,groupRecipe->id}}};
    node.groupMember=edit_mode::PreparedGroupMember{memberRecipe->id,
        edit_mode::instantiatePrefab(*memberRecipe,0,*memberPath,true),{}};
    const std::array nodes{std::move(node)};
    auto placed=edit_mode::insertObjects(scene,editScope(scene,*bindings),nodes,{instanceId,{}, {220,240}});
    require(SUCCEEDED(placed.code) && placed.candidate && placed.selected,"insert the verified group");
    auto candidate=std::move(*placed.candidate);
    (void)resizePublicObjectGroup(candidate,*placed.selected,2,2,8,12);
    std::ranges::find(candidate.objects,*placed.selected,&SavedObject::id)->transform.dragEnabled=false;
    require(SUCCEEDED(prepareSceneCandidate(candidate)),"prepare the resized group through the standard scene transaction");
    require(!object(candidate,*placed.selected).transform.dragEnabled,"normalization preserves the group drag lock");
    const auto before=*object(candidate,*placed.selected).custom.objectGroup;
    auto wider=candidate;
    const auto resize=resizePublicObjectGroup(wider,*placed.selected,3,2,before.spaceX,before.spaceY);
    reconcilePublicObjectGroupStructure(candidate,wider,*placed.selected,resize);
    edit_mode::scene_detail::prepareWithMembers(wider);
    ++wider.generation;
    const auto originalBindings=library.compileUserEditBindings(candidate);
    const auto originalSnapshot=SceneSnapshot::fromState(candidate);
    const auto widerSnapshot=SceneSnapshot::fromState(wider);
    const auto grown=projectPortableEditBindings(*originalBindings,*originalSnapshot,*widerSnapshot,wider);
    require(grown && grown->token==originalBindings->token &&
        sameUserEditBindingAuthority(*grown,*library.compileUserEditBindings(wider)),
        "the count edit publishes the same verified ownership and controls as a completed library snapshot");
    const auto undone=projectPortableEditBindings(*grown,*widerSnapshot,*originalSnapshot,candidate);
    require(undone && undone->token==originalBindings->token && sameUserEditBindingAuthority(*undone,*originalBindings),
        "Undo removes cropped cells immediately and keeps the public group editor ready");
    const auto redone=projectPortableEditBindings(*undone,*originalSnapshot,*widerSnapshot,wider);
    require(redone && sameUserEditBindingAuthority(*redone,*grown),"Redo immediately restores the same verified cells");
    auto differentLayout=wider;
    auto& differentGroup=*std::ranges::find(differentLayout.objects,*placed.selected,&SavedObject::id)->custom.objectGroup;
    differentGroup.spaceX+=1;
    const auto differentSnapshot=SceneSnapshot::fromState(differentLayout);
    require(!projectPortableEditBindings(*originalBindings,*originalSnapshot,*differentSnapshot,differentLayout),
        "count projection defers changes beyond the size and boundary member set to verified recompilation");
    auto linked=edit_mode::insertObjects(candidate,editScope(candidate,*originalBindings),nodes,{instanceId,{}, {520,240}});
    require(SUCCEEDED(linked.code) && linked.candidate && linked.selected,"insert a separate source-dependent group");
    auto linkedSmall=std::move(*linked.candidate);
    std::ranges::find(linkedSmall.objects,*linked.selected,&SavedObject::id)->custom.slotPresentation=
        SlotPresentationComponent{*placed.selected,false,1.0};
    edit_mode::scene_detail::prepareWithMembers(linkedSmall);
    auto linkedLarge=linkedSmall;
    const auto linkedResize=resizePublicObjectGroup(linkedLarge,*placed.selected,3,2,before.spaceX,before.spaceY);
    reconcilePublicObjectGroupStructure(linkedSmall,linkedLarge,*placed.selected,linkedResize);
    edit_mode::scene_detail::prepareWithMembers(linkedLarge);
    const auto linkedBindings=library.compileUserEditBindings(linkedSmall);
    require(!projectPortableEditBindings(*linkedBindings,*SceneSnapshot::fromState(linkedSmall),
        *SceneSnapshot::fromState(linkedLarge),linkedLarge),"a group with a source-dependent presentation recompiles authority");

    const auto convert=[&](const ProbeState& previous,const UserEditBindingPlan& bindings,
        ObjectId id,const std::string& type,bool groupTarget=false) {
        const auto& owner=bindings.editModeOwners.at(id);
        const auto& policy=*bindings.editModePolicies.at(owner);
        const auto recipe=std::ranges::find(policy.declaration.prefabs,type,&edit_mode::PrefabDefinition::id);
        require(recipe!=policy.declaration.prefabs.end(),"find the conversion fixture recipe");
        std::optional<std::string> wrapMember;
        std::optional<edit_mode::PrefabConversionContent> memberContent;
        if (recipe->objectGroup) {
            const auto& origin=bindings.editModeSources.at(id);
            const auto member=std::ranges::find(policy.declaration.prefabs,
                policy.prefabPresentationFor(origin.source.prefabId),&edit_mode::PrefabDefinition::id);
            require(member!=policy.declaration.prefabs.end(),"find the current type for the new group");
            wrapMember=member->id;
            memberContent=edit_mode::preparePrefabConversionContent(policy,*member,true);
        }
        auto next=edit_mode::convertScenePrefab(previous,editScope(previous,bindings),id,
            {owner,{policy.assetId,policy.revision,type}},edit_mode::preparePrefabConversionContent(policy,*recipe,true),
            std::move(wrapMember),std::move(memberContent),groupTarget);
        require(SUCCEEDED(next.code) && next.candidate,"convert the fixture through the accepted scene candidate");
        ++next.candidate->generation;
        return std::move(*next.candidate);
    };
    const auto projectBindings=[&](const UserEditBindingPlan& plan,const ProbeState& previous,const ProbeState& next) {
        return projectPortableEditBindings(plan,*SceneSnapshot::fromState(previous),*SceneSnapshot::fromState(next),next);
    };
    const auto verifyRoundTrip=[&](const UserEditBindingPlan& plan,const ProbeState& previous,const ProbeState& next,
        const char* message="conversion immediately publishes the same authority as full recompilation") {
        const auto expected=library.compileUserEditBindings(next);
        const auto local=projectBindings(plan,previous,next);
        require(local && local->token==plan.token && sameUserEditBindingAuthority(*local,*expected),message);
        const auto reverse=projectBindings(*local,next,previous);
        require(reverse && reverse->token==plan.token && sameUserEditBindingAuthority(*reverse,plan),
            "Undo keeps the token and restores the original authority");
        const auto replay=projectBindings(*reverse,previous,next);
        require(replay && replay->token==plan.token && sameUserEditBindingAuthority(*replay,*expected),
            "Redo keeps the token and restores the converted authority");
        return local;
    };

    const auto groupLaunch=convert(candidate,*originalBindings,*placed.selected,"general-object",true);
    const auto& launchedGrid=*object(groupLaunch,*placed.selected).custom.objectGroup;
    require(launchedGrid.templateId==before.templateId && launchedGrid.cells==before.cells,
        "the group target proof uses retained runtime template and cell identities");
    verifyRoundTrip(*originalBindings,candidate,groupLaunch);
    const auto linkedLaunch=convert(linkedSmall,*linkedBindings,*placed.selected,"general-object",true);
    require(!projectBindings(*linkedBindings,linkedSmall,linkedLaunch),
        "a group target conversion retains full binding verification when a presentation depends on it");

    const std::array plainNodes{edit_mode::PreparedNode{
        edit_mode::instantiatePrefab(*memberRecipe,0,*memberPath,true),
        {instanceId,{policy.assetId,policy.revision,memberRecipe->id}}}};
    const auto placedPlain=edit_mode::insertObjects(scene,editScope(scene,*bindings),plainNodes,{instanceId,{}, {400,200}});
    require(placedPlain.candidate && placedPlain.selected,"create a verified standalone Image fixture");
    const auto& plain=*placedPlain.candidate;
    const auto root=*placedPlain.selected;
    const auto plainBindings=library.compileUserEditBindings(plain);
    const auto publicImageControl=std::pair{instanceId,"public-"+std::to_string(root)+"-image-replace"};
    require(plainBindings->editorBindings.contains(publicImageControl),"the source prefab has a verified editor row");
    const auto launch=convert(plain,*plainBindings,root,"general-object-current");
    const auto launchBindings=verifyRoundTrip(*plainBindings,plain,launch);
    require(launchBindings->editModeSources.at(root).source.prefabId=="general-object-current" &&
        !launchBindings->editorBindings.contains(publicImageControl),
        "rebind an alias to its exact current source and remove the previous recipe's editor row");
    const auto occupied=convert(launch,*launchBindings,root,"bubble-slot");
    const auto itemLink=std::ranges::find(occupied.links,root,&ObjectLink::parent);
    require(itemLink!=occupied.links.end() && object(occupied,itemLink->child).custom.item,
        "the standalone Slot fixture contains the transferred launch Item");
    const auto slotBindings=verifyRoundTrip(*launchBindings,launch,occupied);
    verifyRoundTrip(*slotBindings,occupied,convert(occupied,*slotBindings,root,"image-object"));

    auto stableBefore=plain,stableAfter=launch;
    for (auto* state:{&stableBefore,&stableAfter}) {
        auto metadata=json::parse(state->libraryMetadata);
        metadata.at("instances").front().at("elements")["9999"]=root;
        state->libraryMetadata=metadata.dump();
    }
    require(!projectBindings(*plainBindings,stableBefore,stableAfter),"a declared stable target keeps full binding verification");
    auto foreign=launch;
    auto foreignEdits=edit_mode::readSceneEdits(foreign.libraryMetadata);
    foreignEdits.objects.at(root).instanceId="foreign-instance";
    edit_mode::writeSceneEdits(foreign,foreignEdits);
    require(!projectBindings(*plainBindings,plain,foreign),"a changed source owner keeps full binding verification");
    auto foreignTopology=launch;
    foreignTopology.links.push_back({root,scene.objects.front().id});
    require(!projectBindings(*plainBindings,plain,foreignTopology),"a new unrelated link keeps full binding verification");
    for (bool editable:{false,true}) {
        auto protectedPlan=*plainBindings;
        auto& table=editable?protectedPlan.controls:protectedPlan.editorBindings;
        UserEditBinding control;
        control.objectId=root;
        control.instanceId=instanceId;
        control.controlId="instance-level-control";
        control.declaration=json::object();
        table.emplace(std::pair{instanceId,control.controlId},std::move(control));
        require(!projectBindings(protectedPlan,plain,launch),"a non-generated control keeps full binding verification");
    }

    const auto verifyWrap=[&](const ProbeState& slotScene,const UserEditBindingPlan& slotPlan,ObjectId id) {
        const auto wrapped=convert(slotScene,slotPlan,id,"object-group");
        const auto wrappedBindings=verifyRoundTrip(slotPlan,slotScene,wrapped,
            "a standalone slot immediately exposes its new group type and allowances");
        require(wrappedBindings->editorPrefabFor(id) && wrappedBindings->editorPrefabFor(id)->id=="object-group",
            "the conversion menu reads the newly accepted group type immediately");
        const auto templateId=object(wrapped,id).custom.objectGroup->templateId;
        const auto hiddenItem=std::ranges::find(wrapped.links,templateId,&ObjectLink::parent);
        require(hiddenItem!=wrapped.links.end(),"the group template has a slot item to retain");
        const auto unwrapped=convert(wrapped,*wrappedBindings,id,"bubble-slot");
        require(std::ranges::find(unwrapped.links,ObjectLink{id,hiddenItem->child})!=unwrapped.links.end(),
            "the ordinary slot reuses the old template item");
        const auto unwrappedBindings=verifyRoundTrip(*wrappedBindings,wrapped,unwrapped);
        require(unwrappedBindings->editorPrefabFor(id) && unwrappedBindings->editorPrefabFor(id)->id=="bubble-slot",
            "the conversion menu reads the newly accepted slot type immediately");
    };
    verifyWrap(occupied,*slotBindings,root);

    checked(library.execute({{"action","preset.save"},{"name","Public object group round trip"}},candidate,{}),
        "save the public group and independent member placements");
    const auto id=library.model().at("presets").back().at("id").get<std::string>();
    const auto pack=readPack(packPath(fixture,id));
    const auto caps=content::parseContract(pack.at("contentContract")).requirements.requiredCapabilities;
    require(std::ranges::find(caps,content::publicObjectGroupPrefabCapability)!=caps.end(),
        "the public group writes its required capability");
    const auto plan=checked(library.execute({{"action","preset.planApply"},{"id",id}},scene,{}),
        "plan the verified public group preset");
    const auto& summary=plan.diagnostics.at(0);
    require(summary.at("skippedPlacements")==0 && summary.at("applicablePlacements")==7,
        "resolve the group, hidden target, all four cells, and the authored object");
    auto reopened=checked(library.execute({{"action","preset.apply"},{"id",id},{"planToken",summary.at("planToken")}},scene,{}),
        "apply the verified public group preset");
    require(reopened.scene.has_value(),"the group preset returned its completed candidate");
    const auto restored=std::ranges::find_if(reopened.scene->objects,[](const auto& value) {
        return value.custom.objectGroup && value.custom.objectGroup->publicPrefab;
    });
    require(restored!=reopened.scene->objects.end(),"the restored group has its public prefab state");
    const auto& after=*restored->custom.objectGroup;
    require(after.countX==2 && after.countY==2 && after.spaceX==8 && after.spaceY==12 && !restored->transform.dragEnabled &&
        after.publicPrefab==before.publicPrefab && !object(*reopened.scene,after.templateId).transform.active &&
        std::ranges::none_of(after.cells,[&](const auto& cell){return cell.second==after.templateId;}),
        "round trip restores grid settings, drag lock, reset baselines, and a separate hidden template");

    const auto opened=checked(library.execute({{"action","asset.openForEditing"},{"id",policy.assetId},
        {"decision","discard"}},scene,{}),"open the group fixture for Studio asset authoring");
    require(opened.scene.has_value(),"open the source asset scene");
    const auto authoringBindings=library.compileUserEditBindings(*opened.scene);
    const auto authoringOwner=instance(*opened.scene).at("id").get<std::string>();
    const auto authoring=asset_edit::studioCreationScope(*opened.scene,{});
    require(authoring && authoringBindings->editorAuthoringInstance==authoringOwner,
        "retain the verified public group owner in the asset workspace");
    edit_mode::Placement authoringPlacement{authoringOwner,{}, {220,240}};
    authoringPlacement.creationScript=authoring->scriptId;
    auto authoringNodes=nodes;
    authoringNodes.front().origin.instanceId=authoringOwner;
    auto authoredGroup=edit_mode::insertObjects(*opened.scene,editScope(*opened.scene,*authoringBindings),authoringNodes,authoringPlacement);
    require(SUCCEEDED(authoredGroup.code) && authoredGroup.candidate && authoredGroup.selected,
        "insert a group through the Studio authoring placement path");
    const auto& authored=*authoredGroup.candidate;
    const auto authoredBindings=library.compileUserEditBindings(authored);
    const auto authoredRoot=*authoredGroup.selected;
    const auto authoredTemplate=object(authored,authoredRoot).custom.objectGroup->templateId;
    const auto authoredElements=instance(authored).at("elements");
    require(std::ranges::any_of(authoredElements,[&](const auto& mapped){return stateUnsigned(mapped)==authoredTemplate;}),
        "Studio assigns the retained group template a stable asset mapping");
    const auto authoredLaunch=convert(authored,*authoredBindings,authoredRoot,"general-object",true);
    const auto authoredLaunchBindings=verifyRoundTrip(*authoredBindings,authored,authoredLaunch,
        "a stable mapped Studio group publishes the new target type without a library snapshot");
    const auto authoredSlot=convert(authoredLaunch,*authoredLaunchBindings,authoredRoot,"bubble-slot",true);
    require(instance(authoredSlot).at("elements").size()>authoredElements.size(),
        "converting to a slot introduces stable mappings for the attached items");
    const auto authoredSlotBindings=verifyRoundTrip(*authoredLaunchBindings,authoredLaunch,authoredSlot);
    verifyRoundTrip(*authoredSlotBindings,authoredSlot,convert(authoredSlot,*authoredSlotBindings,authoredRoot,"image-object",true));

    auto controlled=authored;
    auto workspace=asset_script::readWorkspace(controlled);
    workspace.at("scripts").front()["userControls"].push_back({
        {"id","explicit-target-offset"},{"target",{{"objectId",authoredTemplate}}},
        {"field","image.offsetX"},{"kind","number"},{"label","Explicit target offset"}});
    asset_script::writeWorkspace(controlled,workspace);
    const auto controlledBindings=library.compileUserEditBindings(controlled);
    const auto controlledLaunch=convert(controlled,*controlledBindings,authoredRoot,"general-object",true);
    const auto controlledLaunchBindings=verifyRoundTrip(*controlledBindings,controlled,controlledLaunch);
    require(controlledLaunchBindings->editorBindings.contains({authoringOwner,"explicit-target-offset"}),
        "the editor immediately keeps the explicit option supported by the new type");

    auto authoringImage=plainNodes;
    authoringImage.front().origin.instanceId=authoringOwner;
    const auto authoredPlain=edit_mode::insertObjects(*opened.scene,editScope(*opened.scene,*authoringBindings),
        authoringImage,authoringPlacement);
    require(authoredPlain.candidate && authoredPlain.selected,"create a Studio-authored standalone Image");
    const auto authoredId=*authoredPlain.selected;
    const auto authoredPlainBindings=library.compileUserEditBindings(*authoredPlain.candidate);
    const auto mappedLaunch=convert(*authoredPlain.candidate,*authoredPlainBindings,authoredId,"general-object-current");
    const auto mappedLaunchBindings=verifyRoundTrip(*authoredPlainBindings,*authoredPlain.candidate,mappedLaunch,
        "a Studio stable mapped standalone Image exposes its new Launch type immediately");
    const auto mappedSlot=convert(mappedLaunch,*mappedLaunchBindings,authoredId,"bubble-slot");
    const auto mappedSlotBindings=verifyRoundTrip(*mappedLaunchBindings,mappedLaunch,mappedSlot);
    verifyWrap(mappedSlot,*mappedSlotBindings,authoredId);

    // The live editor only admits edits for a declared, nonempty prefab layout.
    const json section={{"id","transform"},{"title",{{"ko-KR","변환"},{"en-US","Transform"}}},
        {"items",json::array({{{"field","object.rotation"}}})}};
    const json editor={{"editor",json::array({section})}};
    const json layouts={{"format","WallpaperHUD.ObjectEditorLayouts"},{"version",1},
        {"prefabs",{{"image-object",editor},{"general-object",editor},{"bubble-slot",editor}}}};
    const auto layoutFile=fixture.root/L"object-editor-layouts.json";
    {
        std::ofstream output(profile_detail::ioPath(layoutFile),std::ios::binary);
        output.exceptions(std::ios::failbit|std::ios::badbit);
        output<<layouts.dump();
        output.close();
    }
    const auto& liveFixture=*authoredPlain.candidate;
    const auto withLayouts=checked(library.execute({{"action","asset.editorLayouts.apply"},{"assetId",policy.assetId},
        {"sceneId",liveFixture.sceneId},{"expectedGeneration",stateWireUnsigned(liveFixture.generation)},
        {"path",profile_detail::utf8(layoutFile.wstring())}},liveFixture,{}),"apply verified editor layouts to the test asset");
    require(withLayouts.scene.has_value(),"the editor layout command returns the authoring scene");
    const auto withLayoutBindings=library.compileUserEditBindings(*withLayouts.scene);
    require(withLayoutBindings->editorLayoutFor(*SceneSnapshot::fromState(*withLayouts.scene),authoredId),
        "the live conversion source has an editable layout");
    const auto liveState=fixture.root/L"scene.bin";
    require(SUCCEEDED(saveProbeState(liveState,*withLayouts.scene)),"write an isolated source scene for the native editor");
    probe_test::NativeProbeHost host;
    host.start(liveState,SW_HIDE,true,{},{},false);
    host.checkPrefabConversionPublication(authoredId);
    require(host.close(),"close the isolated native editor fixture");
}

void verifyPrivateGalleryPublication(const std::filesystem::path& project) {
    Fixture fixture;
    LibraryManager library(fixture.root);
    ImageCache imageCache(fixture.root/L"images");
    const auto load=[&](const wchar_t* name) {
        const auto image=imageCache.load((project/L"fixture-images"/name).wstring());
        require(bool(image),"load an isolated gallery fixture image");
        return image->storagePath;
    };
    const auto baseImage=load(L"base.png"),galleryImage=load(L"gallery.png"),customImage=load(L"custom.png");
    ProbeState original;
    original.sceneId=newStateIdentity();
    original.nextObjectId=5;
    for (ObjectId id:{1,2,3}) {
        auto added=fixtureObject(id,true);
        added.basic.image=SavedImage{baseImage,100,50,{}};
        setObjectSizeFields(added.transform,added.basic,100,50,true,false);
        original.objects.push_back(std::move(added));
    }
    original.objects.push_back(fixtureObject(4,false));
    original.links.push_back({1,3});
    const auto registered=checked(library.execute({{"action","asset.saveSelection"},{"name","Gallery publishing fixture"}},
        original,{1,2,3,4}),"register an asset with a gallery anchor, peer root and child");
    require(registered.scene.has_value(),"fixture asset was installed");
    const auto assetId=instance(*registered.scene).at("assetId").get<std::string>();
    const auto withPrivateImages=[&](const ProbeState& base) {
        auto effective=base;
        auto meta=gallery_scene::metadata(base);
        for (auto& placed:effective.objects) {
            if (!placed.basic.image) continue;
            const bool first=placed.id==effective.objects.front().id;
            const auto& replacement=first?galleryImage:customImage;
            placed.basic.image->path=replacement;
            setObjectSizeFields(placed.transform,placed.basic,144,35,true,false);
            placed.transform.x+=11;
            placed.transform.y-=7;
            gallery_scene::record(meta,{placed},{placed.id},{{"galleryAssetId",assetId},
                {"galleryKey",assetId+(first?":images/gallery.png":":custom/private-test")}},
                [&](ObjectId id){return &object(base,id);});
        }
        effective.libraryMetadata=meta.dump();
        return effective;
    };
    const auto savePreset=[&](const ProbeState& scene,const char* name) {
        checked(library.execute({{"action","preset.save"},{"name",name}},scene,{}),"save fixture preset");
        const auto model=library.model();
        const auto& presets=model.at("presets");
        const auto item=std::ranges::find_if(presets,[&](const json& value){return value.at("name")==name;});
        require(item!=presets.end(),"fixture preset is available for export");
        const auto id=item->at("id").get<std::string>();
        return std::pair(id,readPack(packPath(fixture,id)));
    };
    const auto [cleanId,cleanPack]=savePreset(*registered.scene,"Gallery baseline");
    const auto [localId,localPack]=savePreset(withPrivateImages(*registered.scene),"Gallery private state");
    require(!cleanPack.at("placements").empty() && cleanPack.at("placements")==localPack.at("placements"),
        "preset save excludes both gallery selections and their automatic dimensions and offsets");
    const auto exportedBundle=fixture.root/L"exported-preset";
    const auto bundle=checked(library.execute({{"action","preset.exportBundle"},{"id",localId},
        {"path",profile_detail::utf8(exportedBundle.wstring())}},*registered.scene,{}),"export fixture preset bundle");
    const auto presetFile=bundle.diagnostics.front().at("preset").at("file").get<std::string>();
    require(readPack(exportedBundle/profile_detail::path(presetFile))==localPack,"export the same clean preset manifest");

    const auto opened=checked(library.execute({{"action","asset.openForEditing"},{"id",assetId},{"decision","discard"}},
        *registered.scene,{}),"open the registered gallery asset for editing");
    require(opened.scene.has_value(),"loaded the publishing workspace");
    auto privateScene=withPrivateImages(*opened.scene);
    privateScene.objects.back().name=L"Explicit authoring edit";
    const auto stateFile=fixture.root/L"probe-state.bin";
    require(SUCCEEDED(saveProbeState(stateFile,privateScene)),"save the isolated personal scene");
    auto restored=loadProbeState(stateFile);
    require(SUCCEEDED(restored.code) && restored.found && gallery_scene::hasLayer(restored.state) &&
        restored.state.objects.front().transform.width==144,"personal image and geometry survive a profile reload");
    const auto saved=checked(library.execute({{"action","studio.saveCurrent"}},restored.state,{}),"save the authored asset");
    require(saved.scene.has_value() && gallery_scene::hasLayer(*saved.scene) &&
        saved.scene->objects.front().basic.image->path==galleryImage && saved.scene->objects.front().transform.width==144,
        "asset save keeps the selected image and resized bounds in the personal session");
    const auto assetPath=fixture.root/L"exported-asset.hudasset";
    checked(library.execute({{"action","asset.exportLocal"},{"id",assetId},
        {"path",profile_detail::utf8(assetPath.wstring())}},*saved.scene,{}),"export the newly saved authored asset");
    library_detail::ZipReader archive(profile_detail::ioPath(assetPath));
    const auto manifest=json::parse(archive.read("manifest.json"));
    require(manifest.at("resources").size()==1 &&
        archive.contains("resources/"+profile_detail::utf8(std::filesystem::path(baseImage).filename().wstring())),
        "asset export includes only the lower authored image resource");
    const auto exportedScene=fixture.root/L"exported-scene.bin";
    profile_detail::write(exportedScene,archive.read("scene.bin"));
    const auto packed=loadProbeState(exportedScene);
    require(SUCCEEDED(packed.code) && packed.found && !gallery_scene::hasLayer(packed.state) &&
        packed.state.objects.back().name==L"Explicit authoring edit" &&
        packed.state.objects.front().transform.width==100 && packed.state.objects.front().transform.height==50,
        "export authored changes using the lower dimensions and no private gallery data");

    auto alternateAuthoring=gallery_scene::authoring(*saved.scene);
    auto& resized=alternateAuthoring.objects.front();
    setObjectSizeFields(resized.transform,resized.basic,200,100,true,false);
    for (auto& placed:alternateAuthoring.objects) if (placed.name==L"Fixture 2" || placed.name==L"Fixture 3") {
        placed.transform.x+=50;
        placed.transform.y+=40;
    }
    const auto alternate=checked(library.execute({{"action","asset.saveLayout"},{"id",assetId},
        {"name","Updated authored geometry"}},alternateAuthoring,{resized.id}),"save an alternate authored layout");
    require(alternate.scene.has_value(),"saved the alternative authored layout");
    const auto layoutId=instance(*alternate.scene).at("layoutId").get<std::string>();
    const auto reopened=checked(library.execute({{"action","preset.openForEditing"},{"id",cleanId},{"decision","discard"}},
        *alternate.scene,{}),"open the baseline preset to update its instance");
    require(reopened.scene.has_value(),"opened the baseline preset");
    const auto idForName=[](const ProbeState& state,std::wstring_view name) {
        const auto found=std::ranges::find_if(state.objects,[&](const SavedObject& item){return item.name==name;});
        require(found!=state.objects.end(),"find a named gallery fixture");
        return found->id;
    };
    const auto target=reopened.scene->objects.front().id;
    const auto secondRoot=idForName(*reopened.scene,L"Fixture 2");
    const auto child=idForName(*reopened.scene,L"Fixture 3");
    require(std::ranges::any_of(reopened.scene->links,[&](const ObjectLink& link){return link.parent==target && link.child==child;}),
        "the gallery child retains its parent in the restored preset");
    const json update={{"action","asset.update"},{"id",assetId},{"instanceId",instance(*reopened.scene).at("id")},
        {"revision",40},{"layoutId",layoutId},{"mode","preserve"}};
    const auto cleanUpdate=checked(library.execute(update,*reopened.scene,{target}),"update the authored baseline size");
    require(cleanUpdate.scene.has_value() && object(*cleanUpdate.scene,target).transform.width==200 &&
        object(*cleanUpdate.scene,target).transform.height==100,"the clean instance resolves the alternate authored size");
    const auto privateBeforeUpdate=withPrivateImages(*reopened.scene);
    const auto galleryUpdate=checked(library.execute(update,privateBeforeUpdate,{target}),"update an instance with a personal gallery resize");
    require(galleryUpdate.scene.has_value() && SUCCEEDED(saveProbeState(stateFile,*galleryUpdate.scene)),
        "save the updated private scene");
    const auto cold=loadProbeState(stateFile);
    require(SUCCEEDED(cold.code) && cold.found,"reopen the updated private scene");
    const auto& visible=object(cold.state,target);
    const auto& privateBefore=object(privateBeforeUpdate,target);
    require(visible.basic.image->path==galleryImage && visible.transform.width==144 && visible.transform.height==35 &&
        visible.transform.x==privateBefore.transform.x && visible.transform.y==privateBefore.transform.y,
        "updating an instance preserves the privately applied image, size and pivot");
    const auto projected=gallery_scene::authoring(cold.state);
    const auto& authored=object(projected,target).transform;
    const auto& clean=object(*cleanUpdate.scene,target).transform;
    require(authored.width==200 && authored.height==100 && authored.x==clean.x && authored.y==clean.y,
        "the authoring projection restores the latest baseline size and position after an asset update");
    for (const auto id:{secondRoot,child}) {
        const auto& before=object(*reopened.scene,id).transform;
        const auto& next=object(*cleanUpdate.scene,id).transform;
        const auto& projectedPose=object(projected,id).transform;
        const auto& visiblePose=object(cold.state,id).transform;
        require(next.x==before.x+50 && next.y==before.y+40 &&
            projectedPose.x==next.x && projectedPose.y==next.y &&
            visiblePose.x==next.x+11 && visiblePose.y==next.y-7,
            "the peer root and child follow authored moves with their private gallery offsets");
    }

    auto independent=privateBeforeUpdate;
    auto& independentlyResized=independent.objects.front();
    setObjectSizeFields(independentlyResized.transform,independentlyResized.basic,170,35,true,false);
    const auto manuallyMoved=std::ranges::find(independent.objects,secondRoot,&SavedObject::id);
    require(manuallyMoved!=independent.objects.end(),"find the independently positioned fixture");
    manuallyMoved->transform.x+=17;
    manuallyMoved->transform.y-=9;
    manuallyMoved->transform.rotation+=25;
    const auto independentUpdate=checked(library.execute(update,independent,{target}),
        "update an instance with independent size, position and rotation edits");
    require(independentUpdate.scene.has_value(),"updated the independently resized scene");
    const auto independentProjection=gallery_scene::authoring(*independentUpdate.scene);
    require(object(independentProjection,target).transform.width==170 && object(independentProjection,target).transform.height==35,
        "a stale private size record cannot replace an independent size edit");
    const auto& kept=object(*independentUpdate.scene,secondRoot).transform;
    require(kept.x==manuallyMoved->transform.x && kept.y==manuallyMoved->transform.y &&
        kept.rotation==manuallyMoved->transform.rotation,
        "an authored move preserves independent user position and rotation while the gallery offset is active");
}

enum class ImageRefreshCase { ExistingGallery, FirstGallery, SaveExternalEdit };

void verifyRefreshedImageSave(const std::filesystem::path& project,ImageRefreshCase testCase) {
    Fixture fixture;
    LibraryManager library(fixture.root);
    ImageCache cache(fixture.root/L"images");
    const auto base=cache.load((project/L"fixture-images/base.png").wstring());
    require(base && !base->storagePath.empty(),"prepare the exact fallback image");
    ProbeState scene;
    scene.sceneId=newStateIdentity();
    scene.nextObjectId=3;
    scene.objects={fixtureObject(1,false),fixtureObject(2,false)};
    scene.objects.front().basic.image=SavedImage{base->storagePath,100,50,{}};
    setObjectSizeFields(scene.objects.front().transform,scene.objects.front().basic,100,50,true,false);
    auto installed=checked(library.execute({{"action","asset.saveSelection"},{"name","Refreshed image save fixture"}},
        scene,{1,2}),"install the unpublished image fixture");
    require(installed.scene.has_value(),"install the fixture scene");
    const auto asset=instance(*installed.scene).at("assetId").get<std::string>();
    auto opened=checked(library.execute({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}},
        *installed.scene,{}),"open the fixture asset");
    require(opened.scene.has_value(),"open the native fixture workspace");
    scene=std::move(*opened.scene);
    scene.objects.back().name=L"Publish a raw source";
    auto firstSave=checked(library.execute({{"action","studio.saveCurrent"}},scene,{}),"publish the fixture source");
    require(firstSave.scene.has_value(),"publish a source and its typed resource binding");
    scene=std::move(*firstSave.scene);

    const auto slug=profile_detail::path(asset);
    const auto sourceFolder=project/L"@AssetResources"/slug/L"default";
    const auto loadJson=[](const std::filesystem::path& path) {
        std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
        return json::parse(input);
    };
    const auto index=loadJson(sourceFolder/L"resources.json");
    require(index.at("resources").size()==1,"observe the single authoritative image source");
    const auto& source=index.at("resources").front();
    const auto relative=source.at("source").get<std::string>();
    const auto raw=profile_detail::normalized(sourceFolder/profile_detail::path(relative));
    const auto binding=source.at("bindings").front();
    const auto stable=binding.at("objectId").get<ObjectId>();
    const auto runtime=stateUnsigned(instance(scene).at("elements").at(std::to_string(stable)));
    const auto fallback=profile_detail::utf8(std::filesystem::path(object(scene,runtime).basic.image->path).filename().wstring());
    const auto folder=[](const char* id) {return json{{"id",id},{"ko",id},{"en",id}};};
    const auto gallery=json{{"version",1},{"folders",json::array({folder("favorites"),folder("images"),folder("custom")})},
        {"images",json::array({{{"id","fixture-current-image"},{"folderId","images"},{"name","Fixture image"},{"source",relative}}})}};
    profile_detail::write(sourceFolder/L"gallery.json",gallery.dump());
    const auto refresh=[&](const ProbeState& current) {
        return checked(library.execute({{"action","asset.refreshResources"},
            {"projectRoot",profile_detail::utf8(project.wstring())},{"assetId",asset},
            {"sceneId",current.sceneId},{"expectedGeneration",stateWireUnsigned(current.generation)}},
            current,{}),"refresh the exact linked source");
    };
    const auto sourceRevision=project/L"content/assets"/slug/L"revisions/r1.dev.40";
    require(!loadJson(sourceRevision/L"manifest.json").contains("imageGallery"),
        "the fixture starts without an installed gallery");
    if (testCase==ImageRefreshCase::ExistingGallery) {
        auto withGallery=refresh(scene);
        if (withGallery.scene) scene=std::move(*withGallery.scene);
    }
    const auto replacement=project/L"fixture-images/gallery.png";
    const auto replacementHash=profile_detail::hash(replacement);
    const auto latest=replacementHash+".whasset";
    require(latest!=fallback && profile_detail::hash(raw)!=replacementHash,
        "the replacement has different source and managed bytes");
    std::filesystem::copy_file(profile_detail::ioPath(replacement),profile_detail::ioPath(raw),
        std::filesystem::copy_options::overwrite_existing);
    if (testCase==ImageRefreshCase::SaveExternalEdit) {
        const auto nameTarget=scene.objects.back().id;
        scene.objects.back().name=L"Save a name change only";
        const auto saved=checked(library.execute({{"action","studio.saveCurrent"}},scene,{}),
            "save only a name change after an external PNG edit");
        require(saved.scene && object(*saved.scene,nameTarget).name==L"Save a name change only",
            "the independent name edit is saved");
        const auto publishedSources=loadJson(sourceFolder/L"resources.json");
        const auto& savedResources=publishedSources.at("resources");
        require(savedResources.size()==1 && savedResources.front().at("source")==relative &&
            savedResources.front().at("bindings").front()==binding,
            "the save retains the relative source and binding");
        require(profile_detail::hash(raw)==replacementHash,"name-only save preserves the edited PNG bytes");
        std::cout<<"PASS name-only save preserves the edited PNG bytes\n";
        return;
    }
    auto refreshed=refresh(scene);
    require(refreshed.scene.has_value(),"refresh produces a live scene with a gallery overlay");
    scene=std::move(*refreshed.scene);
    const auto managedName=[&] {
        return profile_detail::utf8(std::filesystem::path(object(scene,runtime).basic.image->path).filename().wstring());
    };
    require(managedName()==latest,"the live object follows the refreshed same-path image before reopening");
    if (testCase==ImageRefreshCase::FirstGallery) {
        const auto published=loadJson(sourceRevision/L"manifest.json");
        require(published.at("imageGallery").at("linkedObjectImages").at(std::to_string(stable)).at("imageId")==
            "fixture-current-image","first refresh links the new gallery entry to the stable object");
        const auto metadata=json::parse(scene.libraryMetadata);
        const auto* applied=gallery_scene::selection(metadata,runtime);
        require(applied && profile_detail::path(applied->at("applied").get<std::string>()).filename()==
            profile_detail::path(latest),"first refresh records the replacement in the active gallery selection");
        std::cout<<"PASS first gallery refresh applies replacement before reopening\n";
    }
    scene.objects.back().name=L"Unrelated authoring edit";
    auto saved=checked(library.execute({{"action","studio.saveCurrent"}},scene,{}),"save with the updated live image");
    require(saved.scene.has_value(),"saving produces the updated workspace");
    scene=std::move(*saved.scene);
    const auto receipt=loadJson(sourceRevision/L"resource-bindings.json");
    require(managedName()==latest &&
        receipt.at("acceptedBindings").at(binding.dump())==json::array({fallback,latest}),
        "saving keeps the exact fallback and the live same-origin filename in the receipt");
    const auto located=linkedAssetImageSource(project,scene.libraryMetadata,runtime,object(scene,runtime).basic.image->path,1000,{});
    require(located.has_value(),"the source locator recognizes the saved live image filename");
    require(profile_detail::same(raw,*located),"the source locator resolves the same-path live image after saving");

    auto edited=std::ranges::find(scene.objects,runtime,&SavedObject::id);
    edited->basic.image.reset();
    auto removed=checked(library.execute({{"action","studio.saveCurrent"}},scene,{}),
        "save after removing the sole exact fallback consumer");
    require(removed.scene.has_value() && !object(*removed.scene,runtime).basic.image,
        "save the image removal through the current reader");
    const auto manifest=loadJson(sourceRevision/L"manifest.json");
    const auto& resources=manifest.at("resources");
    require(!manifest.at("imageGallery").contains("linkedObjectImages") &&
        std::ranges::none_of(resources,[&](const json& item) {return item.at("path")=="resources/"+fallback;}) &&
        std::ranges::any_of(resources,[&](const json& item) {return item.at("path")=="resources/"+latest;}),
        "drop the unused fallback and alias while retaining the active gallery image");
}

std::string registerLegacyPack(LibraryManager& library,const Fixture& fixture,const ProbeState& scene,
    json manifest,bool loseMember) {
    const auto id=newStateIdentity();
    manifest["id"]=id;
    manifest["name"]=loseMember?"Partially applicable group":"Legacy locked placement";
    auto& placements=manifest.at("placements");
    const auto missing=std::find_if(placements.begin(),placements.end(),[](const json& row) {return row.at("id")=="object-3";});
    require(missing!=placements.end(),"portable fixture contains member to remove");
    missing->at("locked")=true;
    if (loseMember) missing->at("source")["prefabId"]="missing-object-definition";
    manifest.erase("hash");
    manifest["hash"]=hashText(manifest.dump());
    const auto path=fixture.root/(profile_detail::path(id).wstring()+preset_format::packageExtension);
    const auto manifestPath=fixture.root/L"fixture-manifest.json";
    profile_detail::write(manifestPath,manifest.dump(2));
    {
        library_detail::ZipWriter writer(profile_detail::ioPath(path));
        writer.addFile("manifest.json",profile_detail::ioPath(manifestPath));
        writer.finish();
    }
    checked(library.execute({{"action","preset.importLocal"},{"path",profile_detail::utf8(path.wstring())}},scene,{}),
        "import the native v4 fixture archive");
    return id;
}

void verifyCreationScripts(const ProbeState& opened) {
    auto legacy=opened;
    auto workspace=asset_script::readWorkspace(legacy);
    auto& script=workspace.at("scripts").front();
    script["id"]="component";
    script["path"]="scripts/legacy-component.ascrt";
    asset_script::writeWorkspace(legacy,workspace);
    const auto explicitScope=asset_edit::studioCreationScope(legacy,"component");
    require(explicitScope && explicitScope->scriptId=="component",
        "the existing ordinary legacy component script still accepts explicit assignment");

    auto empty=opened;
    empty.objects.clear();
    empty.links.clear();
    auto metadata=json::parse(empty.libraryMetadata);
    metadata.at("instances").front()["elements"]=json::object();
    empty.libraryMetadata=metadata.dump();
    workspace["scripts"]=json::array({
        {{"id","component"},{"path","scripts/component.ascrt"},{"order",0u},{"objectIds",json::array()},
            {"userControls",json::array()},{"componentControls",json::array()}},
        {{"id","first"},{"path","scripts/first.ascrt"},{"order",1u},{"objectIds",json::array()},
            {"userControls",json::array()}},
    });
    asset_script::writeWorkspace(empty,workspace);
    const auto first=asset_edit::studioCreationScope(empty,{});
    require(first && first->scriptId=="first","creation can use the first ordinary empty script");
    try {
        (void)asset_edit::studioCreationScope(empty,"component");
    } catch (HRESULT code) {
        if (code==E_ACCESSDENIED) return;
        throw;
    }
    throw std::runtime_error("the reserved component-controls descriptor must not own objects");
}

void verifyDraftPublication(LibraryManager& library,const ProbeState& scene) {
    const auto asset=instance(scene).at("assetId");
    auto beforeSeal=scene;
    auto hidden=std::find_if(beforeSeal.objects.begin(),beforeSeal.objects.end(),[](const auto& value){return value.id==6;});
    hidden->basic.editExposure.emplace();
    auto edits=edit_mode::readSceneEdits(beforeSeal.libraryMetadata);
    edits.objects.emplace(6,edit_mode::ObjectOrigin{instance(scene).at("id").get<std::string>(),
        {asset.get<std::string>(),40,"object-6"}});
    edit_mode::writeSceneEdits(beforeSeal,edits);
    const auto rejected=library.execute({{"action","preset.save"},{"name","Unsealed public object"}},beforeSeal,{});
    require(FAILED(rejected.code) && rejected.errorCode=="PRESET_UNVERIFIED_ORIGIN",
        "an unsealed per-scene object cannot masquerade as a registered preset definition");

    const auto opened=checked(library.execute({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}},scene,{}),
        "open the source development asset");
    require(opened.scene.has_value(),"opened exact source scene");
    verifyCreationScripts(*opened.scene);
    const auto mapping=instance(*opened.scene).at("elements");
    const auto id=stateUnsigned(mapping.at("6"));
    auto draft=*opened.scene;
    auto changed=std::find_if(draft.objects.begin(),draft.objects.end(),[&](const auto& value){return value.id==id;});
    changed->basic.editExposure.emplace();
    const auto authoring=asset_edit::studioCreationScope(*opened.scene,{});
    require(authoring && authoring->assetId==asset.get<std::string>() && authoring->scriptId=="main" && authoring->revision==40,
        "Studio resolves the default script against the current exact development scope");
    asset_edit::recordStudioDraftOrigins(draft,*opened.scene);
    const auto draftPlan=library.compileUserEditBindings(draft);
    require(draftPlan->studioDraftSources.contains(id) && draftPlan->editModeSources.at(id).source.prefabId=="object-6",
        "attaching direct exposure to an existing owned rectangle creates a verified Studio draft");
    const auto saved=checked(library.execute({{"action","studio.saveCurrent"}},draft,{}),"publish the draft with explicit Studio save");
    require(saved.scene.has_value(),"persist the exposed object in the authored asset");
    const auto published=library.compileUserEditBindings(*saved.scene);
    require(!published->studioDraftSources.contains(id) && published->editModeSources.at(id).source.prefabId=="object-6",
        "the current r1.dev.40 defines the same stable object source after save");
}

LibraryWorkResult applyEditOrigins(const std::filesystem::path& root,const std::filesystem::path& scenePath,
    json command,const ProbeState& current) {
    LibraryService service(nullptr,0,root,scenePath);
    const auto request=profile_detail::token();
    command["requestId"]=request;
    require(service.submit(command,current),"submit the Studio migration to the library worker");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while (std::chrono::steady_clock::now()<deadline) {
        if (auto work=service.take()) {
            if (work->terminal) {
                require(service.consume(work->requestId,work->internal),"consume the worker result");
                if (work->requestId==request) return std::move(*work);
            } else {
                require(work->requestId==request && work->phase=="prepared" && service.ack(request,S_OK),
                    "acknowledge the verified migration candidate");
            }
        } else service.waitForResult(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("Studio migration result timeout");
}

void verifyPeerSceneMigration(const std::filesystem::path& project) {
    Fixture peerFixture;
    LibraryManager installed(peerFixture.root);
    const auto active=fillVerifiedSlot(installed,registerFixture(installed));
    auto peer=active;
    peer.sceneId=newStateIdentity();
    const auto activePath=peerFixture.root/L"alternate-scene.bin";
    const auto peerPath=peerFixture.root/L"probe-state.bin";
    require(SUCCEEDED(saveProbeState(activePath,active)) && SUCCEEDED(saveProbeState(peerPath,peer)),
        "save two current-format scenes while their old development head is installed");
    const auto peerBytes=profile_detail::hash(peerPath);
    const auto pin=instance(peer);
    const auto instanceId=pin.at("id").get<std::string>();
    const auto assetId=pin.at("assetId").get<std::string>();
    const auto peerHash=pin.at("hash").get<std::string>();
    const auto peerHead=profile_detail::path(pin.at("packagePath").get<std::string>());
    const auto oldPackageBytes=profile_detail::hash(peerHead);
    installed.initializeAssetResourceRepository();

    auto request=json{{"action","studio.planEditOrigins"},{"projectRoot",profile_detail::utf8(project.wstring())},
        {"sceneId",active.sceneId},{"expectedGeneration",stateWireUnsigned(active.generation)}};
    const auto plan=checked(installed.execute(request,active,{}),"plan migration of the alternate active scene");
    request["action"]="studio.applyEditOrigins";
    request["expectedPlanToken"]=plan.diagnostics.front().at("planToken");
    auto committed=applyEditOrigins(peerFixture.root,activePath,request,active);
    const auto result=checked(std::move(committed.result),"apply the migration with a default-scene peer");
    const auto savedActive=loadProbeState(activePath);
    require(committed.durable && result.scene && SUCCEEDED(savedActive.code) && savedActive.found &&
        savedActive.state.sceneId==active.sceneId && savedActive.state.generation==active.generation+1 &&
        instance(savedActive.state).at("id")==instanceId && instance(savedActive.state).at("assetId")==assetId &&
        instance(savedActive.state).at("hash")!=peerHash && instance(savedActive.state).at("hash")==instance(*result.scene).at("hash"),
        "publish the new head and generation to the worker's alternate active path");

    const auto savedPeer=loadProbeState(peerPath);
    require(SUCCEEDED(savedPeer.code) && savedPeer.found && profile_detail::hash(peerPath)==peerBytes &&
        savedPeer.state.sceneId==peer.sceneId && instance(savedPeer.state).at("id")==instanceId &&
        instance(savedPeer.state).at("assetId")==assetId && instance(savedPeer.state).at("hash")==peerHash,
        "retain the default peer's bytes, identities and old package pin");
    LibraryManager reopenedPeer(peerFixture.root);
    const auto bindings=reopenedPeer.compileUserEditBindings(savedPeer.state);
    const auto verified=bindings->verifiedInstances.find(instanceId);
    require(verified!=bindings->verifiedInstances.end() && verified->second->packageHash==peerHash &&
        verified->second->revision==40 && profile_detail::same(verified->second->packageRoot.parent_path(),peerHead.parent_path()) &&
        !profile_detail::same(verified->second->packageRoot,peerHead) &&
        profile_detail::hash(verified->second->packageRoot)==oldPackageBytes,
        "resolve the peer's exact old package from the development archive on cold reopen");
    require(result.diagnostics.front().at("retiredAssetCount")==0 &&
        std::ranges::any_of(result.diagnostics,[&](const json& row) {
            return row.value("targetKind",std::string{})=="asset-archive" && row.at("id")==assetId &&
                row.at("reason")=="previous-package-in-saved-scene";
        }),"record that the peer pin prevents retirement of the previous archive");
}

void verifyLibrary(const std::filesystem::path& project) {
    Fixture fixture;
    LibraryManager library(fixture.root);
    const auto original=registerFixture(library);
    auto scene=fillVerifiedSlot(library,original);
    auto edits=edit_mode::readSceneEdits(scene.libraryMetadata);
    edits.groups={{"inner",{{ObjectId{2},ObjectId{3}},true}},
        {"outer",{{std::string("inner"),ObjectId{4}},false}}};
    edit_mode::writeSceneEdits(scene,edits);
    checked(library.execute({{"action","preset.save"},{"name","Complete portable groups"}},scene,{}),
        "save portable nested edit groups");
    const auto completeId=library.model().at("presets").back().at("id").get<std::string>();
    const auto complete=readPack(packPath(fixture,completeId));
    require(complete.at("editGroups").size()==2 &&
        complete.at("editGroups").front().at("members").front()==json{{"placementId","object-2"}},
        "v4 encodes stable group IDs and portable member placement IDs");
    const auto validLegacy=registerLegacyPack(library,fixture,scene,complete,false);
    const auto partial=registerLegacyPack(library,fixture,scene,complete,true);
    const auto partialHash=profile_detail::hash(packPath(fixture,partial));
    const auto planned=checked(library.execute({{"action","preset.planApply"},{"id",partial}},scene,{}),"prepare partial group preset");
    const auto& result=planned.diagnostics.front();
    require(result.at("skippedPlacements")==1,"independently missing definition excludes exactly one placement");
    const auto applied=checked(library.execute({{"action","preset.apply"},{"id",partial},{"planToken",result.at("planToken")}},scene,{}),
        "apply available group members");
    require(applied.scene.has_value(),"partially restored runtime scene");
    const auto reopened=edit_mode::readSceneEdits(applied.scene->libraryMetadata);
    const auto remapped=instance(*applied.scene).at("elements");
    require(reopened.groups.size()==1 && reopened.groups.at("outer").members==
        std::vector<edit_mode::GroupMember>{stateUnsigned(remapped.at("2")),stateUnsigned(remapped.at("4"))} &&
        !reopened.groups.at("outer").dragEnabled,"the single surviving child is promoted and the valid outer group remains");

    const auto before=readPack(packPath(fixture,validLegacy)).at("hash");
    const auto currentAsset=instance(scene);
    const auto command=json{{"action","studio.planEditOrigins"},{"projectRoot",profile_detail::utf8(project.wstring())},
        {"sceneId",scene.sceneId},{"expectedGeneration",stateWireUnsigned(scene.generation)}};
    const auto scenePath=fixture.root/L"probe-state.bin";
    require(SUCCEEDED(saveProbeState(scenePath,scene)),"seed the isolated saved scene");
    const auto oldSceneHash=profile_detail::hash(scenePath);
    const auto oldHash=currentAsset.at("hash").get<std::string>();
    const auto oldAssetId=currentAsset.at("assetId").get<std::string>();
    const auto head=profile_detail::path(currentAsset.at("packagePath").get<std::string>());
    const auto contract=content::toJson(content::parseContract(currentAsset.at("contentContract")));
    const auto oldInstall=head.parent_path()/profile_detail::path("40-"+oldHash+"-"+hashText(contract.dump()));
    std::filesystem::copy(profile_detail::ioPath(head),profile_detail::ioPath(oldInstall),std::filesystem::copy_options::recursive);
    const auto oldInstallHash=profile_detail::hash(oldInstall);
    const auto oldDefaults=fixture.root/L"asset-resources"/profile_detail::path(oldAssetId)/L"default"/
        profile_detail::path("r1.dev.40-"+oldHash);
    const auto oldDefaultsHash=profile_detail::hash(oldDefaults);
    // Complete the worker's repository bootstrap before capturing the migration plan.
    library.initializeAssetResourceRepository();
    const auto catalog=fixture.root/L"library/catalog.json";
    const auto catalogHash=profile_detail::hash(catalog);
    const auto migration=checked(library.execute(command,scene,{}),"plan the local development conversion");
    require(profile_detail::hash(catalog)==catalogHash && migration.diagnostics.front().at("presetCount")==1,
        "read-only plan preserves the catalog and selects the only fully verifiable legacy preset");
    auto apply=command;
    apply["action"]="studio.applyEditOrigins";
    apply["expectedPlanToken"]=std::string(64,'0');
    require(FAILED(library.execute(apply,scene,{}).code) && profile_detail::hash(catalog)==catalogHash,
        "stale conversion token preserves the catalog and profile");
    apply["expectedPlanToken"]=migration.diagnostics.front().at("planToken");
    const auto recovery=fixture.root/L"library/edit-origin-migration-v1";
    const auto lock=CreateFileW(profile_detail::ioPath(scenePath).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,
        OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    require(lock!=INVALID_HANDLE_VALUE,"lock the old scene against journal publication");
    LibraryWorkResult blocked;
    try {blocked=applyEditOrigins(fixture.root,scenePath,apply,scene);}
    catch (...) {CloseHandle(lock);throw;}
    CloseHandle(lock);
    require(FAILED(blocked.result.code) && blocked.rollback && !blocked.durable && profile_detail::hash(scenePath)==oldSceneHash &&
        profile_detail::hash(catalog)==catalogHash && profile_detail::hash(head)==oldInstallHash &&
        profile_detail::hash(oldInstall)==oldInstallHash && profile_detail::hash(oldDefaults)==oldDefaultsHash &&
        readPack(packPath(fixture,validLegacy)).at("hash")==before &&
        !std::filesystem::exists(profile_detail::ioPath(recovery/L"receipt.json")),
        "failed scene publication restores the old installation, defaults, catalog and preset");

    auto completed=applyEditOrigins(fixture.root,scenePath,apply,scene);
    auto migrated=checked(std::move(completed.result),"apply the verified local conversion");
    require(completed.durable && migrated.scene.has_value(),"migrate active instance's exact asset and origin metadata");
    require(edit_mode::readSceneEdits(migrated.scene->libraryMetadata).groups==edits.groups &&
        profile_detail::hash(packPath(fixture,partial))==partialHash,
        "migration retains groups and the unresolved preset");
    require(std::filesystem::is_regular_file(profile_detail::ioPath(recovery/L"receipt.json")) &&
        std::distance(std::filesystem::directory_iterator(profile_detail::ioPath(recovery)),
            std::filesystem::directory_iterator{})==1 &&
        !std::filesystem::exists(profile_detail::ioPath(oldInstall)) &&
        !std::filesystem::exists(profile_detail::ioPath(oldDefaults)) &&
        migrated.diagnostics.front().at("retiredAssetCount")==1 &&
        migrated.diagnostics.front().at("retiredResourceSnapshotCount")==1,
        "successful migration retires the previous installation, defaults and migration backups and keeps the receipt");
    const auto cooked=readPack(packPath(fixture,validLegacy));
    require(cooked.at("hash")!=before && std::none_of(cooked.at("placements").begin(),cooked.at("placements").end(),
        [](const json& row){return row.at("locked")==true;}),"verified legacy placement locks are retired");
    const auto newHash=instance(*migrated.scene).at("hash").get<std::string>();
    const auto newDefaults=oldDefaults.parent_path()/profile_detail::path("r1.dev.40-"+newHash);
    require(newHash!=oldHash && instance(*migrated.scene).at("devRevision")=="r1.dev.40" &&
        std::filesystem::is_regular_file(profile_detail::ioPath(head/L"manifest.json")) &&
        std::filesystem::is_regular_file(profile_detail::ioPath(newDefaults/L"resources.json")),
        "retain the current development installation and its matching default resources");
    const auto cold=loadProbeState(scenePath);
    require(SUCCEEDED(cold.code) && cold.found && cold.state.generation==scene.generation+1 &&
        instance(cold.state).at("hash")==instance(*migrated.scene).at("hash"),
        "reopen the durable migrated scene with the current-format reader");
    auto repeatedCommand=command;
    repeatedCommand["expectedGeneration"]=stateWireUnsigned(cold.state.generation);
    LibraryManager coldLibrary(fixture.root);
    auto repeated=checked(coldLibrary.execute(repeatedCommand,cold.state,{}),"read the single conversion receipt after reopening");
    require(repeated.diagnostics.front().at("applied")==true,"reopening retains the completed conversion receipt");

    verifyPeerSceneMigration(project);

    verifyDraftPublication(coldLibrary,cold.state);
    verifyPrivateGalleryPublication(project);
    verifyPublicObjectGroupPreset(project);
    const auto fixtureAsset=profile_detail::path(currentAsset.at("assetId").get<std::string>());
    require(std::filesystem::is_regular_file(profile_detail::ioPath(
        project/L"content/assets"/fixtureAsset/L"revisions/r1.dev.40/manifest.json")) &&
        std::filesystem::is_regular_file(profile_detail::ioPath(
            project/L"@AssetResources"/fixtureAsset/L"default/resources.json")),
        "publish native authoring output into the isolated source project");
}
}

int wmain(int argc,wchar_t** argv) {
    const auto option=argc==3?std::wstring_view(argv[2]):std::wstring_view{};
    if (argc!=2 && (argc!=3 || (option!=L"--resource-refresh-save" && option!=L"--peer-scene-migration"))) return 1;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 1;
    int status=1;
    try {
        const auto executable=runningTestExecutable();
        const auto mode=std::wstring_view(argv[1]);
        if (mode==L"--isolated-project" || mode==L"--isolated-resource-refresh-save" || mode==L"--isolated-peer-scene-migration") {
            const auto project=executable.parent_path();
            const auto fixture=project.parent_path();
            const auto parent=profile_detail::normalized(std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));
            require(project.filename()==L"project" && fixture.filename().wstring().starts_with(L"hud-edit-origin-") &&
                profile_detail::same(fixture.parent_path(),parent),"run authoring only inside the isolated source project");
            profile_detail::ordinaryPath(parent,project);
            if (mode==L"--isolated-resource-refresh-save") {
                verifyRefreshedImageSave(project,ImageRefreshCase::FirstGallery);
                verifyRefreshedImageSave(project,ImageRefreshCase::SaveExternalEdit);
                verifyRefreshedImageSave(project,ImageRefreshCase::ExistingGallery);
            } else if (mode==L"--isolated-peer-scene-migration") {
                verifyPeerSceneMigration(project);
                std::cout<<"Edit-origin peer scene migration passed\n";
            } else verifyLibrary(project);
        } else {
            std::wstring_view childMode=L"--isolated-project";
            if (option==L"--resource-refresh-save") childMode=L"--isolated-resource-refresh-save";
            else if (option==L"--peer-scene-migration") childMode=L"--isolated-peer-scene-migration";
            runInIsolatedProject(argv[1],executable,childMode);
        }
        status=0;
    }
    catch (const std::exception& error) {std::cerr<<error.what()<<"\n";}
    catch (HRESULT code) {std::cerr<<"Unexpected HRESULT "<<std::hex<<static_cast<unsigned long>(code)<<"\n";}
    CoUninitialize();
    return status;
}
