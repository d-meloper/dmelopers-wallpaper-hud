#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/asset_script_state.hpp"
#include "native/domains/scene/object_action.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/image.hpp"
#include "native_probe_host.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

// Synthetic v3 API regression, not a copy of the current Sponge profile.
// Uses only the real typed native editor through an isolated hidden host.
// No desktop discovery, UI messages, focus, keyboard or pointer injection.
namespace {
using namespace hud;
using Json=nlohmann::json;
namespace fs=std::filesystem;
unsigned checks{};
const std::set<ObjectId> removed{10,11,12};

void require(bool value,const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}
std::vector<char> bytes(const fs::path& path) {
    std::ifstream input(path,std::ios::binary);
    require(bool(input),"read isolated file");
    std::vector<char> result{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
    require(!input.bad(),"read complete isolated file");
    return result;
}
std::vector<unsigned char> encoded(const ProbeState& state) {
    std::vector<unsigned char> result;
    require(SUCCEEDED(encodeProbeState(state,result)),"encode native snapshot for exact comparison");
    return result;
}
std::vector<unsigned char> normalizedSceneBytes(ProbeState state) {
    state.generation=0;
    return encoded(state);
}
const SavedObject& object(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
    if (found==scene.objects.end()) throw std::runtime_error("required fixture object missing");
    return *found;
}
bool contains(const ProbeState& scene,ObjectId id) {
    return std::any_of(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
}
const Json& script(const Json& workspace,const std::string& id) {
    for (const auto& value:workspace.at("scripts")) if (value.at("id")==id) return value;
    throw std::runtime_error("required fixture script missing");
}
Json instance(const ProbeState& scene) {
    const auto metadata=Json::parse(scene.libraryMetadata);
    require(metadata.at("instances").size()==1,"partial deletion retains exactly one owning instance");
    return metadata.at("instances").at(0);
}
std::set<ObjectId> tombstones(const ProbeState& scene) {
    std::set<ObjectId> result;
    const auto metadata=instance(scene);
    for (const auto& value:metadata.at("tombstones"))
        require(result.insert(stateUnsigned(value)).second,"stable tombstones remain unique");
    return result;
}
Json history(const probe_test::NativeProbeHost& host) {
    const auto actual=host.interactiveStatus();
    Json result=Json::object();
    // These are actual host diagnostics. Loader generations/cache identities
    // are not exposed by NativeProbeHost, so this fixture makes no such claim.
    for (const auto* key:{"acceptedGeneration","durableGeneration","dirty","inFlight","error","conflict",
            "barrier","undoCount","redoCount","unpreparedText","streamCount","busy"}) result[key]=actual.at(key);
    return result;
}
bool strictlyWithin(const fs::path& parent,const fs::path& child) {
    const auto base=parent.wstring(),candidate=child.wstring();
    return candidate.size()>base.size() &&
        CompareStringOrdinal(candidate.data(),static_cast<int>(base.size()),base.data(),static_cast<int>(base.size()),TRUE)==CSTR_EQUAL &&
        (candidate[base.size()]==L'\\' || candidate[base.size()]==L'/');
}
void rejectReparsePoints(const fs::path& path) {
    auto current=path.root_path();
    for (const auto& part:path.relative_path()) {
        current/=part;
        const auto attributes=GetFileAttributesW(current.c_str());
        if (attributes==INVALID_FILE_ATTRIBUTES) {
            const auto error=GetLastError();
            require(error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND,"inspect isolated path attributes");
            return;
        }
        require(!(attributes&FILE_ATTRIBUTE_REPARSE_POINT),"fixture paths cannot traverse reparse points");
    }
}
fs::path checkoutRoot() {
    std::wstring path(512,L'\0');
    for (;;) {
        const auto size=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
        require(size!=0,"read fixture executable location");
        if (size<path.size()) {path.resize(size);break;}
        require(path.size()<32768,"fixture executable location is bounded");
        path.resize(path.size()*2);
    }
    auto root=fs::path(path).parent_path();
    while (!fs::exists(root/L"CMakeLists.txt")) {
        const auto parent=root.parent_path();
        require(parent!=root,"fixture executable stays under its source provider");
        root=parent;
    }
    return fs::weakly_canonical(root);
}
fs::path admittedRoot(const fs::path& supplied) {
    require(supplied.is_absolute(),"an explicit absolute task-owned isolation root is required");
    const auto checkout=checkoutRoot();
    const auto allowed=checkout/L"out"/L"ns"/L"object-deletion";
    rejectReparsePoints(allowed.lexically_normal());
    rejectReparsePoints(supplied.lexically_normal());
    const auto selected=fs::weakly_canonical(supplied),base=fs::weakly_canonical(allowed);
    require(strictlyWithin(checkout,base) && strictlyWithin(base,selected),"all profiles stay within the dedicated ignored object-deletion directory");
    const auto run=selected/(L"native-delete-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64()));
    require(!fs::exists(run),"native deletion run directory must be fresh");
    fs::create_directories(run);
    return run;
}
void bitmap(const fs::path& path) {
    BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{};info.biSize=sizeof(info);info.biWidth=info.biHeight=1;info.biPlanes=1;info.biBitCount=32;info.biCompression=BI_RGB;
    const DWORD pixel=0xff2288cc;
    std::ofstream output(path,std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file));output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    output.write(reinterpret_cast<const char*>(&pixel),sizeof(pixel));
    require(output.good(),"write synthetic isolated bitmap");
}
Json control(const char* id,ObjectId target) {
    return {{"id",id},{"field","active"},{"kind","boolean"},{"label",id},{"group","synthetic"},{"order",0},
        {"target",{{"objectId",target}}}};
}
constexpr std::uint32_t sharedHoverColor=0x224466,excludedHoverColor=0x335577;
Json hoverTarget(ObjectId id,const char* field="hoverFeedback.outlineColor") {
    return {{"objectId",id},{"field",field}};
}
void seed(const fs::path& root,const fs::path& state) {
    const auto image=root/L"synthetic-source.bmp";bitmap(image);
    ImageCache images(root/L"images");
    const auto managed=images.load(image.wstring());
    require(bool(managed),"import the synthetic image through the native cache");
    auto panel=SceneObject::createImage(10);panel.name=L"Synthetic inventory panel";panel.object={100,100,1};
    panel.basic.image->path=managed->storagePath;setObjectSize(panel,100,80);panel.basic.hoverReceive.emplace();
    auto child=SceneObject::create(11);child.name=L"Synthetic descendant control target";child.object={10,10,1};
    child.basic.rectangle=RectangleComponent{32,32,0x334455,0.75,false};setObjectSize(child,32,32);
    auto grandchild=SceneObject::create(12);grandchild.object={5,5,1};
    grandchild.basic.editExposure.emplace();
    auto sibling=SceneObject::create(13);sibling.object={300,250,1};
    auto peer=SceneObject::create(20);peer.object={400,250,1};peer.basic.hoverReceive.emplace();
    child.basic.hoverFeedback.emplace();
    grandchild.basic.hoverFeedback.emplace().outlineStyle.width=3.25;
    sibling.basic.hoverFeedback.emplace().outlineStyle.color=sharedHoverColor;
    peer.basic.hoverFeedback.emplace().outlineStyle.color=excludedHoverColor;
    auto action=SceneObject::create(21);action.basic.clickAction=makeObjectAction({10,ObjectActionMode::Disable});
    action.basic.clickAction->confirmBeforeRun=true;
    auto sender=SceneObject::create(22);sender.basic.hoverSend=HoverSendComponent{{10,20}};
    auto container=SceneObject::create(50);container.object={100,100,1};setObjectSize(container,108,90);
    container.basic.childSize=ChildSizeComponent{10,true,true,8,10};
    ProbeState scene;scene.sceneId=newStateIdentity();scene.generation=1;scene.nextObjectId=1000;scene.selectedId=10;
    // Seed the canonical asset-workspace header before checking exact no-op bytes.
    scene.settingsTab=2;
    scene.responsiveLayout=ResponsiveLayout{1920,1080};
    for (auto* value:{&panel,&child,&grandchild,&sibling,&peer,&action,&sender,&container}) {
        value->object.position=ObjectPosition::Normal;
        scene.objects.push_back(saveObject(*value));
    }
    scene.links={{50,10},{10,11},{11,12}};
    const Json scripts=Json::array({
        {{"id","inventory"},{"path","scripts/inventory.ascrt"},{"order",0u},{"objectIds",Json::array({10u,11u,12u,13u})},
            {"userControls",Json::array({control("descendant-visible",11),control("sibling-visible",13)})}},
        {{"id","other"},{"path","scripts/other.ascrt"},{"order",1u},{"objectIds",Json::array({20u})},
            {"userControls",Json::array({control("peer-visible",20)})}},
        {{"id","common"},{"path","scripts/common.ascrt"},{"order",2u},{"objectIds",Json::array({21u,22u,50u})},
            {"userControls",Json::array({control("unrelated-visible",50)})},
            {"commonOptions",Json::array({
                {{"id","hover-outline-color"},{"kind","color"},{"defaultValue",sharedHoverColor},
                    {"targets",Json::array({hoverTarget(11),hoverTarget(13),hoverTarget(20)})},
                    {"excludedTargets",Json::array({hoverTarget(11),hoverTarget(20)})}},
                {{"id","hover-outline-width"},{"kind","number"},{"defaultValue",3.25},
                    {"targets",Json::array({hoverTarget(12,"hoverFeedback.outlineWidth")})}}
            })}},
        {{"id","component"},{"path","scripts/component.ascrt"},{"order",3u},{"objectIds",Json::array()},
            {"userControls",Json::array()},
            {"componentControls",Json::array({{{"id","rectangle-opacity"},{"component","rectangle"},{"field","rectangle.opacity"},
                {"kind","number"},{"label","unrelated template"},{"group","synthetic"},{"order",0},{"min",0.0},{"max",1.0},{"step",0.1}}})}}
    });
    // Register a real installed package so the durable scene writer can
    // resolve its exact resources. Distinct stable IDs exercise the ownership
    // map and tombstones used by the deletion assertions.
    const std::map<ObjectId,ObjectId> stableIds{{50,3},{10,5},{11,6},{12,7},{13,8},{20,45},{21,100},{22,101}};
    auto packageScene=scene;
    std::vector<ObjectId> selection;
    for (auto& object:packageScene.objects) {
        object.id=stableIds.at(object.id);
        selection.push_back(object.id);
        if (object.basic.childSize) object.basic.childSize->childId=stableIds.at(object.basic.childSize->childId);
        if (auto& hover=object.basic.hoverSend)
            for (auto& target:hover->targetIds) target=stableIds.at(target);
        if (object.basic.clickAction) remapObjectAction(*object.basic.clickAction,stableIds,false);
    }
    for (auto& link:packageScene.links) {
        link.parent=stableIds.at(link.parent);
        link.child=stableIds.at(link.child);
    }
    packageScene.selectedId=stableIds.at(packageScene.selectedId);
    require(SUCCEEDED(prepareSceneCandidate(packageScene)),"prepare the isolated stable asset scene");
    AssetLibrary library(root);
    const auto registered=library.execute({{"action","asset.saveSelection"},{"name","Synthetic deletion fixture"},
        {"assetScripts",asset_script::remapDescriptors(scripts,stableIds)}},packageScene,selection);
    if (FAILED(registered.code)) std::cerr<<"NATIVE_DELETION_PACKAGE_FAILURE "<<static_cast<std::int32_t>(registered.code)<<'\n';
    require(SUCCEEDED(registered.code) && registered.scene.has_value(),"register the real isolated deletion package");
    auto metadata=Json::parse(registered.scene->libraryMetadata);
    auto& owner=metadata.at("instances").at(0);
    const auto assetId=owner.at("assetId").get<std::string>();
    owner["nextStableId"]=500u;
    for (ObjectId id=16;id<=43;++id) owner["tombstones"].push_back(id);
    for (const auto& [runtime,stable]:stableIds) owner["elements"][std::to_string(stable)]=runtime;
    const auto baselineHash=owner.at("hash").get<std::string>();
    scene.libraryMetadata=metadata.dump();
    asset_script::writeWorkspace(scene,{{"version",asset_script::workspaceVersion()},{"assetId",assetId},{"scripts",scripts}});
    asset_script::validateWorkspace(scene,asset_script::readWorkspace(scene));
    require(SUCCEEDED(prepareSceneCandidate(scene)),"current scripted fixture passes real candidate preparation");
    const auto saved=saveProbeState(state,scene);
    if (FAILED(saved)) std::cerr<<"NATIVE_DELETION_SEED_FAILURE "<<static_cast<std::int32_t>(saved)<<'\n';
    require(SUCCEEDED(saved),"save isolated synthetic native scene");
    const auto catalogPath=root/L"library"/L"catalog.json";
    std::ifstream input(catalogPath,std::ios::binary);
    auto catalog=Json::parse(input);
    input.close();
    catalog["studioWorkspace"]={{"kind","asset"},{"id",assetId},{"name","Synthetic deletion fixture"},
        {"baseDevRevision","r1.dev.40"},{"baselineHash",baselineHash}};
    std::ofstream output(catalogPath,std::ios::binary);
    output<<catalog.dump(2);
    require(output.good(),"write isolated asset workspace catalog");
}
template<class T> ProjectEditResult edit(probe_test::NativeProbeHost& host,std::set<ObjectId> ids,T value,
    probe_test::EditEffect effect=probe_test::EditEffect::Changed,const std::string& owner={}) {
    const auto context=host.target(ids.size()==1?*ids.begin():0);
    const auto result=host.edit({std::move(ids),std::move(value),context,FieldEditIntent::Commit,owner},effect);
    require(SUCCEEDED(result.code),"typed native edit accepted");
    const auto completed=host.completion(result.receipt);
    require(SUCCEEDED(completed.code) && completed.phase==ProjectEditPhase::Applied && completed.durable &&
        completed.receipt.sameOwner(result.receipt) && completed.receipt.operation==result.receipt.operation &&
        completed.receipt.generation==result.receipt.generation,"exact typed native edit receipt becomes durable");
    const auto durable=host.scene(),accepted=host.acceptedScene();
    require(durable.sceneId==result.receipt.sceneId && durable.generation==result.receipt.generation &&
        accepted.generation==durable.generation,"accepted and persisted generations match the exact receipt");
    return result;
}
struct Refusal { ObjectId root,target;const wchar_t* script;const wchar_t* declaration;const char* kind; };
void expectRefusal(probe_test::NativeProbeHost& host,const fs::path& state,const Refusal& expected) {
    const auto persisted=bytes(state);
    const auto disk=encoded(host.scene()),live=encoded(host.liveScene()),accepted=encoded(host.acceptedScene());
    const auto owner=host.target(expected.root);
    const auto counts=history(host);
    const auto result=host.edit({{expected.root},ProjectRemoveObjects{},owner},probe_test::EditEffect::Unchanged);
    require(FAILED(result.code) && result.phase==ProjectEditPhase::Rejected && !result.durable,"referenced descendant deletion is rejected");
    require(result.message.find(expected.script)!=std::wstring::npos &&
        result.message.find(expected.declaration)!=std::wstring::npos &&
        result.message.find(L"#"+std::to_wstring(expected.target))!=std::wstring::npos,
        "rejection identifies the owning script, declaration kind/control ID and descendant runtime ID");
    const auto after=host.target(expected.root);
    require(owner.sameOwner(after) && owner.generation==after.generation,"refusal preserves exact native owner and generation");
    require(bytes(state)==persisted && encoded(host.scene())==disk && encoded(host.liveScene())==live &&
        encoded(host.acceptedScene())==accepted,"refusal preserves exact persisted, live and accepted scenes");
    require(history(host)==counts,"refusal preserves real history, save, generation and busy diagnostics");
    std::cout<<"NATIVE_DELETE_REFUSAL "<<Json{{"synthetic",true},{"kind",expected.kind},
        {"hresult",static_cast<std::int32_t>(result.code)},{"generation",after.generation},
        {"undoCount",counts.at("undoCount")},{"redoCount",counts.at("redoCount")}}.dump()<<'\n';
}
void checkDeleted(const ProbeState& before,const ProbeState& after,const char* scope) {
    require(after.objects.size()+removed.size()==before.objects.size(),"successful deletion removes exactly the selected subtree");
    for (const auto id:removed) require(!contains(after,id),"all descendants are absent after deletion");
    for (const auto id:{13u,20u,21u,22u,50u}) require(contains(after,id),"unrelated sibling and reference owners survive deletion");
    for (const auto& link:after.links) require(!removed.contains(link.parent) && !removed.contains(link.child),"no surviving edge points into removed subtree");
    require(object(after,13).transform==object(before,13).transform && object(after,20).transform==object(before,20).transform,
        "unrelated sibling transforms remain exact");
    const auto& action=object(after,21).basic.clickAction;
    std::cout<<"NATIVE_DELETE_ACTION "<<Json{{"scope",scope},{"present",action.has_value()},
        {"path",action?std::string(action->path.begin(),action->path.end()):std::string{}},
        {"confirm",action && action->confirmBeforeRun}}.dump()<<'\n';
    require(action && action->confirmBeforeRun && action->path==L"hud-object://off/missing" &&
        parseObjectAction(action->path)->mode==ObjectActionMode::Disable,"dangling object action becomes explicitly missing and retains confirmation/mode");
    require(object(after,22).basic.hoverSend && object(after,22).basic.hoverSend->targetIds==std::vector<ObjectId>{20},
        "hover cleanup removes only deleted targets");
    const auto& binding=object(after,50).basic.childSize;
    require(binding && binding->childId==0 && binding->widthEnabled && binding->heightEnabled &&
        binding->widthOffset==8 && binding->heightOffset==10 &&
        object(after,50).transform.width==object(before,50).transform.width &&
        object(after,50).transform.height==object(before,50).transform.height,"ChildSize detaches the deleted direct child and preserves the last parent size");
    const auto oldWorkspace=asset_script::readWorkspace(before),workspace=asset_script::readWorkspace(after);
    auto expectedInventory=script(oldWorkspace,"inventory");
    expectedInventory["objectIds"]=Json::array({13u});
    require(script(workspace,"inventory")==expectedInventory,"deletion changes inventory membership without pruning unrelated declarations");
    for (const auto* id:{"other","component"})
        require(script(workspace,id)==script(oldWorkspace,id),"other scripts, controls and component templates remain exact");
    auto expectedCommon=script(oldWorkspace,"common");
    auto& options=expectedCommon.at("commonOptions");
    options.at(0)["targets"]=Json::array({hoverTarget(13),hoverTarget(20)});
    options.at(0)["excludedTargets"]=Json::array({hoverTarget(20)});
    options.erase(1);
    require(script(workspace,"common")==expectedCommon,
        "deletion prunes only the retired option targets and exclusions, and drops a targetless declaration");
    const auto& shared=object(after,13).basic.hoverFeedback;
    const auto& excluded=object(after,20).basic.hoverFeedback;
    require(shared==object(before,13).basic.hoverFeedback && shared && shared->outlineStyle.color==sharedHoverColor &&
        excluded==object(before,20).basic.hoverFeedback && excluded && excluded->outlineStyle.color==excludedHoverColor,
        "deletion preserves the applied default and the surviving exception's custom color");
    require(after.nextObjectId==before.nextObjectId,"deletion preserves the object allocator highwater");
    auto expected=tombstones(before);expected.insert(5);expected.insert(6);expected.insert(7);
    require(tombstones(after)==expected,"partial deletion adds stable IDs and preserves earlier stable tombstones");
    const auto oldInstance=instance(before),current=instance(after);
    auto expectedElements=oldInstance.at("elements");
    for (const auto* stable:{"5","6","7"}) expectedElements.erase(stable);
    require(current.at("elements")==expectedElements && current.at("nextStableId")==oldInstance.at("nextStableId") &&
        current.at("devRevision")=="r1.dev.40",
        "stable/runtime mappings retire only deleted objects and keep fixed revision/highwaters");
    asset_script::validateWorkspace(after,workspace);
}
}

int wmain(int count,wchar_t** arguments) {
    if (count!=2) {std::cerr<<"usage: ObjectDeletionTests <absolute-checkout/out/ns/object-deletion/run-parent>\n";return 2;}
    if (!SetEnvironmentVariableW(L"DMH_SETTINGS_DEV_URL",L"")) return 2;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) return 2;
    try {
        const auto root=admittedRoot(fs::path(arguments[1])),state=root/L"state.bin";seed(root,state);
        probe_test::NativeProbeHost host;host.start(state,SW_HIDE,true);
        edit(host,{10},ProjectSetActive{object(host.scene(),10).transform.active},probe_test::EditEffect::Unchanged);
        const auto initialWorkspace=asset_script::readWorkspace(host.scene());
        expectRefusal(host,state,{10,11,L"inventory",L"descendant-visible","userControl"});
        expectRefusal(host,state,{20,20,L"other",L"peer-visible","userControl-other-script"});

        // Public controls still block deletion even when common options can be pruned.
        ProjectEditAssetScript controls;controls.operation=AssetScriptOperation::SetUserControls;controls.scriptId="inventory";
        controls.userControls=Json::array({control("sibling-visible",13)});edit(host,{},controls);
        require(script(asset_script::readWorkspace(host.scene()),"inventory").at("userControls").size()==1,
            "explicit native control edit clears only the selected descendant definition");
        require(object(host.scene(),12).basic.editExposure.has_value(),"exposure is owned by the descendant itself");

        const auto beforeCreate=host.scene();
        const auto fresh=beforeCreate.nextObjectId;
        edit(host,{},ProjectCreateObject{ComponentType::Rectangle,std::nullopt},probe_test::EditEffect::Changed,"other");
        const auto created=host.scene();
        require(created.objects.size()==beforeCreate.objects.size()+1 && object(created,fresh).basic.rectangle &&
            asset_script::objectOwner(asset_script::readWorkspace(created),fresh)=="other",
            "actual native creation assigns the requested file and fresh runtime ID");
        edit(host,{fresh},ProjectRemoveObjects{});
        const auto removedFresh=host.scene();
        require(!contains(removedFresh,fresh) && removedFresh.objects.size()==beforeCreate.objects.size() &&
            removedFresh.nextObjectId==created.nextObjectId && removedFresh.nextObjectId>beforeCreate.nextObjectId,
            "unreferenced native-created root deletes while a component exposure preserves allocator highwater");

        const auto before=host.scene();
        const auto counts=history(host);
        edit(host,{10},ProjectRemoveObjects{});
        const auto deleted=host.scene();checkDeleted(before,deleted,"durable");checkDeleted(before,host.acceptedScene(),"accepted");checkDeleted(before,host.liveScene(),"live");
        require(history(host).at("undoCount")==counts.at("undoCount").get<unsigned>()+1 && history(host).at("redoCount")==0,
            "one successful deletion creates exactly one undo entry");
        edit(host,{},ProjectUndo{});
        const auto undone=host.scene();
        require(normalizedSceneBytes(undone)==normalizedSceneBytes(before),"Undo restores exact subtree, edges, references and metadata at a fresh generation");
        require(history(host).at("undoCount")==counts.at("undoCount") && history(host).at("redoCount")==1,
            "Undo moves one actual history cursor without adding a new edit");
        edit(host,{},ProjectRedo{});
        const auto redone=host.scene();checkDeleted(before,redone,"redone");
        require(normalizedSceneBytes(redone)==normalizedSceneBytes(deleted),"Redo restores the same deletion and reference cleanup at a fresh generation");
        const auto lastBytes=bytes(state);
        require(host.close() && host.waitStopped(1),"isolated native host closes normally and joins its workers");
        require(bytes(state)==lastBytes,"normal close preserves the settled durable scene bytes");
        const auto cold=loadProbeState(state);
        require(SUCCEEDED(cold.code) && cold.found && encoded(cold.state)==encoded(redone),"cold native codec read preserves exact durable deletion");

        probe_test::NativeProbeHost restarted;restarted.start(state,SW_HIDE,true);
        edit(restarted,{13},ProjectSetActive{object(redone,13).transform.active},probe_test::EditEffect::Unchanged);
        require(encoded(restarted.scene())==encoded(redone),"restarted isolated native host restores exact saved deletion");
        checkDeleted(before,restarted.liveScene(),"restarted-live");
        require(history(restarted).at("undoCount")==0 && history(restarted).at("redoCount")==0,"restart clears session-only Undo/Redo");
        require(script(initialWorkspace,"other")==script(asset_script::readWorkspace(restarted.scene()),"other"),
            "unrelated original public control survives declaration edits, deletion, history and restart");
        require(restarted.close() && restarted.waitStopped(1),"restarted isolated host closes normally and joins its workers");
        std::cout<<"PASS: "<<checks<<" synthetic v3 native deletion checks; typed API only; no visual/input or loader/cache identity claim\n";
        CoUninitialize();return 0;
    } catch (const std::exception& error) {std::cerr<<"FAIL after "<<checks<<" checks: "<<error.what()<<'\n';}
      catch (...) {std::cerr<<"FAIL after "<<checks<<" checks: native fixture exception\n";}
    CoUninitialize();return 1;
}
