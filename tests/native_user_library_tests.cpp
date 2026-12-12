// One source, two explicit content providers: AUTHORING prepares synthetic v3
// content; USER exercises the actual no-HWND library worker and installer.
#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/library_service.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/scene/item_manager.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include "native/domains/scene/slot_presentation_system.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/assets/asset_script_state.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native/domains/editor/user_edit_preparation_system.hpp"
#if !HUD_USER_BUILD
#include "native/domains/assets/asset_script_edit.hpp"
#endif
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

#if !defined(HUD_USER_BUILD) || (HUD_USER_BUILD != 0 && HUD_USER_BUILD != 1)
#error "Bind this fixture explicitly to one USER or AUTHORING content provider."
#endif

namespace {
using namespace hud;
using Json=nlohmann::json;
namespace fs=std::filesystem;
constexpr auto nameControl="unrelated-caption-q71",linkControl="unrelated-link-x903";
Json findings=Json::array(),operationResults=Json::array(),activeOperation=Json::object();
bool reportReady{};
Json resultPayload(const LibraryResult& result) {
    Json payload={{"hresult",static_cast<std::int32_t>(result.code)},{"status",result.status},
        {"errorCode",result.errorCode},{"message",profile_detail::utf8(result.message)},
        {"diagnostics",result.diagnostics},{"conflicts",result.conflicts},{"sceneCandidate",result.scene.has_value()}};
    if (FAILED(result.code)) payload["fallbackErrorCode"]=fallbackLibraryErrorCode(result.code);
    if (result.scene) payload["scene"]={{"sceneId",result.scene->sceneId},{"generation",result.scene->generation},
        {"objects",result.scene->objects.size()}};
    return payload;
}
void recordResult(const char* stage,const Json& command,const LibraryResult& result,Json context=Json::object()) {
    Json payload={{"stage",stage},{"request",command},{"result",resultPayload(result)},{"context",std::move(context)}};
    operationResults.push_back(payload);
    if (FAILED(result.code)) std::cerr<<payload.dump()<<'\n';
}
#if HUD_USER_BUILD
void recordWorkResult(const char* stage,const LibraryWorkResult& result,Json expectedSuccess=Json()) {
    recordResult(stage,result.command,result.result,{{"requestId",result.requestId},{"phase",result.phase},
        {"terminal",result.terminal},{"durable",result.durable},{"rollback",result.rollback},
        {"committedRevision",result.committedRevision},{"internal",result.internal},{"expectedSuccess",std::move(expectedSuccess)}});
}
#endif
void check(bool value,const char* message) {
    findings.push_back({{"passed",value},{"message",message}});
    if (!value) throw std::runtime_error(message);
}
std::string bytes(const fs::path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    if (!input) throw std::runtime_error("read isolated fixture file");
    return {std::istreambuf_iterator<char>(input),{}};
}
void write(const fs::path& path,const Json& value) {
    fs::create_directories(profile_detail::ioPath(path.parent_path()));
    std::ofstream out(profile_detail::ioPath(path),std::ios::binary|std::ios::trunc);
    out<<value.dump(2);out.flush();check(bool(out),"write isolated fixture JSON");
}
std::shared_ptr<const DecodedImage> loadFixtureImage(const fs::path& resources,const fs::path& source,const char* stage) {
    Json diagnostic={{"stage",stage},{"source",profile_detail::utf8(source.wstring())},
        {"resourceRoot",profile_detail::utf8(resources.wstring())},{"completed",false}};
    activeOperation=diagnostic;
    const auto record=[&] {operationResults.push_back(diagnostic);if(!diagnostic.at("completed").get<bool>())std::cerr<<diagnostic.dump()<<'\n';};
    try {
        ImageCache cache(resources);const auto image=cache.load(source.wstring());
        check(bool(image),"native image cache returns completed decoded data");
        diagnostic["decoded"]={{"width",image->width},{"height",image->height},{"bytes",image->decodedBytes()},
            {"path",profile_detail::utf8(image->storagePath)},{"originalName",profile_detail::utf8(image->originalName)},
            {"containerSha256",profile_detail::hash(fs::path(image->storagePath))}};
        // load returns an image; this S_OK labels completion, not an API-returned HRESULT.
        diagnostic["completionHresult"]=static_cast<std::int32_t>(S_OK);diagnostic["completed"]=true;record();return image;
    } catch(HRESULT code) {diagnostic["exceptionHresult"]=static_cast<std::int32_t>(code);record();throw;}
      catch(const std::wstring& error) {diagnostic["message"]=profile_detail::utf8(error);record();throw;}
      catch(const std::exception& error) {diagnostic["message"]=error.what();record();throw;}
}
void checkFixtureImage(const std::shared_ptr<const DecodedImage>& image,const Json& expected,const char* message) {
    check(image&&image->width==expected.at("width").get<unsigned>()&&image->height==expected.at("height").get<unsigned>()&&
        image->decodedBytes()==expected.at("decodedBytes").get<std::size_t>()&&image->atlas.empty()&&image->frames.empty()&&
        Json(image->pixels)==expected.at("pixels")&&profile_detail::utf8(image->originalName)==expected.at("originalName").get<std::string>(),message);
}

// Exercises the reusable evaluator without importing a package or creating a
// normal profile. Compilation/package provenance is covered by the native
// library fixture; this mode isolates the per-input cache boundary.
void interactiveBindings(const fs::path& root) {
    ProbeState workspaceFixture;
    asset_script::writeWorkspace(workspaceFixture,Json{{"version",asset_script::scriptFormatVersion},{"assetId","pointer-schema"},{"scripts",Json::array()}});
    check(asset_script::readWorkspace(workspaceFixture).at("version")==asset_script::scriptFormatVersion,"normal workspace reads the current script schema");
    asset_script::writeWorkspace(workspaceFixture,Json{{"version",2},{"assetId","pointer-schema"},{"scripts",Json::array()}});
    bool oldWorkspaceRejected=false;
    try {(void)asset_script::readWorkspace(workspaceFixture);} catch (HRESULT code) {
        oldWorkspaceRejected=code==HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    }
    check(oldWorkspaceRejected,"normal workspace rejects the old input schema without a compatibility alias");
    SavedObject grouped;grouped.id=9001;grouped.custom.objectGroup.emplace();
    check(!directEditExposure(grouped),"ObjectGroup needs a marker for direct exposure");
    grouped.basic.editExposure.emplace();
    grouped.transform.leftClickAllowed=grouped.transform.dragAllowed=grouped.transform.rightClickAllowed=false;
    check(directEditExposure(grouped),"exposure membership does not duplicate pointer permissions");
    grouped.disabledComponents.insert(ComponentType::EditExposure);
    check(!directEditExposure(grouped) && !slotItemEditExposure(grouped),"explicitly disabled marker opts out of edit exposure");
    check(!fs::exists(profile_detail::ioPath(root)),"binding checks require a fresh isolated root");
    fs::create_directories(profile_detail::ioPath(root)); reportReady=true;
    ProbeState state; initializeSceneIdentity(state);
    state.sharedVariables={{1,L"Width",SharedVariableType::Number,0xffffff,2}}; state.nextSharedVariableId=2;
    for (ObjectId id=1;id<=200;++id) {
        auto value=SceneObject::create(id); value.basic.rectangle.emplace();
        if (id==1) value.basic.text.emplace();
        if (id==70 || id==130) {
            value.basic.outline.emplace(); value.basic.outline->options.widthVariable=1;
            value.basic.outline->resolved.width=2;
        }
        state.objects.push_back(saveObject(value));
    }
    state.nextObjectId=201;
    Json first={{"id","first"},{"assetId","fixture-a"},{"elements",{{"1",1u}}},
        {"baseline",{{"retained",std::string(65536,'b')}}}};
    Json second={{"id","second"},{"assetId","fixture-b"},{"elements",{{"101",101u}}}};
    state.libraryMetadata=Json{{"version",2},{"instances",Json::array({first,second})}}.dump();
    UserEditBindingPlan plan; plan.sceneId=state.sceneId; plan.token="isolated-verified-bindings";
    const auto add=[&](const char* instanceId,const char* id,const char* field,const char* kind,
        ObjectId objectId,SharedVariableId variableId=0) {
        Json declaration={{"id",id},{"field",field},{"kind",kind},{"label",id},
            {"target",variableId?Json{{"variableId",variableId}}:Json{{"objectId",objectId}}}};
        declaration=LibraryManager::canonicalUserControls(state,Json::array({declaration})).at(0);
        UserEditBinding binding; binding.instanceId=instanceId; binding.controlId=id; binding.field=field;
        binding.objectId=objectId; binding.variableId=variableId; binding.declaration=std::move(declaration);
        const auto key=std::make_pair(binding.instanceId,binding.controlId);
        if (variableId) plan.variableControls[variableId].push_back(key);
        else plan.objectControls[{objectId,field}].push_back(key);
        plan.controls.emplace(key,std::move(binding));
    };
    add("first","enabled","active","boolean",1); add("first","scale","scale","number",1);
    add("first","enabledAlias","active","boolean",1);
    add("first","drag","dragEnabled","boolean",1); add("first","snap","dragSnapAlways","boolean",1);
    add("first","leftInput","leftClickAllowed","boolean",1);
    add("first","dragInput","dragAllowed","boolean",1);
    add("first","rightInput","rightClickAllowed","boolean",1);
    add("first","caption","text.content","text",1); add("second","enabled","active","boolean",101);
    add("first","lineWidth","variable.number","number",0,1); plan.variableConsumers[1]={70,130};
    auto accepted=SceneSnapshot::fromState(state);
    const auto immutableDefinition=accepted->instanceDefinition("first");
    const auto untouchedPage=accepted->pageIdentity(3);
    const auto original=accepted;
    const auto aliasPatch=evaluateUserEditBinding(plan,*accepted,"first","enabled",false);
    check(SUCCEEDED(aliasPatch.code) && aliasPatch.values.size()==2,
        "one target field returns narrow value patches for both exposed control aliases");
    std::vector<double> durations; durations.reserve(1000);
    const auto apply=[&](const char* instanceId,const char* controlId,Json value) {
        const auto started=std::chrono::steady_clock::now();
        auto patch=evaluateUserEditBinding(plan,*accepted,instanceId,controlId,value);
        if (FAILED(patch.code)) throw std::runtime_error("isolated interactive binding rejected valid input");
        accepted=accepted->patchObjectsAndOptions(patch.objects,std::move(patch.sharedVariables),patch.instanceId,
            std::move(patch.instance),accepted->generation()+1);
        durations.push_back(std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-started).count());
    };
    for (unsigned i=0;i<1000;++i) {
        if (i%5==0) apply("first","enabled",bool(i%10));
        else if (i%5==1) apply("second","enabled",bool(i%2));
        else if (i%5==2) apply("first","scale",1.0+double(i)/1000);
        else if (i%5==3) apply("first","drag",bool(i%2));
        else apply("first","lineWidth",2.0+double(i%10));
    }
    check(accepted->generation()==state.generation+1000 && original->object(1)->transform.scale==1,
        "1000 accepted inputs advance independently while retaining immutable prior values");
    check(accepted->object(1)->transform.active && !accepted->object(101)->transform.active &&
        std::abs(accepted->object(1)->transform.scale-1.997)<1e-12 && !accepted->object(1)->transform.dragEnabled,
        "interleaved instances and unrelated option fields retain their final values");
    check(accepted->object(70)->basic.outline->resolved.width==11 && accepted->object(130)->basic.outline->resolved.width==11,
        "shared variable input refreshes only its Outline consumers across instances");
    check(accepted->instanceDefinition("first")==immutableDefinition && accepted->pageIdentity(3)==untouchedPage,
        "hot input retains the large immutable instance baseline and unaffected object page");
    apply("first","leftInput",false);apply("first","dragInput",false);apply("first","rightInput",true);
    check(!accepted->object(1)->transform.leftClickAllowed && !accepted->object(1)->transform.dragAllowed &&
        accepted->object(1)->transform.rightClickAllowed && !accepted->object(1)->transform.dragEnabled,
        "declared pointer controls update independent permissions without enabling movement");
    bool legacyFieldRejected=false;
    try {
        (void)LibraryManager::canonicalUserControls(state,Json::array({{{"id","legacy-input"},{"field","draggable"},
            {"kind","boolean"},{"label","Old field"},{"target",{{"objectId",1}}}}}));
    } catch (...) {legacyFieldRejected=true;}
    check(legacyFieldRejected,"normal declarations do not accept the old draggable field alias");
    const auto beforeFailure=accepted;
    check(FAILED(evaluateUserEditBinding(plan,*accepted,"first","enabled","wrong").code) &&
        FAILED(evaluateUserEditBinding(plan,*accepted,"first","scale",0).code) &&
        FAILED(evaluateUserEditBinding(plan,*accepted,"first","lineWidth",100).code) &&
        FAILED(evaluateUserEditBinding(plan,*accepted,"first","unknown",true).code) && accepted==beforeFailure,
        "invalid type range dependent consumer and undeclared target reject without replacing accepted state");
    apply("first","caption","즉시 반영 😶");
    check(accepted->object(1)->basic.text->content==L"즉시 반영 😶" &&
        accepted->instanceOptions("first")->at("userOverrides").at("caption")=="즉시 반영 😶",
        "Unicode text and the matching per-instance override are accepted together");
    auto bytesState=accepted->materialize(); std::vector<unsigned char> encoded;
    check(SUCCEEDED(encodeProbeState(bytesState,encoded)) && encoded.size()==accepted->serializedBytes(),
        "snapshot save budget equals the real native disk encoding after mixed field edits");
    std::sort(durations.begin(),durations.end());
    operationResults.push_back({{"stage","cached binding input"},{"count",durations.size()},
        {"p95Ms",durations[durations.size()*95/100]},{"noPackageFixture",true}});
    UserEditPreparationSystem preparation(root,[]{});
    bool allAdmitted=true;
    for (unsigned i=1;i<=1000;++i) {
        auto text=*accepted->object(1); text.basic.text->content=L"준비 "+std::to_wstring(i);
        Json command={{"clientId","isolated-client"},{"instanceId","first"},{"controlId","caption"},
            {"sequence",std::to_string(i)}};
        allAdmitted=preparation.submit(std::move(command),false,{std::move(text)}) && allAdmitted;
    }
    std::optional<UserEditPreparationSystem::Result> latest;
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    while (std::chrono::steady_clock::now()<deadline && !latest) {
        while (auto result=preparation.take()) if (result->command.at("sequence")=="1000") latest=std::move(result);
        if (!latest) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    check(allAdmitted && latest && SUCCEEDED(latest->code) && latest->textObjects.size()==1 &&
        latest->textObjects.at(0).basic.text->content==L"준비 1000" && latest->textObjects.at(0).preparedText,
        "1000 same-field resource requests coalesce and return only the latest prepared native text");
    preparation.stop();
}
Json metadata(const ProbeState& scene) { return Json::parse(scene.libraryMetadata); }
Json instance(const ProbeState& scene,const std::string& id) {
    const auto owner=metadata(scene);
    for (const auto& entry:owner.at("instances")) if (entry.at("id")==id) return entry;
    throw std::runtime_error("fixture instance missing");
}
ObjectId runtime(const ProbeState& scene,const std::string& id,ObjectId stable) {
    return stateUnsigned(instance(scene,id).at("elements").at(std::to_string(stable)));
}
const SavedObject& object(const ProbeState& scene,ObjectId id) {
    for (const auto& entry:scene.objects) if (entry.id==id) return entry;
    throw std::runtime_error("fixture object missing");
}
fs::path isolatedRoot(const wchar_t* supplied) {
    const auto project=fs::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
    const auto allowed=profile_detail::normalized(project/L"out"/L"ns");
    const auto root=profile_detail::normalized(fs::path(supplied));
    if (!fs::path(supplied).is_absolute() || !profile_detail::within(allowed,root) || root==allowed ||
        root.filename().wstring().rfind(L"native-user-library-",0)!=0)
        throw std::runtime_error("fixture requires a fresh absolute out/ns/.../native-user-library-* root");
    profile_detail::ordinaryPath(allowed,root);return root;
}

#if !HUD_USER_BUILD
std::pair<SavedImage,Json> importFixtureImage(const fs::path& root) {
    const auto source=root/L"fixture-neutral.bmp",resources=root/L"images";
    fs::create_directories(profile_detail::ioPath(root));
    std::string bitmap(54+4*4*4,'\0');bitmap[0]='B';bitmap[1]='M';
    const auto put16=[&](std::size_t offset,std::uint16_t value) {for(unsigned byte=0;byte<2;++byte)bitmap[offset+byte]=char(value>>(byte*8));};
    const auto put32=[&](std::size_t offset,std::uint32_t value) {for(unsigned byte=0;byte<4;++byte)bitmap[offset+byte]=char(value>>(byte*8));};
    put32(2,static_cast<std::uint32_t>(bitmap.size()));put32(10,54);put32(14,40);
    put32(18,4);put32(22,4);put16(26,1);put16(28,32);put32(34,4*4*4);
    std::vector<std::uint8_t> pixels;
    for(std::size_t at=54;at<bitmap.size();at+=4)for(unsigned channel=0;channel<4;++channel) {
        const auto value=static_cast<std::uint8_t>(channel==3?255:96);bitmap[at+channel]=char(value);pixels.push_back(value);
    }
    {std::ofstream output(profile_detail::ioPath(source),std::ios::binary);output.write(bitmap.data(),static_cast<std::streamsize>(bitmap.size()));
        output.flush();check(bool(output),"write one isolated neutral source BMP");}
    const auto image=loadFixtureImage(resources,source,"authoring native BMP import");const fs::path stored(image->storagePath);
    check(image->width==4&&image->height==4&&image->pixels==pixels&&image->decodedBytes()==64&&
        managedImageKey(resources,stored).has_value()&&fs::is_regular_file(profile_detail::ioPath(stored)),
        "native BMP import completes a real managed image with expected neutral pixels");
    Json resource={{"runtimeFile",profile_detail::utf8(stored.filename().wstring())},{"sha256",profile_detail::hash(stored)},
        {"fileBytes",fs::file_size(profile_detail::ioPath(stored))},{"width",image->width},{"height",image->height},
        {"decodedBytes",image->decodedBytes()},{"pixels",image->pixels},{"originalName",profile_detail::utf8(image->originalName)}};
    checkFixtureImage(loadFixtureImage(resources,stored,"authoring completed image cold read"),resource,
        "completed managed source image survives a fresh native cache read");
    return {SavedImage{image->storagePath,static_cast<double>(image->width),static_cast<double>(image->height),{}},std::move(resource)};
}
void packEditorBindings(const fs::path& root) {
    check(!fs::exists(profile_detail::ioPath(root)),"pack editor checks require a fresh isolated root");
    fs::create_directories(profile_detail::ioPath(root));reportReady=true;
    unsigned sequence{};
    const auto accept=[&](LibraryManager& library,ProbeState& scene,Json command,std::vector<ObjectId> selection={}) {
        command["requestId"]="pack-editor-"+std::to_string(++sequence);
        command["sceneId"]=scene.sceneId;command["expectedGeneration"]=scene.generation;
        const auto result=library.execute(command,scene,selection);
        recordResult("pack editor authoring",command,result);
        check(SUCCEEDED(result.code),"pack editor native authoring succeeds");
        if (result.scene) {scene=*result.scene;++scene.generation;}
    };
    struct Asset {std::string id;fs::path archive;std::map<std::string,ObjectId> stable;};
    const auto author=[&](const wchar_t* directory,double opacity,bool named) {
        const auto profile=root/directory;
        LibraryManager library(profile);ProbeState scene;initializeSceneIdentity(scene);
        auto owner=SceneObject::create(1001);owner.name=L"Pack editor fixture";
        owner.basic.rectangle.emplace();owner.basic.rectangle->opacity=opacity;
        owner.basic.editExposure.emplace();
        auto excluded=SceneObject::create(1002);excluded.basic.rectangle.emplace();
        auto slot=SceneObject::createSlot(1003);slot.basic.editExposure.emplace();
        scene.objects={saveObject(owner),saveObject(excluded),saveObject(slot),
            saveObject(SceneObject::createSlot(1004))};
        scene.links={{1001,1002},{1001,1003},{1001,1004}};scene.nextObjectId=1005;scene.selectedId=1001;
        check(SUCCEEDED(prepareSceneCandidate(scene)),"prepare independently declared pack fixture objects");
        accept(library,scene,{{"action","asset.saveSelection"},{"name",named?"Fixture A":"Fixture B"}},{1001});
        auto placed=metadata(scene).at("instances").at(0);
        Asset asset;asset.id=placed.at("assetId").get<std::string>();asset.archive=profile/L"asset.hudasset";
        for (const auto& [role,id]:std::map<std::string,ObjectId>{{"owner",1001},{"excluded",1002},{"slot",1003},{"excludedSlot",1004}})
            for (const auto& entry:placed.at("elements").items()) if (stateUnsigned(entry.value())==id)
                asset.stable.emplace(role,stateUnsigned(entry.key()));
        check(asset.stable.size()==4 && placed.at("devRevision")=="r1.dev.40","new synthetic assets use the fixed development head");
        accept(library,scene,{{"action","asset.openForEditing"},{"id",asset.id},{"decision","discard"}});
        placed=metadata(scene).at("instances").at(0);
        const auto instanceId=placed.at("id").get<std::string>();
        const auto target=runtime(scene,instanceId,asset.stable.at("owner"));
        AssetScriptEdit controls;controls.operation=AssetScriptOperation::SetUserControls;controls.scriptId="main";
        controls.userControls=Json::array({{{"id","shared-opacity"},{"field","rectangle.opacity"},{"kind","number"},
            {"label","Opacity"},{"min",0},{"max",1},{"target",{{"objectId",target}}}}});
        if (named) controls.userControls.push_back({{"id","caption"},{"field","name"},{"kind","text"},
            {"label","Name"},{"target",{{"objectId",target}}}});
        controls.userControls=LibraryManager::canonicalUserControls(scene,controls.userControls);
        scene=asset_script::editWorkspace(scene,controls);++scene.generation;
        AssetScriptEdit component;component.operation=AssetScriptOperation::SetComponentControls;component.scriptId="component";
        component.componentControls=LibraryManager::canonicalComponentControls(Json::array({
            {{"id","color"},{"component","rectangle"},{"field","rectangle.color"},{"kind","color"},{"label","Color"}}}));
        scene=asset_script::editWorkspace(scene,component);++scene.generation;
        accept(library,scene,{{"action","asset.saveRevision"},{"id",asset.id},{"instanceId",instanceId}});
        check(instance(scene,instanceId).at("devRevision")=="r1.dev.40","saving declarations retains the mutable development head");
        accept(library,scene,{{"action","asset.exportLocal"},{"id",asset.id},{"devRevision","r1.dev.40"},
            {"path",profile_detail::utf8(asset.archive.wstring())}});
        return asset;
    };
    const auto first=author(L"asset-a",0.25,true),second=author(L"asset-b",0.75,false);
    const auto profile=root/L"pack";LibraryManager library(profile);ProbeState scene;initializeSceneIdentity(scene);
    for (const auto* asset:{&first,&second})
        accept(library,scene,{{"action","asset.importLocal"},{"path",profile_detail::utf8(asset->archive.wstring())}});
    const auto entries=metadata(scene).at("instances");
    check(entries.size()==2,"two separately authored assets populate the pack workspace");
    const auto firstInstance=entries.at(0).at("id").get<std::string>(),secondInstance=entries.at(1).at("id").get<std::string>();
    Json pins=Json::array(),ids=Json::array();
    for (const auto& entry:entries) {
        ids.push_back(entry.at("id"));pins.push_back({{"assetId",entry.at("assetId")},
            {"devRevision",entry.at("devRevision")},{"hash",entry.at("hash")}});
    }
    accept(library,scene,{{"action","preset.save"},{"name","Pack editor without settings"},
        {"layoutMode","current"},{"instanceIds",ids},{"assetPins",pins}});
    Json activePack;const auto settings=library.hudSettingsLayout(scene,&activePack);
    check(settings.is_null() && activePack.is_object() && activePack.at("devRevision")=="r1.dev.40",
        "a verified multi-asset pack remains available without a HUD settings declaration");
    const auto plan=library.compileUserEditBindings(scene);
    check(plan && plan->model.at("diagnostics").empty(),"real package declarations compile without skipped instances or controls");
    auto accepted=SceneSnapshot::fromState(scene);
    const auto firstTarget=runtime(scene,firstInstance,first.stable.at("owner"));
    const auto secondTarget=runtime(scene,secondInstance,second.stable.at("owner"));
    check(firstTarget!=secondTarget && plan->controls.at({firstInstance,"shared-opacity"}).objectId==firstTarget &&
        plan->controls.at({secondInstance,"shared-opacity"}).objectId==secondTarget,
        "identical control IDs retain distinct instance mappings");
    for (const auto& [asset,id]:std::vector<std::pair<const Asset*,std::string>>{{&first,firstInstance},{&second,secondInstance}}) {
        check(userEditObjectExposed(*plan,object(scene,runtime(scene,id,asset->stable.at("owner")))) &&
            userEditObjectExposed(*plan,object(scene,runtime(scene,id,asset->stable.at("slot")))) &&
            !userEditObjectExposed(*plan,object(scene,runtime(scene,id,asset->stable.at("excluded")))) &&
            !userEditObjectExposed(*plan,object(scene,runtime(scene,id,asset->stable.at("excludedSlot")))),
            "each verified instance evaluates its own stored object and Slot markers");
    }
    const auto row=[](const Json& model,const char* field)->const Json* {
        for (const auto& entry:model.at("rows")) if (entry.at("field")==field) return &entry;
        return nullptr;
    };
    const std::set<ObjectId> selection{firstTarget,secondTarget};
    const auto single=objectEditorModel(*plan,*accepted,{firstTarget});
    auto model=objectEditorModel(*plan,*accepted,selection);
    const auto* opacity=row(model,"rectangle.opacity");
    check(row(single,"name") && !row(model,"name") && row(model,"rectangle.color") && opacity &&
        opacity->at("mixed")==true && opacity->at("targets").size()==2,
        "one editor intersects public fields across assets and reports differing values as mixed");
    const auto original=accepted;
    auto invalid=evaluateUserEditBatch(*plan,*accepted,opacity->at("targets"),2.0,selection);
    check(FAILED(invalid.code) && invalid.objects.empty() && invalid.instances.empty() &&
        accepted==original && accepted->object(firstTarget)->basic.rectangle->opacity==0.25 &&
        accepted->object(secondTarget)->basic.rectangle->opacity==0.75,
        "out-of-range batch input rejects all targets without changing accepted state");
    auto incomplete=opacity->at("targets");incomplete.erase(incomplete.begin());
    check(FAILED(evaluateUserEditBatch(*plan,*accepted,incomplete,0.5,selection).code),
        "an incomplete cross-asset target set cannot bypass batch validation");
    auto patch=evaluateUserEditBatch(*plan,*accepted,opacity->at("targets"),0.5,selection);
    check(SUCCEEDED(patch.code) && patch.objects.size()==2 && patch.instances.size()==2,
        "one valid batch prepares both native objects and their independent pack overrides");
    for (const auto& [id,options]:patch.instances)
        accepted=accepted->patchObjectsAndOptions({},std::nullopt,id,options,scene.generation+1);
    accepted=accepted->patch(patch.objects,patch.sharedVariables,std::nullopt,scene.generation+1);
    check(accepted->object(firstTarget)->basic.rectangle->opacity==0.5 &&
        accepted->object(secondTarget)->basic.rectangle->opacity==0.5 &&
        accepted->instanceOptions(firstInstance)->at("controlOverrides").at("shared-opacity").at("defaultValue")==0.5 &&
        accepted->instanceOptions(secondInstance)->at("controlOverrides").at("shared-opacity").at("defaultValue")==0.5,
        "batch results preserve per-instance pack defaults");
    model=objectEditorModel(*plan,*accepted,selection);
    check(row(model,"rectangle.opacity") && row(model,"rectangle.opacity")->at("mixed")==false,
        "the shared editor removes mixed state after a cross-asset batch");
    const auto saved=accepted->materialize();const auto stateFile=profile/L"scene.bin";
    check(SUCCEEDED(saveProbeState(stateFile,saved)),"persist the accepted isolated pack snapshot through the native codec");
    const auto loaded=loadProbeState(stateFile);
    check(SUCCEEDED(loaded.code) && object(loaded.state,firstTarget).basic.rectangle->opacity==0.5 &&
        object(loaded.state,secondTarget).basic.rectangle->opacity==0.5 &&
        instance(loaded.state,firstInstance).at("controlOverrides")==instance(saved,firstInstance).at("controlOverrides") &&
        instance(loaded.state,secondInstance).at("controlOverrides")==instance(saved,secondInstance).at("controlOverrides"),
        "both objects and independent overrides survive a cold scene read");

    LibraryManager unsavedLibrary(root/L"unsaved-members");ProbeState unsaved;initializeSceneIdentity(unsaved);
    accept(unsavedLibrary,unsaved,{{"action","preset.saveEmpty"},{"name","No editable members"}});
    const auto emptyPack=unsavedLibrary.model().at("presets").back().at("id").get<std::string>();
    accept(unsavedLibrary,unsaved,{{"action","preset.apply"},{"id",emptyPack}});
    accept(unsavedLibrary,unsaved,{{"action","asset.importLocal"},{"path",profile_detail::utf8(first.archive.wstring())}});
    Json verifiedPack;(void)unsavedLibrary.hudSettingsLayout(unsaved,&verifiedPack);
    const auto binding=metadata(unsaved).at("presetBinding");
    check(verifiedPack.is_object() && binding.at("members").empty() && metadata(unsaved).at("instances").size()==1,
        "an added live instance does not silently join the saved pack binding");
    const auto unsavedPlan=unsavedLibrary.compileUserEditBindings(unsaved);
    check(unsavedPlan && unsavedPlan->editWorkspaceMembers.empty(),
        "only unsaved added exposures cannot enable pack edit mode");
}
void prepare(const fs::path& root) {
    check(!fs::exists(profile_detail::ioPath(root)),"setup never overwrites an existing fixture");
    fs::create_directories(profile_detail::ioPath(root));
    reportReady=true;
    LibraryManager library(root/L"authoring");ProbeState scene;initializeSceneIdentity(scene);
    constexpr ObjectId base=2001,source=9017,surface=30001,first=9101,second=9102;
    constexpr ObjectId target=30101,targetSecond=30102,item=41221,receiver=50021;
    auto add=[&](SceneObject value) {scene.nextObjectId=std::max(scene.nextObjectId,value.id+1);scene.objects.push_back(saveObject(value));};
    const auto neutral=importFixtureImage(root/L"authoring");
    auto owner=SceneObject::create(base);owner.name=L"Synthetic caption baseline";owner.basic.rectangle.emplace();
    owner.basic.image.emplace();owner.basic.image->path=neutral.first.path;
    owner.basic.image->width=owner.basic.rectangle->width;owner.basic.image->height=owner.basic.rectangle->height;add(owner);
    for (const auto groupId:{source,surface}) {
        auto group=SceneObject::createGroup(groupId);auto& grid=*group.custom.objectGroup;
        grid.countX=2;grid.countY=1;grid.cellWidth=grid.cellHeight=60;
        const auto firstId=groupId==source?first:target,secondId=groupId==source?second:targetSecond;
        grid.templateId=firstId;grid.cells[SlotGridCell{0,0}]=firstId;grid.cells[SlotGridCell{1,0}]=secondId;
        if (groupId==surface) group.custom.slotPresentation=SlotPresentationComponent{source,true,1.25};
        add(group);scene.links.push_back({base,groupId});
        for (const auto slotId:{firstId,secondId}) {
            auto slot=SceneObject::createSlot(slotId);slot.basic.hoverSend=HoverSendComponent{{receiver}};
            slot.custom.slot->cell=SlotGridCell{slotId==firstId?0u:1u,0};add(slot);scene.links.push_back({groupId,slotId});
        }
    }
    auto content=SceneObject::createItem(item);content.name=L"Synthetic item";content.basic.rectangle.emplace();
    setObjectSize(content,30,30);add(content);scene.links.push_back({first,item});
    auto hover=SceneObject::create(receiver);hover.basic.rectangle.emplace();
    hover.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::Fixed};
    add(hover);scene.links.push_back({base,receiver});scene.selectedId=base;
    check(SUCCEEDED(prepareSceneCandidate(scene)),"prepare actual synthetic component scene");
    unsigned sequence{};
    auto accept=[&](LibraryManager& manager,ProbeState& current,const char* stage,Json command,std::vector<ObjectId> selected={}) {
        command["requestId"]="fixture-authoring-"+std::to_string(++sequence);
        command["sceneId"]=current.sceneId;command["expectedGeneration"]=current.generation;
        activeOperation={{"stage",stage},{"request",command},{"selection",selected}};
        const auto result=manager.execute(command,current,selected);
        recordResult(stage,command,result,{{"selection",selected}});
        check(SUCCEEDED(result.code),"actual authoring operation succeeds");
        if (result.scene) {current=*result.scene;++current.generation;}return result;
    };
    accept(library,scene,"save synthetic selection",{{"action","asset.saveSelection"},{"name","Unrelated synthetic asset"}},{base});
    auto entry=metadata(scene).at("instances").at(0);const auto asset=entry.at("assetId").get<std::string>();
    const auto firstInstance=entry.at("id").get<std::string>();
    const auto firstRevision=entry.at("revision").get<unsigned>();
    const auto firstDev=entry.at("devRevision").get<std::string>(),firstHash=entry.at("hash").get<std::string>();
    auto stable=[&](ObjectId id) {for(const auto& e:entry.at("elements").items()) if(stateUnsigned(e.value())==id)return stateUnsigned(e.key());throw std::runtime_error("stable fixture ID missing");};
    Json roles=Json::object();for(const auto& pair:std::vector<std::pair<const char*,ObjectId>>{
        {"owner",base},{"source",source},{"surface",surface},{"sourceSlot",first},{"targetSlot",target},{"item",item},{"receiver",receiver}})roles[pair.first]=stable(pair.second);
    accept(library,scene,"open exact saved asset workspace",{{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    const auto workspace=library.studioWorkspaceModel(scene);
    check(workspace.at("kind")=="asset"&&workspace.at("id")==asset&&workspace.at("baseDevRevision")==firstDev,
        "native open establishes the exact saved asset workspace");
    check(metadata(scene).at("instances").size()==1,"asset workspace contains only the synthetic asset instance");
    entry=metadata(scene).at("instances").at(0);const auto editingInstance=entry.at("id").get<std::string>();
    check(entry.at("assetId")==asset&&entry.at("devRevision")==firstDev&&entry.at("hash")==firstHash,
        "opened workspace retains the original exact asset tuple");
    const auto editingOwner=runtime(scene,editingInstance,stateUnsigned(roles.at("owner")));
    check(editingInstance!=firstInstance&&editingOwner!=base&&object(scene,editingOwner).name==L"Synthetic caption baseline",
        "native workspace open remaps the instance and stable roles to fresh runtime IDs");
    const Json controls=Json::array({
        {{"id",nameControl},{"field","name"},{"kind","text"},{"label","Synthetic caption"},{"target",{{"objectId",roles.at("owner")}}}},
        {{"id",linkControl},{"field","slotPresentation.sourceEnabled"},{"kind","boolean"},{"label","Synthetic slot link"},{"target",{{"objectId",roles.at("surface")}}}}});
    accept(library,scene,"save synthetic asset controls revision",{{"action","asset.saveRevision"},{"id",asset},
        {"instanceId",editingInstance},{"userControls",controls}},{editingOwner});
    entry=instance(scene,editingInstance);
    check(entry.at("revision").get<unsigned>()==firstRevision+1&&entry.at("devRevision")=="r1.dev."+std::to_string(firstRevision+1)&&
        entry.at("hash")!=firstHash,"native control authoring publishes a new immutable exact asset tuple");
    const Json assetPin={{"assetId",asset},{"devRevision",entry.at("devRevision")},{"hash",entry.at("hash")}};
    const auto assetFile=root/L"synthetic-asset.hudasset";
    const auto assetExport=accept(library,scene,"export exact revised synthetic asset",{{"action","asset.exportLocal"},{"id",asset},
        {"devRevision",assetPin.at("devRevision")},{"path",profile_detail::utf8(assetFile.wstring())}});
    bool exactAssetExport=false;
    for (const auto& diagnostic:assetExport.diagnostics) if(diagnostic.value("kind",std::string{})=="asset-export")
        exactAssetExport=diagnostic.at("assetId")==assetPin.at("assetId")&&diagnostic.at("devRevision")==assetPin.at("devRevision")&&diagnostic.at("hash")==assetPin.at("hash");
    check(exactAssetExport,"native asset exporter reports the exact revised pin");

    // A fresh pack-authoring profile uses the supported unsaved-pack path; the
    // asset workspace is never reset or impersonated by editing its metadata.
    LibraryManager packLibrary(root/L"pack-authoring");ProbeState packScene;initializeSceneIdentity(packScene);
    check(packLibrary.studioWorkspaceModel(packScene).at("kind")=="unsaved-preset","fresh native pack workspace is initially unsaved");
    accept(packLibrary,packScene,"import revised asset into pack workspace",{{"action","asset.importLocal"},{"path",profile_detail::utf8(assetFile.wstring())}});
    check(metadata(packScene).at("instances").size()==1,"native import places one synthetic asset in the pack workspace");
    const auto packEntry=metadata(packScene).at("instances").at(0);const auto placed=packEntry.at("id").get<std::string>();
    check(packEntry.at("assetId")==assetPin.at("assetId")&&packEntry.at("devRevision")==assetPin.at("devRevision")&&packEntry.at("hash")==assetPin.at("hash"),
        "pack workspace consumes exactly the newly exported asset pin");
    for (const auto& role:roles.items()) (void)object(packScene,runtime(packScene,placed,stateUnsigned(role.value())));
    accept(packLibrary,packScene,"save exact-pin synthetic pack",{{"action","preset.save"},{"name","Unrelated synthetic pack"},{"layoutMode","current"},
        {"instanceIds",Json::array({placed})},{"assetPins",Json::array({assetPin})}});
    const auto pack=packLibrary.model().at("presets").back().at("id").get<std::string>();
    const auto exported=accept(packLibrary,packScene,"export synthetic exact-pin bundle",{{"action","preset.exportBundle"},{"id",pack},
        {"path",profile_detail::utf8((root/L"synthetic-bundle").wstring())}});
    Json envelope;for(const auto& diagnostic:exported.diagnostics)if(diagnostic.value("kind",std::string{})=="bundle")envelope=diagnostic;
    check(envelope.is_object(),"native exporter returns synthetic exact-pin descriptor");
    check(envelope.at("preset").at("id")==pack&&envelope.at("assets").size()==1&&
        envelope.at("assets").at(0).at("assetId")==assetPin.at("assetId")&&
        envelope.at("assets").at(0).at("devRevision")==assetPin.at("devRevision")&&
        envelope.at("assets").at(0).at("hash")==assetPin.at("hash"),"native bundle descriptor preserves the revised synthetic pin");
    envelope.erase("kind");envelope["format"]="WallpaperHUD.Bundle";envelope["version"]=2;
    envelope["buildId"]="synthetic-"+newStateIdentity();write(root/L"synthetic-bundle"/L"bundle.json",envelope);
    write(root/L"fixture.json",{{"format","NativeUserLibraryFixture"},{"version",1},{"assetId",asset},{"assetPin",assetPin},
        {"assetRevision",entry.at("revision")},{"resource",neutral.second},{"roles",roles},
        {"bundle",profile_detail::utf8((root/L"synthetic-bundle"/L"bundle.json").wstring())}});
    check(SUCCEEDED(saveProbeState(root/L"authoring"/L"scene.bin",scene)),"save authoring setup through native codec");
    check(SUCCEEDED(saveProbeState(root/L"pack-authoring"/L"scene.bin",packScene)),"save pack-authoring setup through native codec");
}
#else
LibraryWorkResult next(LibraryService& service) {
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    while (std::chrono::steady_clock::now()<deadline) {
        if(auto result=service.take())return std::move(*result);
        if(service.stopped())throw std::runtime_error("fixture worker stopped before response");
        service.waitForResult(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("fixture worker response timeout");
}
void initialize(LibraryService& service) {
    const auto result=next(service);recordWorkResult("consumer initialization",result);check(result.terminal&&result.command.value("action",std::string{})=="app.initialize","real no-HWND service initializes");
    check(service.consume(result.requestId,result.internal),"consume actual initialization owner");
}
void run(const fs::path& root) {
    const auto fixture=Json::parse(bytes(root/L"fixture.json"));
    check(fixture.at("format")=="NativeUserLibraryFixture"&&fixture.at("version")==1,"use only prepared synthetic fixture");
    const auto bundle=profile_detail::path(fixture.at("bundle").get<std::string>());
    check(profile_detail::within(root,bundle),"synthetic bundle stays within fixture root");
    const auto profile=root/L"consumer",stateFile=profile/L"scene.bin";
    const auto versionDirectory=profile/L"library"/L"assets"/profile_detail::path(fixture.at("assetId").get<std::string>())/
        L"versions"/std::to_wstring(fixture.at("assetRevision").get<unsigned>());
    const auto runtimeImage=profile/L"images"/profile_detail::path(fixture.at("resource").at("runtimeFile").get<std::string>());
    const auto bundleDescriptor=Json::parse(bytes(bundle));
    check(!fs::exists(profile_detail::ioPath(profile)),"USER fixture never overwrites a prior consumer");
    fs::create_directories(profile_detail::ioPath(profile));reportReady=true;ProbeState current;initializeSceneIdentity(current);
    auto sentinel=SceneObject::create(71237);sentinel.basic.rectangle.emplace();current.objects={saveObject(sentinel)};
    current.nextObjectId=71238;current.selectedId=sentinel.id;
    check(SUCCEEDED(saveProbeState(stateFile,current)),"seed isolated USER scene using actual codec");
    auto service=std::make_unique<LibraryService>(nullptr,0,profile,stateFile);initialize(*service);
    auto stableFiles=[&] {
        std::map<fs::path,std::string> saved; saved.emplace(stateFile,bytes(stateFile));
        const auto catalogPath=profile/L"library"/L"catalog.json";
        if(fs::is_regular_file(profile_detail::ioPath(catalogPath))) saved.emplace(catalogPath,bytes(catalogPath));
        return saved;
    };
    unsigned sequence{};
    auto request=[&](Json command) {
        command["requestId"]="fixture-"+std::to_string(++sequence);
        if(!command.contains("sceneId"))command["sceneId"]=current.sceneId;
        if(!command.contains("expectedGeneration"))command["expectedGeneration"]=current.generation;
        activeOperation={{"stage","consumer submit"},{"request",command}};
        check(service->submit(command,current),"actual service admits fixture request");return command.at("requestId").get<std::string>();
    };
    auto invoke=[&](Json command,bool success=true,bool freshBundle=false) {
        const auto before=stableFiles();
        if(freshBundle)check(!fs::exists(profile_detail::ioPath(versionDirectory))&&!fs::exists(profile_detail::ioPath(runtimeImage)),
            "fresh bundle revision and runtime image are absent before submission");
        const auto id=request(std::move(command));auto result=next(*service);
        if(freshBundle) {
            recordWorkResult("fresh bundle first response",result,success);
            check(!result.terminal,"fresh bundle reaches prepared before any canonical publication");
        }
        if(!result.terminal) {
            recordWorkResult("consumer prepared",result,success);
            check(result.requestId==id&&result.phase=="prepared"&&!result.durable,"prepared belongs to request and is not durable");
            check(stableFiles()==before,"prepared candidate does not publish scene/catalog/restore bytes");
            if(freshBundle) {
                check(SUCCEEDED(result.result.code)&&result.result.scene.has_value(),"prepared fresh bundle has a native scene candidate");
                const auto candidateMetadata=metadata(*result.result.scene);const auto candidatePin=candidateMetadata.at("instances").at(0);
                check(candidateMetadata.at("instances").size()==1&&candidatePin.at("assetId")==fixture.at("assetPin").at("assetId")&&
                    candidatePin.at("devRevision")==fixture.at("assetPin").at("devRevision")&&candidatePin.at("hash")==fixture.at("assetPin").at("hash")&&
                    profile_detail::same(profile_detail::path(candidatePin.at("packagePath").get<std::string>()),versionDirectory),
                    "prepared plan consumes the exact staged pin with its canonical source identity");
                const auto ownerId=runtime(*result.result.scene,candidatePin.at("id").get<std::string>(),stateUnsigned(fixture.at("roles").at("owner")));
                const auto& image=object(*result.result.scene,ownerId).basic.image;
                check(image&&profile_detail::same(fs::path(image->path),runtimeImage)&&
                    !fs::exists(profile_detail::ioPath(versionDirectory))&&!fs::exists(profile_detail::ioPath(runtimeImage)),
                    "prepared source and resource closure exists while canonical revision and image remain unpublished");
                const auto decoded=result.images.find(image->path);
                check(decoded!=result.images.end()&&decoded->second&&profile_detail::same(fs::path(decoded->second->storagePath),runtimeImage),
                    "prepared image is owned by the result under its canonical runtime path");
                operationResults.push_back({{"stage","fresh bundle prepared source and image closure"},
                    {"assetPin",fixture.at("assetPin")},{"packagePath",candidatePin.at("packagePath")},
                    {"canonicalSourcePublished",fs::exists(profile_detail::ioPath(versionDirectory))},
                    {"canonicalImagePublished",fs::exists(profile_detail::ioPath(runtimeImage))},
                    {"decoded",{{"width",decoded->second->width},{"height",decoded->second->height},
                        {"bytes",decoded->second->decodedBytes()},{"path",profile_detail::utf8(decoded->second->storagePath)},
                        {"pixels",decoded->second->pixels}}}});
                checkFixtureImage(decoded->second,fixture.at("resource"),"prepared staged image preserves actual imported dimensions and pixels");
            }
            check(!service->ack("wrong-fixture-owner",S_OK)&&service->ack(id,S_OK),"only matching owner can acknowledge candidate");
            result=next(*service);
        }
        recordWorkResult("consumer terminal",result,success);
        check(result.terminal&&result.requestId==id&&(SUCCEEDED(result.result.code)==success),"native terminal matches request and expected status");
        if(success) {
            check(result.durable,"success is reported only after durable transaction");
            if(result.result.scene) {const auto disk=loadProbeState(stateFile);check(SUCCEEDED(disk.code)&&disk.found&&disk.state.generation==result.committedRevision,"native save visible before terminal consume");current=disk.state;}
        } else check(!result.durable&&stableFiles()==before,"rejection preserves durable scene/catalog/restore");
        check(service->consume(id),"terminal result is consumed once");return result;
    };
    for(const auto* action:{"asset.saveSelection","asset.script.add","studio.saveCurrent","scene.component"})
        invoke({{"action",action},{"name","forbidden authoring"},{"scriptId","forbidden"},{"path","scripts/forbidden.ascrt"}},false);
    invoke({{"action","app.applyBundledPreset"},{"path",profile_detail::utf8(bundle.wstring())}},true,true);
    const auto consumedPin=metadata(current).at("instances").at(0);
    const auto placed=consumedPin.at("id").get<std::string>();
    check(consumedPin.at("assetId")==fixture.at("assetPin").at("assetId")&&
        consumedPin.at("devRevision")==fixture.at("assetPin").at("devRevision")&&consumedPin.at("hash")==fixture.at("assetPin").at("hash"),
        "USER consumes the exact revised synthetic pin prepared through native authoring");
    const auto role=[&](const char* name){return runtime(current,placed,stateUnsigned(fixture.at("roles").at(name)));};
    unsigned coldSequence{};
    const auto coldCanonicalClosure=[&] {
        const auto& expected=fixture.at("resource");const auto before=stableFiles();
        const auto committedPin=instance(current,placed);const auto& committedImage=object(current,role("owner")).basic.image;
        check(profile_detail::same(profile_detail::path(committedPin.at("packagePath").get<std::string>()),versionDirectory)&&
            committedImage&&profile_detail::same(fs::path(committedImage->path),runtimeImage),
            "committed USER scene retains canonical source and image references");
        const auto manifest=Json::parse(bytes(versionDirectory/L"manifest.json"));
        check(manifest.at("version")==11&&manifest.at("assetId")==fixture.at("assetPin").at("assetId")&&
            manifest.at("devRevision")==fixture.at("assetPin").at("devRevision")&&manifest.at("hash")==fixture.at("assetPin").at("hash"),
            "committed canonical source reopens with the exact v11 pin");
        check(!manifest.at("scripts").empty(),"committed canonical asset retains its declaration sources");
        for(const auto& script:manifest.at("scripts")) {
            const auto source=versionDirectory/profile_detail::path(script.at("path").get<std::string>());
            profile_detail::ordinaryPath(versionDirectory,source);
            const auto canonical=Json::parse(bytes(source)).dump();
            profile_detail::Digest digest;digest.add(canonical.data(),canonical.size());
            check(digest.finish()==script.at("sha256").get<std::string>(),"cold canonical declaration matches its logical manifest hash");
        }
        Json resource;
        for(const auto& entry:manifest.at("resources"))if(entry.value("kind",std::string{})=="image") {
            check(resource.is_null(),"synthetic asset contains exactly one packaged image");resource=entry;
        }
        check(resource.is_object()&&resource.at("runtimeFile")==expected.at("runtimeFile")&&resource.at("sha256")==expected.at("sha256"),
            "canonical source resource retains the actual completed image hash");
        const auto packagedImage=versionDirectory/profile_detail::path(resource.at("path").get<std::string>());
        profile_detail::ordinaryPath(versionDirectory,packagedImage);
        const auto packagedHash=profile_detail::hash(packagedImage),runtimeHash=profile_detail::hash(runtimeImage);
        const auto packagedBytes=fs::file_size(profile_detail::ioPath(packagedImage));
        operationResults.push_back({{"stage","canonical image container data"},{"expectedSha256",expected.at("sha256")},
            {"packagedSha256",packagedHash},{"runtimeSha256",runtimeHash},{"fileBytes",packagedBytes}});
        check(packagedHash==expected.at("sha256").get<std::string>()&&runtimeHash==expected.at("sha256").get<std::string>()&&
            packagedBytes==expected.at("fileBytes").get<std::uintmax_t>()&&bytes(packagedImage)==bytes(runtimeImage),
            "committed package and runtime image preserve the exact imported container bytes");
        const auto portable=loadProbeState(versionDirectory/L"scene.bin");
        operationResults.push_back({{"stage","cold canonical asset scene read"},{"hresult",static_cast<std::int32_t>(portable.code)},{"found",portable.found}});
        check(SUCCEEDED(portable.code)&&portable.found&&object(portable.state,stateUnsigned(fixture.at("roles").at("owner"))).basic.image&&
            fs::path(object(portable.state,stateUnsigned(fixture.at("roles").at("owner"))).basic.image->path)==profile_detail::path(resource.at("path").get<std::string>()),
            "cold native scene read retains the portable source resource reference");
        checkFixtureImage(loadFixtureImage(packagedImage.parent_path(),packagedImage,"cold canonical packaged image read"),expected,
            "cold native packaged image read preserves dimensions and decoded data");
        checkFixtureImage(loadFixtureImage(profile/L"images",runtimeImage,"cold canonical runtime image read"),expected,
            "cold native runtime image read preserves dimensions and decoded data");
        LibraryManager cold(profile);
        const Json command={{"action","preset.planApply"},{"id",bundleDescriptor.at("preset").at("id")},
            {"devRevision",bundleDescriptor.at("preset").at("devRevision")},{"sceneId",current.sceneId},{"expectedGeneration",current.generation},
            {"requestId","fixture-cold-plan-"+std::to_string(++coldSequence)}};
        activeOperation={{"stage","cold canonical exact-pin plan"},{"request",command}};
        const auto plan=cold.execute(command,current,{});recordResult("cold canonical exact-pin plan",command,plan);
        check(SUCCEEDED(plan.code)&&!plan.scene,"fresh native library can plan the committed exact pin without a scene mutation");
        const auto& summary=plan.diagnostics.at(0);
        check(summary.at("kind")=="preset-plan"&&summary.at("applicableInstances")==1&&summary.at("skippedInstances")==0&&
            summary.at("planToken").get<std::string>().size()==64,"cold canonical exact-pin plan remains fully applicable");
        check(stableFiles()==before,"cold canonical source and resource reads preserve scene catalog and restore bytes");
    };
    coldCanonicalClosure();
    {
        std::vector<SceneObject> objects;ObjectGraph links;
        for(const auto& saved:current.objects){objects.push_back(restoreObject(saved));links.add(saved.id);}
        for(const auto& edge:current.links)check(links.connect(edge.parent,edge.child),"synthetic bundle restores valid graph");
        check(SlotPresentationSystem::resolve(objects,links).sourceSlot(role("targetSlot"))==role("sourceSlot"),"real slot presentation resolves arbitrary linked surface and source IDs");
    }
    const auto originalLinks=current.links;
    auto controls=[&](const char* control,Json value){return Json{{"action","userEdit.set"},{"instanceId",placed},{"controlId",control},{"value",std::move(value)}};};
    invoke(controls(nameControl,"USER caption q71"));invoke(controls(linkControl,false));
    const auto personal=instance(current,placed).at("userOverrides");
    check(personal.at(nameControl)=="USER caption q71"&&personal.at(linkControl)==false,"arbitrary public IDs save only USER overrides");
    check(object(current,role("owner")).name==L"USER caption q71"&&!object(current,role("surface")).custom.slotPresentation->sourceEnabled&&current.links==originalLinks,"native control values preserve Item and Slot graph");
    std::vector<SceneObject> live;ObjectGraph graph;TransformMap locals;std::map<ObjectId,std::size_t> indices;
    for(const auto& saved:current.objects){indices[saved.id]=live.size();live.push_back(restoreObject(saved));graph.add(saved.id);locals.emplace(saved.id,live.back().object);}
    for(const auto& link:current.links)check(graph.connect(link.parent,link.child),"restored fixture graph connects");
    check(!SlotPresentationSystem::resolve(live,graph).sourceSlot(role("targetSlot")),"real slot presentation observes disabled public link");
    check(!normalizeHoverCallReferences(live)&&object(current,role("sourceSlot")).basic.hoverSend->targetIds==std::vector<ObjectId>{role("receiver")},"native hover references retain arbitrary remapped receiver ID");
    const auto world=resolveTransforms(graph,locals);check(bool(world),"actual transform resolution succeeds");
    ItemDragState origin;origin.item=role("item");origin.parent=origin.slot=role("sourceSlot");origin.local=live.at(indices.at(origin.item)).object;origin.world=world->at(origin.item);
    const auto transfer=ItemManager::planItemTransfer(live,graph,indices,*world,origin,role("targetSlot"),origin.world);
    check(transfer&&transfer->graph.parent(origin.item)==role("targetSlot")&&graph.parent(origin.item)==role("sourceSlot"),"actual Item planner preserves stored graph while planning arbitrary-ID transfer");
    invoke(controls(linkControl,"wrong type"),false);invoke(controls("undeclared-public-id",true),false);
    auto stale=controls(nameControl,"stale");stale["expectedGeneration"]=current.generation-1;invoke(stale,false);
    const auto beforeBundleReplay=bytes(stateFile);invoke({{"action","app.applyBundledPreset"},{"path",profile_detail::utf8(bundle.wstring())}});
    check(bytes(stateFile)==beforeBundleReplay&&instance(current,placed).at("userOverrides")==personal,"same synthetic bundle preserves saved USER changes");
    coldCanonicalClosure();
    auto changed=Json::parse(bytes(bundle));changed["fixtureChangedBytes"]=true;
    const auto altered=root/L"altered-synthetic"/L"bundle.json";write(altered,changed);
    invoke({{"action","app.applyBundledPreset"},{"path",profile_detail::utf8(altered.wstring())}},false);
    const auto stable=bytes(stateFile),catalog=bytes(profile/L"library"/L"catalog.json");
    auto rejectedId=request(controls(nameControl,"consumer rejects"));auto prepared=next(*service);
    recordWorkResult("consumer acknowledgement prepared",prepared,false);
    check(!prepared.terminal&&service->ack(rejectedId,E_FAIL),"real consumer can reject prepared control candidate");
    auto rejected=next(*service);recordWorkResult("consumer acknowledgement rejection",rejected,false);check(rejected.terminal&&FAILED(rejected.result.code)&&!rejected.durable&&bytes(stateFile)==stable,"consumer rejection preserves actual USER scene");service->consume(rejectedId);
    const auto lockedId=request(controls(nameControl,"commit blocked"));prepared=next(*service);
    recordWorkResult("consumer commit prepared",prepared,false);check(!prepared.terminal,"prepare actual commit failure candidate");
    struct Handle {HANDLE value;~Handle(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}};
    {
        Handle hold{CreateFileW(profile_detail::ioPath(stateFile).c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
        check(hold.value!=INVALID_HANDLE_VALUE&&service->ack(lockedId,S_OK),"hold only fixture scene during commit");
        rejected=next(*service);
    }
    recordWorkResult("consumer commit failure",rejected,false);
    check(rejected.terminal&&FAILED(rejected.result.code)&&rejected.rollback&&!rejected.durable&&bytes(stateFile)==stable&&bytes(profile/L"library"/L"catalog.json")==catalog,"real commit failure rolls back scene and catalog together");service->consume(lockedId);
    const auto stopId=request(controls(nameControl,"stop while prepared"));prepared=next(*service);
    recordWorkResult("consumer shutdown prepared",prepared,false);
    check(!prepared.terminal&&prepared.requestId==stopId,"worker shutdown starts with outstanding prepared owner");service.reset();
    check(bytes(stateFile)==stable&&bytes(profile/L"library"/L"catalog.json")==catalog,"actual worker stop rolls back unacknowledged transaction");
    const auto disk=loadProbeState(stateFile);check(SUCCEEDED(disk.code)&&instance(disk.state,placed).at("userOverrides")==personal,"personal values survive native save and worker restart boundary");
    service=std::make_unique<LibraryService>(nullptr,0,profile,stateFile);initialize(*service);current=disk.state;
    const auto model=invoke(controls(linkControl,true)).model.at("userEdit");
    check(!model.at("instances").empty()&&object(current,role("surface")).custom.slotPresentation->sourceEnabled,"restarted USER consumer resolves actual public controls");service.reset();
}
#endif
}

int wmain(int argc,wchar_t** argv) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);fs::path root;int code=1;
    try {
        if(argc!=3||FAILED(com))throw std::runtime_error("usage: --prepare|--run|--interactive-bindings|--pack-editor-bindings <absolute out/ns/.../native-user-library-*>");
        root=isolatedRoot(argv[2]);
        if (std::wstring_view(argv[1])==L"--interactive-bindings") interactiveBindings(root);
        else {
#if HUD_USER_BUILD
        if(std::wstring_view(argv[1])!=L"--run")throw std::runtime_error("USER fixture requires --run");run(root);
#else
        if(std::wstring_view(argv[1])==L"--pack-editor-bindings") packEditorBindings(root);
        else if(std::wstring_view(argv[1])==L"--prepare") prepare(root);
        else throw std::runtime_error("AUTHORING fixture requires --prepare or --pack-editor-bindings");
#endif
        }
        code=0;
    } catch(const std::exception& error) {findings.push_back({{"passed",false},{"exception",error.what()}});}
      catch(HRESULT error) {findings.push_back({{"passed",false},{"hresult",static_cast<std::int32_t>(error)}});}
      catch(...) {findings.push_back({{"passed",false},{"exception","unknown native failure"}});}
    if(code!=0)std::cerr<<Json{{"stage","fixture exception"},{"operation",activeOperation},
        {"failure",findings.empty()?Json::object():findings.back()},
        {"lastResult",operationResults.empty()?Json::object():operationResults.back()}}.dump()<<'\n';
    if(reportReady&&!root.empty()&&fs::exists(profile_detail::ioPath(root)))try {write(root/(HUD_USER_BUILD?L"user-report.json":L"setup-report.json"),
        {{"provider",HUD_USER_BUILD},{"passed",code==0},{"checks",findings},{"operationResults",operationResults}});}catch(...){code=1;}
    std::cout<<Json{{"provider",HUD_USER_BUILD},{"passed",code==0},{"checkCount",findings.size()}}.dump()<<'\n';
    if(SUCCEEDED(com))CoUninitialize();return code;
}
