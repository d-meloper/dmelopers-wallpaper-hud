#include "native/domains/assets/asset_script_edit.hpp"
#include "native/domains/scene/instance_selection.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include <iostream>

namespace {
using namespace hud;
using Json=nlohmann::json;
unsigned checks{},failures{};
void check(bool value,const char* name) {++checks;if (!value) {++failures;std::cerr<<"FAIL "<<name<<'\n';}}
template<class F> bool rejected(F&& body) {try {body();return false;} catch (...) {return true;}}
ProbeState fixture() {
    ProbeState scene;scene.sceneId="asset-script-edit-fixture";scene.nextObjectId=4;scene.selectedId=1;
    auto source=SceneObject::createGroup(1),surface=SceneObject::createGroup(2),hidden=SceneObject::create(3);
    surface.custom.slotPresentation=SlotPresentationComponent{1,false,1.0};
    source.basic.editExposure.emplace();
    hidden.object.active=false;hidden.basic.editExposure.emplace();
    hidden.disabledComponents.insert(ComponentType::EditExposure);
    scene.objects={saveObject(source),saveObject(surface),saveObject(hidden)};
    scene.libraryMetadata=Json{{"version",2},{"instances",Json::array({{{"id","instance-a"},{"assetId","fixture-asset"},
        {"revision",1},{"devRevision","r1.dev.1"},{"hash",std::string(64,'0')},{"elements",{{"1",1u},{"2",2u},{"3",3u}}},
        {"nextStableId",10u},{"tombstones",Json::array()}}})}}.dump();
    const Json option={{"id","inventory-hotbar-link"},{"label","핫바 연동"},{"target",{{"objectId",2u}}},
        {"field","slotPresentation.sourceEnabled"},{"kind","boolean"}};
    asset_script::writeWorkspace(scene,{{"version",asset_script::scriptFormatVersion},{"assetId","fixture-asset"},{"scripts",Json::array({
        {{"id","hotbar"},{"path","scripts/hotbar.ascrt"},{"order",0u},{"objectIds",Json::array({1u,3u})},
            {"userControls",Json::array()}},
        {{"id","inventory"},{"path","scripts/inventory.ascrt"},{"order",1u},{"objectIds",Json::array({2u})},
            {"userControls",Json::array({option})}}
    })}});
    return scene;
}
}
int main() {
    using namespace hud;
    auto scene=fixture();asset_script::validateEditableOptions(scene,asset_script::readWorkspace(scene));
    check(directEditExposure(scene.objects[0]) && !directEditExposure(scene.objects[1]) &&
        !directEditExposure(scene.objects[2]),"only an enabled marker exposes a direct object");
    check(slotItemEditExposure(scene.objects[1]) && !slotItemEditExposure(scene.objects[2]),
        "slot content can use an absent marker while a disabled marker blocks it");
    auto disabled=scene.objects[0];disabled.disabledComponents.insert(ComponentType::EditExposure);
    check(!directEditExposure(disabled) && !slotItemEditExposure(disabled),
        "a disabled marker denies direct and slot content editing without enabling selection ignore");
    const auto workspace=asset_script::readWorkspace(scene);
    check(workspace.at("scripts")[0].at("path")=="scripts/hotbar.ascrt" &&
        workspace.at("scripts")[1].at("path")=="scripts/inventory.ascrt","workspace retains original ascrt declaration paths");
    auto invalidSuffix=workspace;
    invalidSuffix["scripts"][0]["path"]="scripts/hotbar.json";
    check(rejected([&]{asset_script::validateWorkspace(scene,invalidSuffix);}) && asset_script::readWorkspace(scene)==workspace,
        "workspace validation rejects a JSON declaration path without changing the source");
    AssetScriptEdit rename;rename.operation=AssetScriptOperation::Rename;rename.scriptId="inventory";rename.path="scripts/인벤토리 😶.ascrt";
    const auto renamed=asset_script::editWorkspace(scene,rename);
    check(asset_script::descriptor(asset_script::readWorkspace(renamed),"inventory")->at("path")==rename.path,"Unicode rename preserves script identity");
    check(asset_script::readWorkspace(renamed).at("scripts")[1].at("userControls")==asset_script::readWorkspace(scene).at("scripts")[1].at("userControls"),"rename preserves option binding identity");
    auto legacyRename=rename;legacyRename.path="scripts/old-name.json";
    check(rejected([&]{asset_script::editWorkspace(scene,legacyRename);}) && asset_script::readWorkspace(scene)==workspace,
        "rename rejects a JSON suffix without changing the workspace");
    AssetScriptEdit newScript;newScript.operation=AssetScriptOperation::Add;newScript.scriptId="empty";newScript.path="scripts/empty.json";
    check(rejected([&]{asset_script::editWorkspace(scene,newScript);}) && asset_script::readWorkspace(scene)==workspace,
        "new file creation requires an ascrt path");
    newScript.path="scripts/empty.ascrt";
    check(asset_script::descriptor(asset_script::readWorkspace(asset_script::editWorkspace(scene,newScript)),"empty")->at("path")==newScript.path,
        "new ascrt file can be added to an existing workspace");
    for (const auto& paths:std::vector<std::pair<std::string,std::string>>{
        {"scripts/shared.ascrt","scripts/shared.ascrt"},
        {"scripts/Shared.ascrt","scripts/shared.ascrt"},
        {"scripts/\xC3\xA9.ascrt","scripts/e\xCC\x81.ascrt"}}) {
        auto collision=workspace;
        collision["scripts"][0]["path"]=paths.first;collision["scripts"][1]["path"]=paths.second;
        check(rejected([&]{asset_script::validateWorkspace(scene,collision);}) && asset_script::readWorkspace(scene)==workspace,
            "duplicate and Unicode-aliased paths reject without mutating the source");
    }
    std::string emojiDirectory;for (unsigned index=0;index<125;++index) emojiDirectory+="😶";
    const auto boundary="scripts/"+emojiDirectory+"/"+std::string(247,'a')+".ascrt";
    const auto tooLong="scripts/"+emojiDirectory+"/"+std::string(248,'a')+".ascrt";
    check(asset_script::wide(boundary).size()==512 && !rejected([&]{asset_script::pathKey(boundary);}) &&
        rejected([&]{asset_script::pathKey(tooLong);}),"UTF-16 path limit includes the ascrt suffix and counts emoji as two units");
    check(!rejected([&]{asset_script::pathKey("scripts/"+std::string(249,'a')+".ascrt");}) &&
        rejected([&]{asset_script::pathKey("scripts/"+std::string(250,'a')+".ascrt");}),
        "filename component limit includes the ascrt suffix");
    for (const auto& path:{"scripts/../outside.ascrt","scripts/NUL.ascrt","scripts/a\\b.ascrt","scripts/file.ascrt "})
        check(rejected([&]{asset_script::pathKey(path);}),"unsafe paths remain rejected");
    for (const auto* device:{"COM¹","COM²","COM³","LPT¹","LPT²","LPT³"}) {
        check(rejected([&]{asset_script::pathKey(std::string("scripts/")+device+".ascrt");}) &&
            rejected([&]{asset_script::pathKey(std::string("scripts/")+device+"/main.ascrt");}),
            "superscript Windows devices reject as files and directory components");
        auto reservedAdd=newScript;reservedAdd.path=std::string("scripts/")+device+".ascrt";
        auto reservedRename=rename;reservedRename.path=reservedAdd.path;
        check(rejected([&]{asset_script::editWorkspace(scene,reservedAdd);}) &&
            rejected([&]{asset_script::editWorkspace(scene,reservedRename);}) && asset_script::readWorkspace(scene)==workspace,
            "reserved device Add and Rename reject without changing the source workspace");
    }
    check(!rejected([&]{asset_script::pathKey("scripts/COM⁴.ascrt");}) &&
        !rejected([&]{asset_script::pathKey("scripts/COM¹-extra.ascrt");}),
        "ordinary Unicode near device names remains valid");
    AssetScriptEdit remove;remove.operation=AssetScriptOperation::Remove;remove.scriptId="inventory";
    check(rejected([&]{asset_script::editWorkspace(scene,remove);}),"nonempty script deletion rejected");
    AssetScriptEdit move;move.operation=AssetScriptOperation::Move;move.scriptId="hotbar";move.objects={2};
    const auto moved=asset_script::editWorkspace(scene,move);const auto movedWorkspace=asset_script::readWorkspace(moved);
    check(asset_script::objectOwner(movedWorkspace,2)=="hotbar" && movedWorkspace.at("scripts")[0].at("userControls").size()==1 &&
        movedWorkspace.at("scripts")[1].at("userControls").empty(),"membership move transfers option atomically");
    auto moveExposed=move;moveExposed.scriptId="inventory";moveExposed.objects={1};
    const auto movedExposed=asset_script::editWorkspace(scene,moveExposed);
    check(asset_script::objectOwner(asset_script::readWorkspace(movedExposed),1)=="inventory" &&
        directEditExposure(movedExposed.objects[0]),"script move preserves object-owned exposure");
    auto created=scene;created.objects.push_back(saveObject(SceneObject::create(4)));created.nextObjectId=5;
    check(rejected([&]{auto copy=created;asset_script::reconcileWorkspace(copy,&scene,"");}),"creation without explicit script rejected");
    asset_script::reconcileWorkspace(created,&scene,"inventory");
    const auto createdMetadata=Json::parse(created.libraryMetadata);
    check(createdMetadata.at("instances")[0].at("elements").at("10")==4 && createdMetadata.at("instances")[0].at("nextStableId")==11,
        "new object receives stable ID from monotonic highwater");
    check(asset_script::objectOwner(asset_script::readWorkspace(created),4)=="inventory","new object keeps explicit membership");
    auto cloned=scene;auto duplicate=scene.objects[0];duplicate.id=5;cloned.objects.push_back(duplicate);cloned.nextObjectId=6;
    asset_script::reconcileWorkspace(cloned,&scene,"inventory",{{5,"hotbar"}});
    check(asset_script::objectOwner(asset_script::readWorkspace(cloned),5)=="hotbar" &&
        asset_script::readWorkspace(cloned).at("scripts")[0].at("userControls").empty() &&
        directEditExposure(cloned.objects.back()),"clone keeps its source file and object marker without creating a field declaration");
    auto deleted=scene;std::erase_if(deleted.objects,[](const auto& object){return object.id==2;});
    check(rejected([&]{asset_script::reconcileWorkspace(deleted,&scene,"inventory");}),"deletion cannot silently prune exposed option");
    auto restored=scene;asset_script::retainHighwater(restored,created);
    check(Json::parse(restored.libraryMetadata).at("instances")[0].at("nextStableId")==11,"Undo-like restore retains highwater");
    std::vector<SceneObject> live;for (const auto& object:scene.objects) live.push_back(restoreObject(object));
    const auto members=instanceSelectionIds(scene.libraryMetadata,live,"instance-a");
    check(members==std::set<ObjectId>{1,2,3},"explicit membership includes inactive and edit-selection-ignore objects");
    auto missing=live;missing.pop_back();
    check(rejected([&]{instanceSelectionIds(scene.libraryMetadata,missing,"instance-a");}),"unexpected missing member rejects partial whole-instance selection");
    auto corrupt=Json::parse(scene.libraryMetadata);auto other=corrupt.at("instances")[0];other["id"]="instance-b";
    corrupt["instances"].push_back(other);
    check(rejected([&]{instanceSelectionIds(corrupt.dump(),live,"instance-a");}),"overlapping instance ownership rejected");
    ObjectGraph graph;graph.add(1);graph.add(2);graph.add(3);graph.connect(1,3);
    check(instanceTransformRoots(graph,members,[](ObjectId id){return id!=3;})==std::set<ObjectId>{1,2},"selected descendants inherit one root motion");
    check(rejected([&]{instanceTransformRoots(graph,members,[](ObjectId id){return id!=2;});}),"one locked root blocks whole-instance motion");
    graph.add(4);graph.connect(1,4);
    check(rejected([&]{instanceTransformRoots(graph,members,[](ObjectId){return true;});}),"foreign descendant blocks whole-instance motion");
    auto maximum=scene;auto extreme=asset_script::readWorkspace(maximum);
    extreme["scripts"][0]["order"]=(std::numeric_limits<unsigned>::max)();
    asset_script::writeWorkspace(maximum,extreme);
    AssetScriptEdit add;add.operation=AssetScriptOperation::Add;add.scriptId="extra";add.path="scripts/extra.ascrt";
    const auto unchanged=maximum.libraryMetadata;bool overflow=false;
    try {asset_script::editWorkspace(maximum,add);}
    catch (HRESULT code) {overflow=code==HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);}
    check(overflow && maximum.libraryMetadata==unchanged,"adding after maximum order rejects without prepending a file or changing the source");
    constexpr auto wireId=(std::uint64_t{1}<<63)+17;bool exactWireIds=false;
    try {
        const auto parsed=asset_script::commandEdit({{"action","asset.script.move"},{"scriptId","inventory"},
            {"objectIds",Json::array({std::to_string(wireId)})}});
        exactWireIds=parsed.objects==std::set<ObjectId>{wireId};
    } catch (...) {}
    check(exactWireIds,"script command preserves full-width decimal object wire IDs");
    check(rejected([&]{asset_script::commandEdit({{"action","asset.script.move"},{"scriptId","inventory"},
        {"objectIds",Json::array({1u,"1"})}});}),"script command rejects identities duplicated across numeric and string wire forms");
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
