#include <windows.h>
#include <objbase.h>
#include <bcrypt.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/domains/assets/asset_script_edit.hpp"
#include "native/profile_transaction.hpp"
#include "native/package_zip.hpp"
#include "native/domains/editor/scene_history.hpp"
#include "native/domains/scene/input_system.hpp"
#include "content/content_contract.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <functional>
#include <random>
#include <tuple>

namespace {
using namespace hud;
using Json=nlohmann::json;
using Path=std::filesystem::path;
void require(bool value,const std::string& message) { if (!value) throw std::runtime_error(message); }
std::string bytes(const Path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary); require(bool(input),"fixture read failed");
    return {std::istreambuf_iterator<char>(input),{}};
}
Json readJson(const Path& path) { return Json::parse(bytes(path)); }
void writeJson(const Path& path,const Json& value) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path,std::ios::binary|std::ios::trunc); output<<value.dump(2);
    require(bool(output),"fixture write failed");
}
std::string scriptSha256(const std::string& text) {
    BCRYPT_ALG_HANDLE algorithm{};std::array<unsigned char,32> digest{};
    require(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)>=0,"fixture SHA provider opens");
    const auto status=BCryptHash(algorithm,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),static_cast<ULONG>(text.size()),digest.data(),static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);require(status>=0,"fixture logical hash computes");
    constexpr char digits[]="0123456789abcdef";std::string hash;
    for (const auto value:digest) {hash+=digits[value>>4];hash+=digits[value&15];}
    return hash;
}
void resignScriptManifest(Json& manifest) {
    Json logical;for (const auto* key:{"scripts","layouts","runtime","resources","nextStableId"}) logical[key]=manifest.at(key);
    if (manifest.contains("objectOrder")) logical["objectOrder"]=manifest.at("objectOrder");
    manifest["hash"]=scriptSha256(logical.dump());
}
Json metadata(const ProbeState& scene) {
    return scene.libraryMetadata.empty()?Json{{"version",2},{"instances",Json::array()}}:
        Json::parse(scene.libraryMetadata);
}
Json instance(const ProbeState& scene,const std::string& id) {
    const auto info=metadata(scene);
    for (const auto& value:info.at("instances")) if (value.at("id")==id) return value;
    throw std::runtime_error("instance not found");
}
ObjectId runtime(const ProbeState& scene,const std::string& id,ObjectId stable) {
    return instance(scene,id).at("elements").at(std::to_string(stable)).get<ObjectId>();
}
SavedObject& object(ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
    require(found!=scene.objects.end(),"runtime object not found"); return *found;
}
const SavedObject& object(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
    require(found!=scene.objects.end(),"runtime object not found"); return *found;
}
const SlotComponent* slotComponent(const SavedObject& object) {
    return object.custom.slot?&*object.custom.slot:nullptr;
}
Object worldPose(const ProbeState& scene,ObjectId id) {
    ObjectGraph graph;TransformMap local;
    for (const auto& value:scene.objects) {
        require(graph.add(value.id),"world pose fixture duplicate ID");
        local.emplace(value.id,value.transform);
    }
    for (const auto& link:scene.links) require(graph.connect(link.parent,link.child),"world pose fixture invalid link");
    const auto world=resolveTransforms(graph,local);
    require(world && world->contains(id),"world pose fixture missing Item");
    return world->at(id);
}
bool exists(const ProbeState& scene,ObjectId id) {
    return std::any_of(scene.objects.begin(),scene.objects.end(),[=](const auto& value){return value.id==id;});
}
std::string encoded(const ProbeState& scene) {
    std::vector<unsigned char> result; require(SUCCEEDED(encodeProbeState(scene,result)),"fixture must encode");
    return {result.begin(),result.end()};
}
void prepare(ProbeState& scene) { require(SUCCEEDED(prepareSceneCandidate(scene)),"fixture normalization failed"); }
ObjectId attachItem(ProbeState& scene,ObjectId slot,const std::wstring& action) {
    const auto id=reserveObjectId(scene.nextObjectId);
    auto item=SceneObject::createItem(id);
    item.basic.clickAction=LaunchAction{action};
    scene.objects.push_back(saveObject(item));scene.links.push_back({slot,id});prepare(scene);
    return id;
}
void eraseObjects(ProbeState& scene,const std::set<ObjectId>& ids) {
    std::erase_if(scene.objects,[&](const auto& value){return ids.contains(value.id);});
    std::erase_if(scene.links,[&](const auto& value){return ids.contains(value.parent)||ids.contains(value.child);});
    if (ids.contains(scene.selectedId)) scene.selectedId=scene.objects.empty()?UINT64_MAX:scene.objects.front().id;
    reconcileSceneOwnership(scene,ids); prepare(scene);
}
struct Fixture {
    Path root;
    AssetLibrary library;
    ProbeState scene;
    Json events=Json::array();
    explicit Fixture(Path path):root(std::move(path)),library(root) { std::filesystem::create_directories(root); initializeSceneIdentity(scene); }
    ~Fixture() { try { writeJson(root/L"events.json",events); } catch (...) {} }
    LibraryResult raw(Json command,std::vector<ObjectId> selection={}) {
        auto result=library.execute(command,scene,selection);
        events.push_back({{"command",command},{"hresult",static_cast<std::int32_t>(result.code)},
            {"status",result.status},{"conflicts",result.conflicts},{"diagnostics",result.diagnostics},{"hasScene",result.scene.has_value()}});
        return result;
    }
    void accept(Json command,std::vector<ObjectId> selection={}) {
        auto result=raw(command,std::move(selection));
        require(SUCCEEDED(result.code),"command failed: "+command.value("action",std::string{})+" status="+result.status+" conflicts="+result.conflicts.dump());
        if (result.scene) { scene=std::move(*result.scene); ++scene.generation; }
    }
    std::pair<std::string,std::string> seed(bool group=false,unsigned columns=1) {
        scene.objects.clear(); scene.links.clear(); scene.libraryMetadata.clear();
        auto rootObject=(group?SceneObject::createGroup(10):SceneObject::create(10));
        rootObject.name=L"Root";
        if (group) {
            auto& config=*rootObject.custom.objectGroup;
            config.countX=columns;
            config.templateId=11;config.cells[{0,0}]=11;
        }
        scene.objects.push_back(saveObject(rootObject)); scene.selectedId=10;
        if (group) {
            auto cell=SceneObject::createSlot(11);cell.name=L"Template cell";
            cell.custom.slot->cell=SlotGridCell{0,0};
            scene.objects.push_back(saveObject(cell));scene.links.push_back({10,11});
        } else {
            auto child=SceneObject::createItem(20); child.name=L"Child";
            child.basic.clickAction=LaunchAction{L"fixture-default"};
            scene.objects.push_back(saveObject(child)); scene.links.push_back({10,20});
        }
        prepare(scene); accept({{"action","asset.saveSelection"},{"name","Fixture"}},{10});
        const auto id=library.model().at("assets").back().at("id").get<std::string>();
        const auto instanceId=metadata(scene).at("instances").back().at("id").get<std::string>();
        return {id,instanceId};
    }
    std::string add(const std::string& asset,unsigned revision=0,double x=200) {
        Json command{{"action","asset.add"},{"id",asset},{"x",x},{"y",50}}; if (revision) command["revision"]=revision;
        accept(command); return metadata(scene).at("instances").back().at("id").get<std::string>();
    }
    void saveRevision(const std::string& asset,const std::string& target) {
        accept({{"action","asset.saveRevision"},{"id",asset},{"instanceId",target}});
    }
    unsigned latest(const std::string& asset) const {
        const auto model=library.model();
        for (const auto& item:model.at("assets")) if (item.at("id")==asset) return item.at("latestRevision").get<unsigned>();
        throw std::runtime_error("asset absent");
    }
    Path package(const std::string& asset,unsigned revision) const {
        return root/L"library/assets"/profile_detail::path(asset)/L"versions"/std::to_wstring(revision);
    }
    Json hudPackCommand() const {
        const auto info=metadata(scene);
        Json pins=Json::array(),ids=Json::array();
        std::set<std::tuple<std::string,std::string,std::string>> seen;
        for (const auto& instance:info.at("instances")) {
            ids.push_back(instance.at("id"));
            const auto assetId=instance.at("assetId").get<std::string>();
            const auto devRevision=instance.at("devRevision").get<std::string>();
            const auto hash=instance.at("hash").get<std::string>();
            if (seen.emplace(assetId,devRevision,hash).second)
                pins.push_back({{"assetId",assetId},{"devRevision",devRevision},{"hash",hash}});
        }
        return {{"action","preset.save"},{"name","Snapshot"},{"layoutMode","current"},
            {"assetPins",pins},{"instanceIds",ids}};
    }
    std::string saveHudPack() {
        accept(hudPackCommand());
        return library.model().at("presets").back().at("id").get<std::string>();
    }
    Path hudPack(const std::string& id) const {
        const auto model=library.model();
        for (const auto& value:model.at("presets")) if (value.at("id")==id) return profile_detail::path(value.at("file").get<std::string>());
        throw std::runtime_error("preset absent");
    }
};

void imageFilterOverride(Fixture& f) {
    const auto [asset,source]=f.seed();
    const auto placed=f.add(asset);
    const auto placedChild=runtime(f.scene,placed,20);
    object(f.scene,placedChild).basic.image->filterMode=ImageFilterMode::Nearest;
    prepare(f.scene);
    object(f.scene,20).basic.image->animationSpeed=2.0;
    f.saveRevision(asset,source);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    require(object(f.scene,placedChild).basic.image &&
        object(f.scene,placedChild).basic.image->filterMode==ImageFilterMode::Nearest &&
        object(f.scene,placedChild).basic.image->animationSpeed==2.0,
        "local Nearest override must preserve upstream image metadata update");
    f.saveRevision(asset,placed);
    const auto manifest=readJson(f.package(asset,f.latest(asset))/L"manifest.json");
    const auto requirements=content::parseContract(manifest.at("contentContract")).requirements;
    require(std::find(requirements.requiredCapabilities.begin(),requirements.requiredCapabilities.end(),
        "image-filter-nearest")!=requirements.requiredCapabilities.end(),
        "Nearest content requires filter capability");
}

void nineSliceDensityOverride(Fixture& f) {
    const auto [asset,source]=f.seed();
    const auto originalManifest=readJson(f.package(asset,1)/L"manifest.json");
    const auto originalRequirements=content::parseContract(originalManifest.at("contentContract")).requirements;
    require(std::find(originalRequirements.requiredCapabilities.begin(),originalRequirements.requiredCapabilities.end(),
        "image-nine-slice")==originalRequirements.requiredCapabilities.end(),
        "default density must not add nine-slice capability to existing assets");
    const auto placed=f.add(asset);
    const auto placedChild=runtime(f.scene,placed,20);
    object(f.scene,placedChild).basic.image->nineSlice.borderDensity=0.5;
    prepare(f.scene);
    object(f.scene,20).basic.image->nineSlice.borderDensity=2.0;
    object(f.scene,20).basic.image->animationSpeed=2.0;
    f.saveRevision(asset,source);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    const auto& updated=object(f.scene,placedChild);
    require(updated.basic.image && updated.basic.image->nineSlice.borderDensity==0.5 &&
        updated.basic.image->animationSpeed==2.0,
        "local subunit density overrides upstream density while unrelated upstream metadata updates");
    f.saveRevision(asset,placed);
    const auto package=loadProbeState(f.package(asset,f.latest(asset))/L"scene.bin");
    require(SUCCEEDED(package.code) && object(package.state,20).basic.image &&
        object(package.state,20).basic.image->nineSlice.borderDensity==0.5,
        "asset revision persists merged subunit density");
    const auto manifest=readJson(f.package(asset,f.latest(asset))/L"manifest.json");
    const auto requirements=content::parseContract(manifest.at("contentContract")).requirements;
    require(std::find(requirements.requiredCapabilities.begin(),requirements.requiredCapabilities.end(),
        "image-nine-slice")!=requirements.requiredCapabilities.end(),
        "nondefault disabled density requires nine-slice capability");
}

std::pair<std::string,std::string> seedIndicatorBar(Fixture& f) {
    f.scene=ProbeState{};initializeSceneIdentity(f.scene);
    auto root=SceneObject::createGroup(10);
    root.name=L"Indicator bar";
    auto& grid=*root.slotGroup();grid.countX=grid.countY=1;
    grid.templateId=20;grid.cells[SlotGridCell{0,0}]=20;grid.cellWidth=grid.cellHeight=30;
    root.custom.indicatorBar.emplace();root.custom.indicatorBar->cells.push_back({20,21,22});
    auto cell=SceneObject::create(20);cell.name=L"Cell";setObjectSize(cell,30,30);
    auto empty=SceneObject::createImage(21);empty.name=L"Empty";setObjectSize(empty,30,30);
    auto filled=SceneObject::createImage(22);filled.name=L"Filled";setObjectSize(filled,30,30);
    for (const auto& value:{root,cell,empty,filled}) f.scene.objects.push_back(saveObject(value));
    f.scene.links={{10,20},{20,21},{20,22}};f.scene.selectedId=10;prepare(f.scene);
    f.accept({{"action","asset.saveSelection"},{"name","Indicator fixture"}},{10});
    return {f.library.model().at("assets").back().at("id").get<std::string>(),
        metadata(f.scene).at("instances").back().at("id").get<std::string>()};
}

void indicatorBarPreserveAndGrow(Fixture& f) {
    const auto [asset,source]=seedIndicatorBar(f);const auto placed=f.add(asset);
    const auto rootId=runtime(f.scene,placed,10);
    auto& placedRoot=object(f.scene,rootId);
    auto& bar=*placedRoot.custom.indicatorBar;
    bar.source=IndicatorBarSource::Disk;bar.valueMode=IndicatorBarValueMode::Remaining;
    placedRoot.transform.updateMs=1000;
    bar.direction=IndicatorBarDirection::RightToLeft;bar.drive=L"D:";bar.manualPercent=34.5;
    placedRoot.custom.objectGroup->countX=2;
    prepare(f.scene);
    const auto beforeBar=*object(f.scene,rootId).custom.indicatorBar;
    require(beforeBar.cells.size()==2,"fixture must grow bar to two managed cells");
    const auto newCell=beforeBar.cells[1];
    object(f.scene,10).name=L"Upstream revision";f.saveRevision(asset,source);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    const auto& updated=object(f.scene,rootId);
    require(updated.name==L"Upstream revision","upstream root name must still update");
    require(updated.custom.indicatorBar&&*updated.custom.indicatorBar==beforeBar,"preserve update must retain bar configuration and all managed IDs");
    require(updated.custom.objectGroup->countX==2&&exists(f.scene,newCell.cellId)&&
        exists(f.scene,newCell.emptyImageId)&&exists(f.scene,newCell.filledImageId),
        "preserve update must keep grown cell and both images");
    require(instance(f.scene,placed).at("elements").size()==4,"local grown cell must remain outside package ownership");
    prepare(f.scene);
}

void indicatorBarLocalIdConflict(Fixture& f) {
    const auto [asset,source]=seedIndicatorBar(f);const auto placed=f.add(asset);
    auto& group=*object(f.scene,runtime(f.scene,placed,10)).custom.objectGroup;
    group.countX=2;prepare(f.scene);
    const auto localCell=object(f.scene,runtime(f.scene,placed,10)).custom.indicatorBar->cells[1].cellId;
    // The next revision's stable namespace can independently reach a number
    // already used by a locally grown runtime cell.
    for (unsigned index=0;index<5;++index) {
        const auto id=reserveObjectId(f.scene.nextObjectId);
        f.scene.objects.push_back(saveObject(SceneObject::create(id)));
        f.scene.links.push_back({22,id});
    }
    prepare(f.scene);f.saveRevision(asset,source);
    const auto before=encoded(f.scene),catalog=bytes(f.root/L"library/catalog.json");
    const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    require(FAILED(result.code)&&result.status=="conflict"&&
        result.conflicts.dump().find("indicator-bar-local-id-conflict")!=std::string::npos,
        "colliding local bar ID must return a specific conflict");
    require(localCell!=0&&encoded(f.scene)==before&&bytes(f.root/L"library/catalog.json")==catalog,
        "collision must preserve the current scene and catalog");
}

void indicatorBarApplyLayoutWithLocalCells(Fixture& f) {
    const auto [asset,_]=seedIndicatorBar(f);const auto placed=f.add(asset);
    const auto rootId=runtime(f.scene,placed,10);
    auto& root=object(f.scene,rootId);
    auto& bar=*root.custom.indicatorBar;
    bar.manualPercent=62.5;bar.direction=IndicatorBarDirection::RightToLeft;
    root.custom.objectGroup->countX=2;
    prepare(f.scene);
    const auto before=*object(f.scene,rootId).custom.indicatorBar;
    object(f.scene,rootId).transform.scale=2;prepare(f.scene);
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",placed},{"layoutId","default"}});
    const auto& updated=object(f.scene,rootId);
    require(updated.custom.indicatorBar&&*updated.custom.indicatorBar==before,
        "layout application must retain locally grown bar cells and settings");
    require(updated.custom.objectGroup->countX==2&&updated.transform.scale==1,
        "layout application must update placement without discarding local grid");
    for (const auto& cell:before.cells)
        require(exists(f.scene,cell.cellId)&&exists(f.scene,cell.emptyImageId)&&exists(f.scene,cell.filledImageId),
            "layout application must keep each managed cell and image ID");
    prepare(f.scene);
}

void indicatorBarResetRemovesLocalCells(Fixture& f) {
    const auto [asset,_]=seedIndicatorBar(f);const auto placed=f.add(asset);
    const auto rootId=runtime(f.scene,placed,10);
    object(f.scene,rootId).custom.objectGroup->countX=2;
    prepare(f.scene);
    const auto removed=object(f.scene,rootId).custom.indicatorBar->cells[1];
    const auto userId=reserveObjectId(f.scene.nextObjectId);
    auto user=SceneObject::create(userId);user.name=L"Unrelated attachment";
    f.scene.objects.push_back(saveObject(user));f.scene.links.push_back({runtime(f.scene,placed,22),userId});
    prepare(f.scene);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","reset"}});
    const auto& root=object(f.scene,rootId);
    require(root.custom.indicatorBar&&root.custom.indicatorBar->cells.size()==1&&
        root.custom.objectGroup->countX==1,
        "reset update must restore the package bar structure");
    require(!exists(f.scene,removed.cellId)&&!exists(f.scene,removed.emptyImageId)&&!exists(f.scene,removed.filledImageId),
        "reset update must remove the locally grown managed subtree");
    require(exists(f.scene,userId)&&std::find(f.scene.links.begin(),f.scene.links.end(),
        ObjectLink{runtime(f.scene,placed,22),userId})!=f.scene.links.end(),
        "reset update must retain unrelated user attachment");
    prepare(f.scene);
}

void indicatorBarConcurrentStructureConflict(Fixture& f) {
    const auto [asset,source]=seedIndicatorBar(f);const auto placed=f.add(asset);
    object(f.scene,runtime(f.scene,placed,10)).custom.objectGroup->countX=2;
    prepare(f.scene);
    object(f.scene,10).custom.objectGroup->countX=3;
    prepare(f.scene);f.saveRevision(asset,source);
    const auto before=encoded(f.scene),catalog=bytes(f.root/L"library/catalog.json");
    const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    require(FAILED(result.code)&&result.status=="conflict"&&
        result.conflicts.dump().find("indicator-bar-local-id-conflict")!=std::string::npos,
        "concurrent local and upstream cell edits must return their specific ID conflict");
    require(encoded(f.scene)==before&&bytes(f.root/L"library/catalog.json")==catalog,
        "structure conflict must preserve the current scene and catalog");
}

void explicitTargets(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset);
    object(f.scene,runtime(f.scene,one,10)).name=L"Version2"; f.saveRevision(asset,one);
    const auto firstRoot=runtime(f.scene,one,10);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"revision",2}},{firstRoot});
    require(instance(f.scene,two).at("revision")==2,"explicit instanceId must override unrelated frozen selection");
    const auto before=encoded(f.scene),catalog=bytes(f.root/L"library/catalog.json");
    auto invalid=f.raw({{"action","asset.update"},{"id",asset},{"instanceId","absent"}},{firstRoot});
    require(FAILED(invalid.code)&&!invalid.scene&&invalid.status=="conflict","unknown explicit target must fail");
    auto ambiguous=f.raw({{"action","asset.update"},{"id",asset}},{firstRoot,runtime(f.scene,two,10)});
    require(FAILED(ambiguous.code)&&!ambiguous.conflicts.empty(),"two instance matches require a target");
    require(encoded(f.scene)==before&&bytes(f.root/L"library/catalog.json")==catalog,"rejected target must preserve scene/catalog");
}
void tombstonesAndRemoval(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset);
    const auto deleted=runtime(f.scene,two,20); eraseObjects(f.scene,{deleted});
    object(f.scene,runtime(f.scene,one,10)).name=L"Version2"; f.saveRevision(asset,one);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"revision",2},{"mode","preserve"}});
    require(!exists(f.scene,deleted),"preserve update must not resurrect explicitly deleted child");
    const auto dead=instance(f.scene,two).at("tombstones");
    require(std::find(dead.begin(),dead.end(),Json(ObjectId{20}))!=dead.end(),"stable tombstone must survive update");
    const auto attached=reserveObjectId(f.scene.nextObjectId); auto user=SceneObject::create(attached); user.object.x=7;
    f.scene.objects.push_back(saveObject(user)); f.scene.links.push_back({runtime(f.scene,two,10),attached}); prepare(f.scene);
    f.accept({{"action","asset.removeInstance"},{"id",asset},{"instanceId",two}});
    require(exists(f.scene,attached),"instance removal must preserve user attachment");
    require(metadata(f.scene).at("instances").size()==1,"complete removal must discard package ownership record");
    require(std::none_of(f.scene.links.begin(),f.scene.links.end(),[&](const auto& edge){return edge.child==attached;}),"attachment must detach with world placement");
}
void layoutAttachment(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto userId=reserveObjectId(f.scene.nextObjectId);
    auto user=SceneObject::create(userId); user.name=L"User attachment";
    f.scene.objects.push_back(saveObject(user)); f.scene.links.push_back({10,userId}); prepare(f.scene);
    f.accept({{"action","asset.saveLayout"},{"id",asset},{"instanceId",one},{"name","Layout"}});
    const auto savedInstance=instance(f.scene,one);
    bool owned=false; for (const auto& element:savedInstance.at("elements").items()) owned=owned||element.value()==userId;
    require(!owned,"layout must not claim a descendant absent from package composition");
    const auto package=loadProbeState(f.package(asset,2)/L"scene.bin"); require(SUCCEEDED(package.code)&&package.state.objects.size()==2,"layout package must retain original composition");
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",one},{"revision",2},{"mode","preserve"}});
    require(exists(f.scene,userId),"layout followed by update must preserve the attachment");
    const auto before=encoded(f.scene),catalog=bytes(f.root/L"library/catalog.json");
    const auto rejected=f.raw(f.hudPackCommand());
    require(FAILED(rejected.code)&&rejected.status=="conflict"&&!rejected.conflicts.empty()&&
        encoded(f.scene)==before&&bytes(f.root/L"library/catalog.json")==catalog,
        "preset must reject an unowned attachment without changing scene or catalog");
}
void layoutAnimationShows(Fixture& f) {
    const auto [asset,source]=f.seed();
    AnimationComponent animation;
    animation.show={Ease::In,0.0,600};
    object(f.scene,10).basic.animation=animation;
    prepare(f.scene);
    f.accept({{"action","asset.saveLayout"},{"id",asset},{"instanceId",source},{"name","Animated"}});
    const auto manifest=readJson(f.package(asset,2)/L"manifest.json");
    const auto layouts=manifest.at("layouts");
    const auto caps=content::parseContract(manifest.at("contentContract")).requirements.requiredCapabilities;
    require(layouts.size()==2 && layouts.at(0).at("animationShows").at("10").at("ease")==0 &&
        layouts.at(1).at("animationShows").at("10").at("ease")==static_cast<unsigned>(Ease::In) &&
        std::find(caps.begin(),caps.end(),"animation-component")!=caps.end(),
        "v6 layouts must retain distinct show profiles and declare their animation capability");
    const auto layoutId=layouts.at(1).at("id").get<std::string>();
    f.accept({{"action","asset.add"},{"id",asset},{"revision",2},{"layoutId",layoutId},{"x",200},{"y",50}});
    const auto placed=metadata(f.scene).at("instances").back().at("id").get<std::string>();
    const auto placedRoot=runtime(f.scene,placed,10);
    require(object(f.scene,placedRoot).basic.animation &&
        object(f.scene,placedRoot).basic.animation->show==animation.show,
        "adding the animated layout must apply its show profile");
    auto& local=*object(f.scene,placedRoot).basic.animation;
    local.value={Ease::Smoothstep,0.0,800};
    local.release={Ease::Out,100,700};
    const auto value=local.value,release=local.release;
    prepare(f.scene);
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",placed},{"revision",2},{"layoutId","default"}});
    const auto& withoutShow=*object(f.scene,placedRoot).basic.animation;
    require(withoutShow.show==AnimationComponent{}.show && withoutShow.value==value && withoutShow.release==release,
        "default layout must clear show while retaining local value and release profiles");
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",placed},{"revision",2},{"layoutId",layoutId}});
    const auto& withShow=*object(f.scene,placedRoot).basic.animation;
    require(withShow.show==animation.show && withShow.value==value && withShow.release==release,
        "reapplying animated layout must restore show without replacing other profiles");
}
void oldRevisionLayout(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset,1);
    const auto addition=reserveObjectId(f.scene.nextObjectId); auto user=SceneObject::create(addition);
    f.scene.objects.push_back(saveObject(user)); f.scene.links.push_back({10,addition}); prepare(f.scene); f.saveRevision(asset,one);
    require(instance(f.scene,two).at("revision")==1,"other instance must retain exact old revision");
    f.accept({{"action","asset.saveLayout"},{"id",asset},{"instanceId",two},{"name","Old composition"}});
    const auto latest=f.latest(asset); const auto loaded=loadProbeState(f.package(asset,latest)/L"scene.bin");
    require(SUCCEEDED(loaded.code),"layout package must load");
    require(loaded.state.objects.size()==2,"old revision layout must use its exact composition");
    require(instance(f.scene,two).at("elements").size()==loaded.state.objects.size(),"layout mapping must match package composition");
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"revision",2},{"mode","preserve"}});
    require(instance(f.scene,two).at("elements").size()==3,"explicit later revision must add the official descendant");
}
void personalOverrides(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset);
    const auto secondChild=runtime(f.scene,two,20);
    object(f.scene,secondChild).basic.clickAction=LaunchAction{L"fixture-user-action"};
    object(f.scene,secondChild).transform.x=22;
    object(f.scene,10).name=L"UpstreamV2"; object(f.scene,20).basic.clickAction=LaunchAction{L"fixture-upstream-action"}; f.saveRevision(asset,one);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    require(object(f.scene,secondChild).basic.clickAction && object(f.scene,secondChild).basic.clickAction->path==L"fixture-user-action","preserve update must keep personal action");
    require(object(f.scene,secondChild).transform.x==22,"item placement override must survive");
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",two},{"layoutId","default"}});
    require(object(f.scene,secondChild).basic.clickAction && object(f.scene,secondChild).basic.clickAction->path==L"fixture-user-action","layout application must preserve personal binding");
    require(object(f.scene,secondChild).transform.x==0,"explicit layout must replace placement override");
}
void deletionConflict(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset); const auto child=runtime(f.scene,two,20);
    object(f.scene,child).name=L"User content"; eraseObjects(f.scene,{20}); f.saveRevision(asset,one);
    const auto before=encoded(f.scene),catalog=bytes(f.root/L"library/catalog.json");
    const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    require(FAILED(result.code)&&result.status=="conflict"&&!result.conflicts.empty(),"upstream deletion of user-modified content must return conflict");
    require(encoded(f.scene)==before&&bytes(f.root/L"library/catalog.json")==catalog,"deletion conflict must preserve scene/catalog");
    require(result.conflicts.dump().find("fixture-default")==std::string::npos,"default conflict model must redact private action path");
}
void retiredStableId(Fixture& f) {
    const auto [asset,one]=f.seed(); eraseObjects(f.scene,{20}); f.saveRevision(asset,one);
    const auto first=instance(f.scene,one); const auto base=first.at("baseline").at("objects");
    std::set<ObjectId> baseline; for (const auto& value:base) baseline.insert(value.at("id").get<ObjectId>());
    bool coherent=true;
    for (const auto& mapping:first.at("elements").items()) coherent=coherent&&baseline.contains(std::stoull(mapping.key()));
    const auto addition=reserveObjectId(f.scene.nextObjectId); f.scene.objects.push_back(saveObject(SceneObject::create(addition))); f.scene.links.push_back({10,addition}); prepare(f.scene);
    const auto retry=f.raw({{"action","asset.saveRevision"},{"id",asset},{"instanceId",one}});
    require(coherent,"saved revision retained elements absent from exact package baseline; next revision status="+retry.status+" conflicts="+retry.conflicts.dump());
    require(SUCCEEDED(retry.code)&&retry.scene.has_value(),"next revision after explicit member deletion must remain saveable");
    f.scene=*retry.scene;
    const auto savedInstance=instance(f.scene,one);
    ObjectId stable{}; for (const auto& mapping:savedInstance.at("elements").items()) if (mapping.value()==addition) stable=std::stoull(mapping.key());
    require(stable>20,"retired stable ID must not be assigned to a new descendant");
}
void slotCollision(Fixture& f) {
    const auto [asset,one]=f.seed(true,1); const auto two=f.add(asset);
    object(f.scene,runtime(f.scene,two,10)).custom.objectGroup->countX=2; prepare(f.scene);
    ObjectId userSlot{},userItem{};
    for (const auto& edge:f.scene.links) if (edge.parent==runtime(f.scene,two,10)) {
        const auto* slot=slotComponent(object(f.scene,edge.child));
        if (slot&&slot->cell&&slot->cell->x==1) userSlot=edge.child;
    }
    require(userSlot,"user-created slot fixture must exist");
    userItem=attachItem(f.scene,userSlot,L"fixture-user-cell");
    object(f.scene,10).custom.objectGroup->countX=2; prepare(f.scene); f.saveRevision(asset,one);
    const auto before=encoded(f.scene);
    const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    require(FAILED(result.code)&&result.status=="conflict","new official cell colliding with user cell must refuse destructive normalization");
    require(encoded(f.scene)==before&&exists(f.scene,userItem),"cell conflict must preserve user content");
}
void slotShrink(Fixture& f) {
    const auto [asset,one]=f.seed(true,2); const auto two=f.add(asset);
    ObjectId removedSlot{},personalItem{};
    const auto secondGroup=runtime(f.scene,two,10);
    for (const auto& edge:f.scene.links) if (edge.parent==10||edge.parent==secondGroup) {
        const auto* slot=slotComponent(object(f.scene,edge.child));
        if (slot&&slot->cell&&slot->cell->x==1) {
            if (edge.parent==10) removedSlot=edge.child;
        }
    }
    require(removedSlot,"source cell scheduled for shrink must exist");
    ObjectId targetSlot{};
    for (const auto& edge:f.scene.links) if (edge.parent==secondGroup) {
        const auto* slot=slotComponent(object(f.scene,edge.child));
        if (slot&&slot->cell&&slot->cell->x==1) targetSlot=edge.child;
    }
    require(targetSlot,"target cell scheduled for shrink must exist");
    personalItem=attachItem(f.scene,targetSlot,L"fixture-personal-cell");
    object(f.scene,10).custom.objectGroup->countX=1; eraseObjects(f.scene,{removedSlot}); f.saveRevision(asset,one);
    const auto originalWorld=worldPose(f.scene,personalItem);
    const auto before=encoded(f.scene); const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    if (FAILED(result.code)) {
        require(result.status=="conflict" && encoded(f.scene)==before && exists(f.scene,personalItem),
            "grid shrink conflict must preserve source data");
    } else {
        require(result.scene && !exists(*result.scene,targetSlot) && exists(*result.scene,personalItem),
            "grid shrink may succeed only if it retains the user's Item outside the removed Slot");
        const auto& retained=object(*result.scene,personalItem);
        const auto retainedWorld=worldPose(*result.scene,personalItem);
        require(retained.basic.clickAction && retained.basic.clickAction->path==L"fixture-personal-cell" &&
            std::none_of(result.scene->links.begin(),result.scene->links.end(),
                [&](const auto& link){return link.child==personalItem;}) &&
            retainedWorld.x==originalWorld.x && retainedWorld.y==originalWorld.y && retainedWorld.scale==originalWorld.scale,
            "grid shrink must detach the user's Item with its action and world pose intact");
    }
}
void orphanRevision(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto orphan=f.package(asset,2); std::filesystem::create_directories(orphan);
    writeJson(orphan/L"unknown.json",{{"owner","legacy-unknown"}}); const auto original=bytes(orphan/L"unknown.json");
    object(f.scene,10).name=L"New revision"; f.saveRevision(asset,one);
    require(f.latest(asset)==3,"occupied legacy orphan path must not block all future saves");
    require(bytes(orphan/L"unknown.json")==original,"unknown orphan must remain untouched");
}
void rollbackAndRetry(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto before=bytes(f.root/L"library/catalog.json"); object(f.scene,10).name=L"Candidate";
    {
        ProfileTransaction tx(f.root,"fixture-rollback");
        const auto result=f.raw({{"action","asset.saveRevision"},{"id",asset},{"instanceId",one}});
        require(SUCCEEDED(result.code)&&result.scene.has_value(),"library preparation must return candidate");
        require(!std::filesystem::exists(f.package(asset,2)),"prepared package must remain staged before coordinator commit");
        tx.prepare(); tx.rollback();
    }
    f.library.reload(); require(bytes(f.root/L"library/catalog.json")==before&&!std::filesystem::exists(f.package(asset,2)),"rollback must preserve catalog/package pair");
    f.saveRevision(asset,one); require(f.latest(asset)==2,"a rolled-back save must be retryable");
}
content::ContentContract published(const char* publisher,const char* package) {
    content::ContentContract result; result.origin.kind=content::OriginKind::Published;
    result.origin.identity=content::PublicationIdentity{publisher,package,"1.0.0"}; return result;
}
void seedContract(Fixture& f,const std::string& asset,const content::ContentContract& contract) {
    auto manifest=readJson(f.package(asset,1)/L"manifest.json"); manifest["contentContract"]=content::toJson(contract); writeJson(f.package(asset,1)/L"manifest.json",manifest);
    auto catalog=readJson(f.root/L"library/catalog.json");
    for (auto& entry:catalog["assets"]) if (entry.at("id")==asset) entry["revisions"][0]["contentContract"]=content::toJson(contract);
    writeJson(f.root/L"library/catalog.json",catalog); f.library.reload();
}
void hudPackOriginAndDeletedCards(Fixture& f) {
    const auto [assetA,unusedA]=f.seed(); const auto [assetB,unusedB]=f.seed();
    seedContract(f,assetA,published("publisher-a","package-a")); seedContract(f,assetB,published("publisher-b","package-b"));
    f.scene=ProbeState{}; initializeSceneIdentity(f.scene); f.add(assetA); f.add(assetB,1,400);
    const auto pack=f.saveHudPack(); library_detail::ZipReader zip(f.hudPack(pack)); const auto manifest=Json::parse(zip.read("manifest.json"));
    const auto origin=content::parseContract(manifest.at("contentContract")).origin;
    require(origin.kind==content::OriginKind::Derived&&origin.identity&&origin.additionalSources.size()==1,
        "preset origin must aggregate both published upstream identities");
    require(zip.entries().size()==1&&manifest.at("assetPins").size()==2,
        "preset must contain exact pins without embedded asset payloads");
    const auto originalIds=f.scene.nextObjectId; f.accept({{"action","preset.apply"},{"id",pack}});
    for (const auto& value:f.scene.objects) require(value.id>=originalIds,"preset apply must allocate fresh runtime IDs");
    require(metadata(f.scene).at("instances").size()==2,"preset must apply both pinned instances");
    const auto info=metadata(f.scene);
    for (const auto& value:info.at("instances")) {
        const auto package=profile_detail::path(value.at("packagePath").get<std::string>());
        require(std::filesystem::exists(package/L"manifest.json")&&
            value.at("hash")==readJson(package/L"manifest.json").at("hash"),
            "applied instance must use an installed exact asset pin");
    }
    f.accept({{"action","asset.delete"},{"id",assetA}}); f.accept({{"action","asset.delete"},{"id",assetB}});
    const auto nextId=f.scene.nextObjectId;
    f.accept({{"action","preset.apply"},{"id",pack}});
    require(metadata(f.scene).at("instances").size()==2&&
        std::all_of(f.scene.objects.begin(),f.scene.objects.end(),[&](const auto& object){return object.id>=nextId;}),
        "deleted library cards must not prevent applying their installed exact asset pins");
    const auto catalog=readJson(f.root/L"library/catalog.json");
    require(std::all_of(catalog.at("assets").begin(),catalog.at("assets").end(),
        [](const auto& card){return card.value("deleted",false);}),
        "preset apply must not re-register deleted asset cards");
}
void hudPackNamespaceAndRoots(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto pack=f.saveHudPack(); f.accept({{"action","preset.apply"},{"id",pack}});
    const auto before=f.scene;
    const auto firstPackage=profile_detail::path(metadata(before).at("instances")[0].at("packagePath").get<std::string>());
    const auto firstRoot=runtime(before,one,10);
    f.accept({{"action","preset.apply"},{"id",pack}});
    const auto secondPackage=profile_detail::path(metadata(f.scene).at("instances")[0].at("packagePath").get<std::string>());
    require(firstPackage==secondPackage&&firstPackage==f.package(asset,1)&&runtime(f.scene,one,10)!=firstRoot,
        "repeated preset apply must reuse the immutable exact asset and allocate fresh runtime IDs");
    const auto beforeRoots=f.library.resourceRoots(before),currentRoots=f.library.resourceRoots(f.scene);
    require(std::find(beforeRoots.begin(),beforeRoots.end(),firstPackage)!=beforeRoots.end()&&
        std::find(currentRoots.begin(),currentRoots.end(),secondPackage)!=currentRoots.end(),
        "retained and current scenes must expose the exact asset resource root");
    require(!std::filesystem::exists(f.root/L"library/restore.hudsnapshot") &&
        !readJson(f.root/L"library/catalog.json").contains("restore"),
        "preset apply does not write a previous-scene archive or descriptor");
}
void invalidHudPackPreservesScene(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto pack=f.saveHudPack(); f.accept({{"action","preset.apply"},{"id",pack}});
    const auto before=encoded(f.scene); const auto archive=f.hudPack(pack);
    const auto extracted=f.root/L"tampered-source/manifest.json";
    {
        library_detail::ZipReader zip(archive);
        require(zip.entries().size()==1,"preset archive contains only its manifest");
        zip.extract("manifest.json",extracted);
    }
    auto manifest=readJson(extracted); manifest["assetPins"][0]["hash"]="tampered-pin"; writeJson(extracted,manifest);
    { library_detail::ZipWriter zip(archive); zip.addFile("manifest.json",extracted); zip.finish(); }
    const auto files=durableFiles(f.root);
    const auto result=f.raw({{"action","preset.apply"},{"id",pack}});
    require(FAILED(result.code)&&!result.scene&&result.errorCode=="PRESET_INVALID_PACKAGE",
        "corrupt preset manifest must be refused before apply");
    require(encoded(f.scene)==before&&durableFiles(f.root)==files,
        "invalid preset must preserve the current scene and durable files");
}
void catalogSalvage(Fixture& f) {
    const auto [asset,one]=f.seed(); auto catalog=readJson(f.root/L"library/catalog.json"); catalog["assets"].push_back({{"id","broken"}});
    writeJson(f.root/L"library/catalog.json",catalog); const auto before=bytes(f.root/L"library/catalog.json"); f.library.reload();
    auto model=f.library.model(); require(model.at("assets").size()==1&&!model.at("writable").get<bool>()&&!model.at("diagnostics").empty(),"partial catalog must retain valid entry in read-only model");
    const auto blocked=f.raw({{"action","asset.rename"},{"id",asset},{"name","Should not save"}});
    require(FAILED(blocked.code)&&bytes(f.root/L"library/catalog.json")==before,"quarantine must block ordinary write");
    f.accept({{"action","library.recoverCatalog"}}); require(f.library.model().at("writable").get<bool>(),"successful durable recovery must unlock valid catalog");
    bool preserved=false; for (const auto& entry:std::filesystem::directory_iterator(f.root/L"library/recovery")) preserved=preserved||bytes(entry.path())==before;
    require(preserved,"recovery must preserve exact damaged source bytes");
}
void futureCatalog(Fixture& f) {
    f.seed(); auto catalog=readJson(f.root/L"library/catalog.json"); catalog["version"]=999; writeJson(f.root/L"library/catalog.json",catalog);
    const auto before=bytes(f.root/L"library/catalog.json"); f.library.reload(); const auto result=f.raw({{"action","library.recoverCatalog"}});
    require(FAILED(result.code)&&result.status=="incompatible"&&bytes(f.root/L"library/catalog.json")==before,"future catalog must not be downgraded by recovery");
}
void sharedHighlightOwnership(Fixture& f) {
    auto first=SceneObject::createSlot(10),second=SceneObject::createSlot(20);
    for (auto* value:{&first,&second}) {
        value->basic.hoverSend=HoverSendComponent{{100}};
    }
    f.scene.objects={saveObject(first),saveObject(second),saveObject(makeSlotHighlight(100,L"A",L""))}; f.scene.selectedId=10; prepare(f.scene);
    f.accept({{"action","asset.saveSelection"},{"name","First slot"}},{10});
    const auto firstInstance=metadata(f.scene).at("instances")[0].at("id").get<std::string>();
    const auto firstAsset=f.library.model().at("assets")[0].at("id").get<std::string>();
    const auto clone=object(f.scene,10).basic.hoverSend->targetIds.at(0);
    require(clone!=100&&exists(f.scene,clone),"saving one consumer must clone shared highlight using a fresh runtime ID");
    require(object(f.scene,20).basic.hoverSend->targetIds.at(0)==100,"outside consumer must keep original shared reference");
    f.accept({{"action","asset.saveSelection"},{"name","Second slot"}},{20});
    object(f.scene,20).basic.hoverSend->targetIds={clone};
    f.accept({{"action","asset.removeInstance"},{"id",firstAsset},{"instanceId",firstInstance}});
    require(exists(f.scene,clone)&&object(f.scene,20).basic.hoverSend->targetIds.at(0)==clone,"removing owner must preserve a highlight still referenced externally");
}
void typedActionRemap(Fixture& f) {
    const auto [asset,one]=f.seed();
    object(f.scene,20).basic.clickAction=makeObjectAction({20,ObjectActionMode::Toggle}); f.saveRevision(asset,one);
    const auto two=f.add(asset,2); const auto child=runtime(f.scene,two,20);
    const auto& copied=object(f.scene,child);
    require(copied.basic.clickAction && parseObjectAction(copied.basic.clickAction->path) &&
        parseObjectAction(copied.basic.clickAction->path)->id==child,"package-local self action must remap to new runtime object");
    const auto external=reserveObjectId(f.scene.nextObjectId); f.scene.objects.push_back(saveObject(SceneObject::create(external))); prepare(f.scene);
    object(f.scene,20).basic.clickAction=makeObjectAction({external,ObjectActionMode::Disable}); f.saveRevision(asset,one);
    const auto three=f.add(asset,3); const auto& copiedExternal=object(f.scene,runtime(f.scene,three,20));
    const auto target=copiedExternal.basic.clickAction?parseObjectAction(copiedExternal.basic.clickAction->path):std::nullopt;
    require(target&&target->id==UINT64_MAX,"action outside the package scope must remain explicitly missing rather than bind a same-number ID");
}
Object worldPlacement(const ProbeState& scene,ObjectId id) {
    ObjectGraph graph; TransformMap local;
    for (const auto& value:scene.objects) { graph.add(value.id); local.emplace(value.id,value.transform); }
    for (const auto& edge:scene.links) require(graph.connect(edge.parent,edge.child),"fixture graph must connect");
    const auto world=resolveTransforms(graph,local); require(world.has_value(),"fixture world must resolve"); return world->at(id);
}
void attachmentWorldPlacement(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset);
    const auto attachment=reserveObjectId(f.scene.nextObjectId); auto user=SceneObject::create(attachment); user.object.x=10; user.object.y=5;
    f.scene.objects.push_back(saveObject(user)); f.scene.links.push_back({runtime(f.scene,two,10),attachment}); prepare(f.scene);
    const auto before=worldPlacement(f.scene,attachment);
    object(f.scene,10).transform.scale=2; f.saveRevision(asset,one);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    const auto after=worldPlacement(f.scene,attachment);
    f.events.push_back({{"worldBefore",{{"x",before.x},{"y",before.y},{"scale",before.scale}}},{"worldAfter",{{"x",after.x},{"y",after.y},{"scale",after.scale}}}});
    require(before.x==after.x&&before.y==after.y&&before.scale==after.scale,"asset parent replacement must preserve external user attachment world placement");
}
std::pair<std::string,std::string> seedInactiveSlot(Fixture& f) {
    f.scene=ProbeState{}; initializeSceneIdentity(f.scene);
    auto slot=SceneObject::createSlot(10);
    slot.object.x=40; slot.object.y=60; slot.object.scale=2; slot.object.active=false;
    f.scene.objects.push_back(saveObject(slot)); f.scene.selectedId=10; prepare(f.scene);
    f.accept({{"action","asset.saveSelection"},{"name","Inactive slot"}},{10});
    return {f.library.model().at("assets").back().at("id").get<std::string>(),
        metadata(f.scene).at("instances").back().at("id").get<std::string>()};
}
std::pair<ObjectId,Object> attachItemToInactiveSlot(Fixture& f,ObjectId slot) {
    const auto id=reserveObjectId(f.scene.nextObjectId);
    auto item=SceneObject::createItem(id);
    item.object.x=7; item.object.y=5; item.object.scale=1.2; item.object.active=true;
    f.scene.objects.push_back(saveObject(item)); f.scene.links.push_back({slot,id}); prepare(f.scene);
    const auto before=worldPlacement(f.scene,id);
    require(!before.active && object(f.scene,id).transform.active,
        "fixture requires an inactive Slot parent and locally active Item");
    return {id,before};
}
void checkInactiveSlotAttachment(const Fixture& f,ObjectId item,ObjectId parent,const Object& before) {
    require(exists(f.scene,item) && object(f.scene,item).transform.active,
        "user Item and its local Active must survive asset operation");
    const auto link=std::find_if(f.scene.links.begin(),f.scene.links.end(),
        [item](const auto& edge){return edge.child==item;});
    require((parent && link!=f.scene.links.end() && link->parent==parent) ||
        (!parent && link==f.scene.links.end()),"user Item attachment must match surviving Slot");
    const auto after=worldPlacement(f.scene,item);
    const auto same=[](double left,double right) {
        return std::abs(left-right)<=1e-9*std::max({1.0,std::abs(left),std::abs(right)});
    };
    require(same(before.x,after.x) && same(before.y,after.y) && same(before.scale,after.scale),
        "user Item world placement must survive inactive Slot asset operation");
}
void inactiveSlotRemove(Fixture& f) {
    const auto asset=seedInactiveSlot(f).first; const auto target=f.add(asset);
    const auto [item,before]=attachItemToInactiveSlot(f,runtime(f.scene,target,10));
    f.accept({{"action","asset.removeInstance"},{"id",asset},{"instanceId",target}});
    checkInactiveSlotAttachment(f,item,0,before);
}
void inactiveSlotPreserveUpdate(Fixture& f) {
    const auto [asset,source]=seedInactiveSlot(f); const auto target=f.add(asset);
    const auto [item,before]=attachItemToInactiveSlot(f,runtime(f.scene,target,10));
    object(f.scene,10).transform.scale=3; f.saveRevision(asset,source);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",target},{"mode","preserve"}});
    checkInactiveSlotAttachment(f,item,runtime(f.scene,target,10),before);
}
void inactiveSlotApplyLayout(Fixture& f) {
    const auto [asset,source]=seedInactiveSlot(f); const auto target=f.add(asset);
    const auto [item,before]=attachItemToInactiveSlot(f,runtime(f.scene,target,10));
    object(f.scene,10).transform.x+=20;
    f.accept({{"action","asset.saveLayout"},{"id",asset},{"instanceId",source},{"name","Moved"}});
    const auto layout=instance(f.scene,source).at("layoutId").get<std::string>();
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",target},{"layoutId",layout}});
    checkInactiveSlotAttachment(f,item,runtime(f.scene,target,10),before);
}
void itemTransformFieldMerge(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto two=f.add(asset); const auto child=runtime(f.scene,two,20);
    object(f.scene,child).transform.x=17;
    object(f.scene,20).transform.scale=2; f.saveRevision(asset,one);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    const auto& transform=object(f.scene,child).transform;
    f.events.push_back({{"itemTransformAfter",{{"x",transform.x},{"y",transform.y},{"scale",transform.scale}}}});
    require(transform.x==17&&transform.scale==2,"unchanged item scale adopts upstream change while preserving user x override");
}
std::map<std::wstring,std::uint64_t> durableFiles(const Path& root,bool immutableOnly=false) {
    std::map<std::wstring,std::uint64_t> values;
    for (const auto* name:{L"library",L"hud-presets",L"images"}) {
        const auto base=root/name; if (!std::filesystem::exists(base)) continue;
        for (const auto& file:std::filesystem::recursive_directory_iterator(base)) if (file.is_regular_file()) {
            const auto relative=file.path().lexically_relative(root);
            if (immutableOnly&&!profile_detail::within(root/L"library/assets",file.path())&&
                !profile_detail::within(root/L"hud-presets",file.path())) continue;
            std::uint64_t hash=1469598103934665603ull;
            for (const auto byte:bytes(file.path())) { hash^=static_cast<unsigned char>(byte); hash*=1099511628211ull; }
            values.emplace(relative.generic_wstring(),hash);
        }
    }
    return values;
}
std::vector<std::string> independentInvariants(const ProbeState& scene) {
    std::vector<std::string> problems; std::map<ObjectId,const SavedObject*> objects; std::map<ObjectId,ObjectId> parents;
    const auto add=[&](const char* problem){if(std::find(problems.begin(),problems.end(),problem)==problems.end())problems.emplace_back(problem);};
    for (const auto& value:scene.objects) {
        if (!objects.emplace(value.id,&value).second) add("duplicate runtime object");
        if (value.id>=scene.nextObjectId) add("allocator below live object");
    }
    for (const auto& edge:scene.links) {
        if (!objects.contains(edge.parent)||!objects.contains(edge.child)) add("dangling graph edge");
        if (!parents.emplace(edge.child,edge.parent).second) add("multiple graph parents");
    }
    for (const auto& [id,value]:objects) {
        std::set<ObjectId> chain; auto at=id;
        while (parents.contains(at)) { if (!chain.insert(at).second) { add("cyclic graph"); break; } at=parents.at(at); }
        if (slotComponent(*value)) {
            unsigned items{}; for (const auto& edge:scene.links) if (edge.parent==id&&objects.contains(edge.child)&&objects.at(edge.child)->custom.item.has_value()) ++items;
            if (items>1) add("slot has multiple Items");
            if (value->basic.hoverSend) for (const auto display:value->basic.hoverSend->targetIds)
                if (!objects.contains(display) || !objects.at(display)->basic.hoverReceive)
                    add("invalid hover receiver reference");
        }
        if (const auto* group=(value->custom.objectGroup?&*value->custom.objectGroup:nullptr)) {
            std::set<SlotGridCell> cells;
            for (const auto& edge:scene.links) if (edge.parent==id&&objects.contains(edge.child)) if (const auto* slot=slotComponent(*objects.at(edge.child))) {
                if (slot->cell && (slot->cell->x>=group->countX||slot->cell->y>=group->countY||
                    !cells.insert(*slot->cell).second)) add("duplicate or out-of-range cell");
            }
        }
        if (value->basic.clickAction && isObjectAction(*value->basic.clickAction)) {
            const auto target=parseObjectAction(value->basic.clickAction->path);
            if (!target) add("malformed object action");
            else if (target->id!=UINT64_MAX&&!objects.contains(target->id)) add("dangling object action target");
        }
    }
    if (scene.libraryMetadata.empty()) return problems;
    std::set<ObjectId> ownership; const auto info=metadata(scene);
    for (const auto& value:info.at("instances")) {
        std::set<ObjectId> baseline,packageIds,tombstones;
        for (const auto& source:value.at("baseline").at("objects")) baseline.insert(source.at("id").get<ObjectId>());
        for (const auto& dead:value.value("tombstones",Json::array())) tombstones.insert(dead.get<ObjectId>());
        if (value.contains("packagePath")) {
            const auto loaded=loadProbeState(profile_detail::path(value.at("packagePath").get<std::string>())/L"scene.bin");
            if (FAILED(loaded.code)||!loaded.found) add("instance exact package unreadable");
            else for (const auto& source:loaded.state.objects) packageIds.insert(source.id);
        }
        for (const auto& element:value.at("elements").items()) {
            const auto stable=std::stoull(element.key()),runtimeId=element.value().get<ObjectId>();
            if (!ownership.insert(runtimeId).second) add("duplicate instance ownership");
            if (!baseline.contains(stable)||!packageIds.contains(stable)) add("ownership element absent from exact package/baseline");
            if (!objects.contains(runtimeId)&&!tombstones.contains(stable)) add("missing owned object without tombstone");
            if (runtimeId>=scene.nextObjectId) add("allocator below reserved ownership");
        }
    }
    return problems;
}
Json objectFingerprint(const SavedObject& value) {
    Json result{{"id",value.id},{"name",profile_detail::utf8(value.name)},{"x",value.transform.x},{"y",value.transform.y},
        {"scale",value.transform.scale},{"active",value.transform.active},{"interactable",value.transform.leftClickAllowed},
        {"slot",value.custom.slot.has_value()},{"item",value.custom.item.has_value()},
        {"objectGroup",value.custom.objectGroup.has_value()}};
    if (value.basic.clickAction) result["clickAction"]={{"path",profile_detail::utf8(value.basic.clickAction->path)},
        {"type",static_cast<unsigned>(value.basic.clickAction->type)}};
    if (value.basic.image) result["image"]={{"path",profile_detail::utf8(value.basic.image->path)},
        {"width",value.basic.image->width},{"height",value.basic.image->height}};
    return result;
}
void randomSequence(Fixture& f,std::uint32_t seed) {
    auto [initialAsset,initialInstance]=f.seed(); f.add(initialAsset); f.add(initialAsset,1,400);
    std::mt19937 random(seed); std::set<std::string> findings; unsigned accepted{},rejected{};
    for (unsigned step=0;step<200;++step) {
        auto info=metadata(f.scene); auto model=f.library.model();
        if (info.at("instances").empty()) {
            if (model.at("assets").empty()) { f.seed(); info=metadata(f.scene); model=f.library.model(); }
            else { f.add(model.at("assets")[0].at("id").get<std::string>()); info=metadata(f.scene); }
        }
        const auto target=info.at("instances")[random()%info.at("instances").size()];
        const auto asset=target.at("assetId").get<std::string>(),identity=target.at("id").get<std::string>();
        std::set<ObjectId> owned; for (const auto& element:target.at("elements").items()) if (exists(f.scene,element.value().get<ObjectId>())) owned.insert(element.value().get<ObjectId>());
        if (owned.empty()) continue;
        ObjectId root=*owned.begin();
        for (const auto id:owned) if (std::none_of(f.scene.links.begin(),f.scene.links.end(),[&](const auto& edge){return edge.child==id&&owned.contains(edge.parent);})) { root=id; break; }
        const auto before=f.scene; const auto beforeFiles=durableFiles(f.root),beforeImmutable=durableFiles(f.root,true);
        const auto opcode=random()%17; Json command;
        if (opcode==0&&info.at("instances").size()<8&&!model.at("assets").empty()) command={{"action","asset.add"},{"id",model.at("assets")[random()%model.at("assets").size()].at("id")},{"x",int(random()%600)}};
        else if (opcode==1||opcode==2) {
            auto candidate=f.scene;
            if (opcode==1) { object(candidate,root).transform.x+=int(random()%31)-15; object(candidate,root).name=L"Edited "+std::to_wstring(step); }
            else for (const auto id:owned) if (object(candidate,id).item()) { object(candidate,id).basic.clickAction=LaunchAction{L"fixture-action-"+std::to_wstring(step)}; break; }
            SceneEditTransaction edit{before}; const auto code=edit.prepare(candidate);
            f.events.push_back({{"step",step},{"seed",seed},{"edit",opcode},{"hresult",static_cast<std::int32_t>(code)}});
            if (SUCCEEDED(code)) { f.scene=std::move(edit.candidate); ++f.scene.generation; ++accepted; }
        } else if (opcode==3) {
            auto candidate=f.scene; const auto id=reserveObjectId(candidate.nextObjectId); auto user=SceneObject::create(id); user.name=L"User "+std::to_wstring(step);
            candidate.objects.push_back(saveObject(user)); candidate.links.push_back({root,id}); SceneEditTransaction edit{before};
            if (SUCCEEDED(edit.prepare(candidate))) { f.scene=std::move(edit.candidate); ++f.scene.generation; ++accepted; }
        } else if (opcode==4&&owned.size()>1) { auto ids=owned; ids.erase(root); eraseObjects(f.scene,{*ids.rbegin()}); ++f.scene.generation; ++accepted; }
        else if (opcode==5) command={{"action","asset.saveLayout"},{"id",asset},{"instanceId",identity},{"name","Layout "+std::to_string(step)}};
        else if (opcode==6) command={{"action","asset.saveRevision"},{"id",asset},{"instanceId",identity}};
        else if (opcode==7) command={{"action","asset.update"},{"id",asset},{"instanceId",identity},{"mode","preserve"}};
        else if (opcode==8) command={{"action","asset.applyLayout"},{"id",asset},{"instanceId",identity}};
        else if (opcode==9&&model.at("presets").size()<5) command={{"action","preset.saveEmpty"},{"name","Stress "+std::to_string(step)}};
        else if (opcode==10&&!model.at("presets").empty()) command={{"action","preset.update"},
            {"id",model.at("presets")[random()%model.at("presets").size()].at("id")},{"layoutMode","default"}};
        else if (opcode==11&&!model.at("presets").empty()) command={{"action","preset.apply"},
            {"id",model.at("presets")[random()%model.at("presets").size()].at("id")}};
        else if (opcode==12&&info.at("instances").size()>2) command={{"action","asset.removeInstance"},{"id",asset},{"instanceId",identity}};
        else if (opcode==13) command={{"action","asset.favorite"},{"id",asset},{"value",bool(random()%2)}};
        else if (opcode==14) command={{"action","asset.update"},{"id",asset},{"instanceId",identity},{"expectedGeneration",f.scene.generation+1}};
        else if (opcode==15&&model.at("assets").size()>1) command={{"action","asset.delete"},{"id",model.at("assets")[random()%model.at("assets").size()].at("id")}};
        else command={{"action","asset.saveSelection"},{"name","New content "+std::to_string(step)}};
        if (!command.is_null()) {
            auto result=f.raw(command,{root});
            f.events.back()["step"]=step; f.events.back()["seed"]=seed;
            if (FAILED(result.code)) {
                ++rejected;
                if (durableFiles(f.root)!=beforeFiles) { findings.insert("failed command changed durable files"); f.events.push_back({{"finding","failed command changed durable files"},{"step",step}}); }
                if (encoded(f.scene)!=encoded(before)) findings.insert("failed command changed caller scene");
            } else {
                ++accepted;
                if (result.scene) { f.scene=std::move(*result.scene); ++f.scene.generation; }
                const auto afterImmutable=durableFiles(f.root,true);
                for (const auto& [path,hash]:beforeImmutable) if (!afterImmutable.contains(path)||afterImmutable.at(path)!=hash) { findings.insert("success changed previous immutable package"); break; }
                if (command.at("action")!="preset.apply") {
                    for (const auto& other:info.at("instances")) if (other.at("id")!=identity) for (const auto& element:other.at("elements").items()) {
                        const auto id=element.value().get<ObjectId>();
                        if (exists(before,id)&&(!exists(f.scene,id)||objectFingerprint(object(f.scene,id))!=objectFingerprint(object(const_cast<ProbeState&>(before),id)))) findings.insert("unrelated instance content changed");
                    }
                }
            }
        }
        const auto problems=independentInvariants(f.scene);
        for (const auto& problem:problems) findings.insert(problem);
        if (!problems.empty()) {
            f.events.push_back({{"step",step},{"seed",seed},{"invariantFailures",problems}});
            // Continue exploration through the public explicit removal API;
            // fixtures retain the failing command history and package bytes.
            const auto broken=metadata(f.scene);
            for (const auto& value:broken.at("instances")) {
                const auto result=f.raw({{"action","asset.removeInstance"},{"id",value.at("assetId")},{"instanceId",value.at("id")}});
                if (SUCCEEDED(result.code)&&result.scene) f.scene=*result.scene;
            }
        }
    }
    f.events.push_back({{"seed",seed},{"accepted",accepted},{"rejected",rejected},{"findings",findings}});
    require(findings.empty(),"seeded independent-oracle failures: "+Json(findings).dump());
}
void missingResource(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto before=bytes(f.root/L"library/catalog.json");
    object(f.scene,10).basic.image=SavedImage{(f.root/L"input/missing.whasset").wstring(),1,1,{}};
    const auto current=encoded(f.scene); const auto result=f.raw({{"action","asset.saveRevision"},{"id",asset},{"instanceId",one}});
    require(FAILED(result.code)&&encoded(f.scene)==current&&bytes(f.root/L"library/catalog.json")==before&&!std::filesystem::exists(f.package(asset,2)),"missing source resource must preserve scene/catalog and create no committed version");
}
void writeBytes(const Path& path,const std::string& value) {
    std::filesystem::create_directories(path.parent_path()); std::ofstream output(path,std::ios::binary|std::ios::trunc);
    output.write(value.data(),static_cast<std::streamsize>(value.size())); require(bool(output),"write controlled resource fixture");
}
void imageFileControlRevision(Fixture& f) {
    const auto [asset,instanceId]=f.seed();
    const auto source=f.root/L"input/그림 😶.whasset";
    writeBytes(source,"controlled image resource");
    object(f.scene,10).basic.image=SavedImage{source.wstring(),1,1,{}};
    const Json control={{"id","imagePath"},{"field","image.path"},{"kind","imageFile"},
        {"target",{{"objectId",10}}},{"label","Image file"}};
    f.accept({{"action","asset.saveRevision"},{"id",asset},{"instanceId",instanceId},
        {"userControls",Json::array({control})}},{10});
    const auto package=f.package(asset,2);
    const auto manifest=readJson(package/L"manifest.json");
    const auto saved=loadProbeState(package/L"scene.bin");
    require(manifest.at("version")==8 && manifest.at("userControls").size()==1 &&
        manifest.at("userControls").front().at("id")=="imagePath" &&
        SUCCEEDED(saved.code) && saved.found && object(saved.state,10).basic.image &&
        object(saved.state,10).basic.image->path==L"resources/그림 😶.whasset",
        "image file control is authored while the image path is materialized, then packaged with a relative resource");
    const auto model=f.library.userEditModel(f.scene);
    require(model.at("instances").size()==1 && model.at("instances").front().at("controls").size()==1,
        "the exact new revision exposes its image file control");
}
void deletedCardRetainsPlacedControls(Fixture& f) {
    const auto [asset,instanceId]=f.seed();
    const Json control={{"id","displayName"},{"field","name"},{"kind","text"},
        {"target",{{"objectId",10}}},{"label","Display name"}};
    f.accept({{"action","asset.saveRevision"},{"id",asset},{"instanceId",instanceId},
        {"userControls",Json::array({control})}},{10});
    const auto exact=instance(f.scene,instanceId);
    f.accept({{"action","asset.delete"},{"id",asset}});
    require(f.library.model().at("assets").empty() && instance(f.scene,instanceId).at("hash")==exact.at("hash"),
        "catalog deletion keeps the placed exact revision");
    const auto model=f.library.userEditModel(f.scene);
    require(model.at("instances").size()==1 && model.at("instances").front().at("controls").size()==1,
        "a surviving instance exposes controls after its catalog card is deleted");
    f.accept({{"action","userEdit.set"},{"instanceId",instanceId},{"controlId","displayName"},
        {"value","Renamed after deletion"}});
    require(object(f.scene,runtime(f.scene,instanceId,10)).name==L"Renamed after deletion" &&
        instance(f.scene,instanceId).at("userOverrides").at("displayName")=="Renamed after deletion",
        "the user edit updates only the surviving instance and its personal override");
}
void duplicateResourceNames(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto a=f.root/L"input/a/same.whasset",b=f.root/L"input/b/same.whasset";
    writeBytes(a,"controlled resource a"); writeBytes(b,"controlled resource b");
    object(f.scene,10).basic.image=SavedImage{a.wstring(),1,1,{}}; object(f.scene,20).basic.image=SavedImage{b.wstring(),1,1,{}};
    const auto before=durableFiles(f.root); const auto result=f.raw({{"action","asset.saveRevision"},{"id",asset},{"instanceId",one}});
    require(FAILED(result.code)&&durableFiles(f.root)==before,"same runtime filename with differing bytes must be rejected atomically");
}
void lateSourceChange(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto source=f.root/L"input/changing.whasset"; writeBytes(source,std::string(131072,'a'));
    object(f.scene,10).basic.image=SavedImage{source.wstring(),1,1,{}}; const auto before=durableFiles(f.root); bool changed=false;
    {
        ProfileTransaction tx(f.root,"late-source-change");
        tx.cancellation([&] {
            if (changed) return false;
            for (const auto& entry:std::filesystem::recursive_directory_iterator(f.root/L".transactions"))
                if (entry.is_regular_file()&&entry.path().filename()==source.filename()) { writeBytes(source,std::string(131072,'b')); changed=true; break; }
            return false;
        });
        const auto result=f.raw({{"action","asset.saveRevision"},{"id",asset},{"instanceId",one}});
        require(changed&&FAILED(result.code),"source mutation after copy must be detected before commit");
        tx.rollback();
    }
    f.library.reload(); require(durableFiles(f.root)==before,"late source change must leave durable library files untouched");
}
void futureManifest(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto file=f.package(asset,1)/L"manifest.json";
    auto manifest=readJson(file); manifest["version"]=999; writeJson(file,manifest); const auto before=durableFiles(f.root); const auto state=encoded(f.scene);
    const auto result=f.raw({{"action","asset.add"},{"id",asset}});
    require(FAILED(result.code)&&!result.scene&&encoded(f.scene)==state&&durableFiles(f.root)==before,"future asset manifest must be refused without rewrite");
}
struct FileLock {
    HANDLE value{INVALID_HANDLE_VALUE};
    explicit FileLock(const Path& path) { value=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr); require(value!=INVALID_HANDLE_VALUE,"open controlled sharing lock"); }
    ~FileLock(){if(value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
};
void lockedCatalog(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto before=durableFiles(f.root);
    {
        FileLock held(f.root/L"library/catalog.json"); const auto result=f.raw({{"action","asset.favorite"},{"id",asset},{"value",true}});
        require(FAILED(result.code)&&durableFiles(f.root)==before,"catalog sharing lock must cause atomic failure");
    }
    f.accept({{"action","asset.favorite"},{"id",asset},{"value",true}});
    require(f.library.model().at("assets")[0].at("favorite").get<bool>(),"same operation must remain retryable after sharing lock release");
}
void lockedHudPackRevision(Fixture& f) {
    const auto [asset,one]=f.seed(); const auto pack=f.saveHudPack();
    const auto oldArchive=f.hudPack(pack);
    const auto oldBytes=bytes(oldArchive);
    {
        FileLock held(oldArchive);
        auto update=f.hudPackCommand(); update["action"]="preset.update"; update["id"]=pack;
        f.accept(update);
    }
    require(bytes(oldArchive)==oldBytes&&f.hudPack(pack)!=oldArchive&&
        f.library.model().at("presets").front().at("latestRevision")==2,
        "updating a preset must create a new immutable revision without overwriting a locked old archive");
}
void emptyHudPackPathDiagnostic(Fixture& f) {
    f.scene.objects.push_back(saveObject(SceneObject::create(10))); f.scene.selectedId=10; prepare(f.scene);
    const auto before=encoded(f.scene);
    f.accept({{"action","preset.saveEmpty"},{"name","Empty diagnostic"}});
    const auto model=f.library.model(); const auto& pack=model.at("presets").back();
    require(encoded(f.scene)==before&&std::filesystem::is_regular_file(profile_detail::path(pack.at("file").get<std::string>())),
        "empty preset must save under the Unicode profile root without changing an unowned scene");
}
void constrainedAttachmentWorld(Fixture& f) {
    const auto [asset,one]=f.seed(true,1); const auto two=f.add(asset);
    const auto group=runtime(f.scene,two,10); object(f.scene,group).custom.objectGroup->countX=2; prepare(f.scene);
    ObjectId userSlot{};
    for (const auto& edge:f.scene.links) if (edge.parent==group) {
        const auto* role=slotComponent(object(f.scene,edge.child));
        if (role&&role->cell&&role->cell->x==1) userSlot=edge.child;
    }
    require(userSlot!=0,"user cell fixture must exist");
    object(f.scene,10).transform.scale=2; f.saveRevision(asset,one);
    const auto before=encoded(f.scene); const auto result=f.raw({{"action","asset.update"},{"id",asset},{"instanceId",two},{"mode","preserve"}});
    require(FAILED(result.code)&&result.status=="conflict"&&encoded(f.scene)==before,"incompatible grid/world constraints must refuse without moving the user cell or overwriting new defaults");
}
void selectionNamespace(Fixture& f) {
    const auto [asset,source]=f.seed();
    f.scene=ProbeState{}; initializeSceneIdentity(f.scene);
    const auto one=f.add(asset); const auto firstRoot=runtime(f.scene,one,10);
    require(firstRoot==1&&f.scene.selectedId==firstRoot&&exists(f.scene,f.scene.selectedId),"stable10 must select new runtime1 after adding into an empty scene");
    f.scene.nextObjectId=9000; const auto two=f.add(asset);
    require(f.scene.selectedId==runtime(f.scene,two,10)&&f.scene.selectedId==9000,"highwater allocation must select new runtime root rather than stable10");
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",one},{"revision",1},{"mode","preserve"}});
    require(f.scene.selectedId==firstRoot,"updating the first instance must select its runtime root");
    const auto survivingChild=runtime(f.scene,one,20); eraseObjects(f.scene,{firstRoot});
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",one},{"revision",1},{"mode","preserve"}});
    require(f.scene.selectedId==survivingChild&&exists(f.scene,f.scene.selectedId),"deleted anchor fallback must select surviving runtime child rather than package stable20");
}
void childSizeExternalAttachmentUpdate(Fixture& f) {
    const auto [asset,source]=f.seed(); const auto placed=f.add(asset);
    const auto parent=runtime(f.scene,placed,10);
    const auto child=reserveObjectId(f.scene.nextObjectId);
    auto attachment=SceneObject::create(child);
    attachment.object.width=90; attachment.object.sizeExplicit=true;
    f.scene.objects.push_back(saveObject(attachment)); f.scene.links.push_back({parent,child});
    object(f.scene,parent).basic.childSize=ChildSizeComponent{child,true,false,5,0};
    prepare(f.scene);
    require(object(f.scene,parent).transform.width==95,"external child must drive placed parent before update");
    f.saveRevision(asset,source);
    f.accept({{"action","asset.update"},{"id",asset},{"instanceId",placed},{"mode","preserve"}});
    const auto& updated=object(f.scene,parent);
    require(updated.basic.childSize && updated.basic.childSize->childId==child && updated.transform.width==95,
        "preserve update must retain the local direct-child size binding");
    f.accept({{"action","asset.saveLayout"},{"id",asset},{"instanceId",source},{"name","Moved"}});
    const auto layout=instance(f.scene,source).at("layoutId").get<std::string>();
    f.accept({{"action","asset.applyLayout"},{"id",asset},{"instanceId",placed},{"layoutId",layout}});
    const auto& laidOut=object(f.scene,parent);
    require(laidOut.basic.childSize && laidOut.basic.childSize->childId==child && laidOut.transform.width==95,
        "layout apply must retain the local direct-child size binding");
}
void childSizeExternalParentRemove(Fixture& f) {
    const auto [asset,instanceId]=f.seed();
    const auto parent=reserveObjectId(f.scene.nextObjectId);
    f.scene.objects.push_back(saveObject(SceneObject::create(parent)));
    f.scene.links.push_back({parent,10});
    object(f.scene,parent).basic.childSize=ChildSizeComponent{10,true,false,7,0};
    prepare(f.scene);
    const auto width=object(f.scene,parent).transform.width;
    f.accept({{"action","asset.removeInstance"},{"id",asset},{"instanceId",instanceId}});
    const auto& remaining=object(f.scene,parent);
    require(remaining.basic.childSize && remaining.basic.childSize->childId==0 &&
        remaining.transform.width==width,
        "removing the owned child must clear its binding target and keep the parent's last size");
}
void childSizePackageHudPackRoundTrip(Fixture& f) {
    const auto [asset,source]=f.seed();
    object(f.scene,20).transform.width=80; object(f.scene,20).transform.height=30;
    object(f.scene,20).transform.sizeExplicit=true;
    object(f.scene,10).transform.resizePivotX=ResizePivotX::Left;
    object(f.scene,10).transform.resizePivotY=ResizePivotY::Top;
    object(f.scene,10).basic.childSize=ChildSizeComponent{20,true,true,6,3};
    prepare(f.scene); f.saveRevision(asset,source);
    const auto manifest=readJson(f.package(asset,f.latest(asset))/L"manifest.json");
    const auto caps=content::parseContract(manifest.at("contentContract")).requirements.requiredCapabilities;
    require(std::find(caps.begin(),caps.end(),"object-resize-pivot")!=caps.end() &&
        std::find(caps.begin(),caps.end(),"child-size-binding")!=caps.end(),
        "v7 package must declare both implemented capabilities");
    const auto placed=f.add(asset); const auto pack=f.saveHudPack();
    f.accept({{"action","preset.apply"},{"id",pack}});
    const auto parent=runtime(f.scene,placed,10),child=runtime(f.scene,placed,20);
    const auto& restored=object(f.scene,parent);
    require(restored.basic.childSize && restored.basic.childSize->childId==child &&
        restored.transform.resizePivotX==ResizePivotX::Left && restored.transform.resizePivotY==ResizePivotY::Top &&
        restored.transform.width==86 && restored.transform.height==33,
        "asset and preset round-trip must remap the direct child and preserve sizes and pivots");
    auto invalid=f.scene; object(invalid,parent).basic.childSize->childId=UINT64_MAX;
    std::vector<unsigned char> bytes;
    require(FAILED(encodeProbeState(invalid,bytes)),"invalid child-size target must not serialize");
}
void duplicateNameHudPackUpdateTarget(Fixture& f) {
    const auto [asset,instanceId]=f.seed();
    const auto first=f.saveHudPack(),second=f.saveHudPack();
    require(first!=second,"same-name presets must have distinct identities");
    f.accept({{"action","preset.favorite"},{"id",first},{"value",true}});
    const auto firstArchive=f.hudPack(first),secondArchive=f.hudPack(second);
    const auto firstBytes=bytes(firstArchive),secondBytes=bytes(secondArchive);
    object(f.scene,10).transform.x=123; prepare(f.scene);
    auto update=f.hudPackCommand(); update["action"]="preset.update"; update["id"]=second;
    update["name"]="  Snapshot  "; f.accept(update);
    const auto model=f.library.model();
    require(model.at("presets").size()==2 && model.at("presets")[0].at("id")==first &&
        model.at("presets")[1].at("id")==second && model.at("presets")[0].value("favorite",false)==true &&
        model.at("presets")[1].at("name")=="Snapshot" &&
        model.at("presets")[1].at("latestRevision")==2 &&
        bytes(firstArchive)==firstBytes && bytes(secondArchive)==secondBytes && f.hudPack(second)!=secondArchive,
        "ID-targeted update must preserve order, favorites, and both immutable prior archives");
    const auto updatedArchive=f.hudPack(second);
    const auto updatedBytes=bytes(updatedArchive);
    const auto invalid=f.raw({{"action","preset.update"},{"id",second},{"name",std::string(1025,'x')}});
    require(FAILED(invalid.code) && !invalid.scene && bytes(updatedArchive)==updatedBytes,
        "invalid update name must leave the latest preset revision usable");
    f.accept({{"action","preset.apply"},{"id",first}});
    require(object(f.scene,runtime(f.scene,instanceId,10)).transform.x==0,
        "first same-name preset must retain its original placement");
    f.accept({{"action","preset.apply"},{"id",second}});
    require(object(f.scene,runtime(f.scene,instanceId,10)).transform.x==123,
        "second same-name preset must contain only its ID-targeted placement update");
}
void componentAssetHudPackDefaults(Fixture& f) {
    auto shape=SceneObject::create(10);
    shape.basic.rectangle=RectangleComponent{64,64,0x336699,1,false};
    f.scene.objects.push_back(saveObject(shape));
    f.scene.selectedId=10; prepare(f.scene);
    f.accept({{"action","asset.saveSelection"},{"name","Component defaults"}},{10});
    const auto asset=f.library.model().at("assets").back().at("id").get<std::string>();
    const auto path=f.package(asset,1)/L"scene.bin";
    const auto loaded=loadProbeState(path);
    const auto manifest=readJson(f.package(asset,1)/L"manifest.json");
    const auto binary=bytes(path);
    require(SUCCEEDED(loaded.code) && loaded.state.objects.size()==1 &&
        manifest.at("version")==7 && loaded.state.objects[0].transform.resizePivotX==ResizePivotX::Center &&
        loaded.state.objects[0].transform.resizePivotY==ResizePivotY::Center && !loaded.state.objects[0].basic.childSize,
        "v55/v7 component asset must retain default pivots and no child-size component");
    const auto placed=f.add(asset),pack=f.saveHudPack();
    f.accept({{"action","preset.apply"},{"id",pack}});
    const auto& restored=object(f.scene,runtime(f.scene,placed,10));
    require(!restored.basic.childSize && restored.transform.resizePivotX==ResizePivotX::Center &&
        restored.transform.resizePivotY==ResizePivotY::Center && bytes(path)==binary &&
        readJson(f.package(asset,1)/L"manifest.json").at("hash")==manifest.at("hash"),
        "v55/v7 asset bytes and logical hash must survive add and preset apply");
}
void assetScriptGlobalOrder(Fixture& f) {
    const Json expected=Json::array({40u,10u,30u,20u});
    const auto oracle=[&](const ProbeState& scene,const Json& wanted,const std::string& identity={},
        const std::map<ObjectId,ObjectId>& projected={}) {
        auto stable=projected;
        const auto owner=identity.empty()?Json::object():instance(scene,identity);
        if (!identity.empty()) for (const auto& entry:owner.at("elements").items())
            stable.emplace(entry.value().get<ObjectId>(),std::stoull(entry.key()));
        const auto logical=[&](ObjectId id) {return stable.empty()?id:stable.at(id);};
        std::vector<SceneObject> live;ObjectGraph graph;
        for (const auto& value:scene.objects) {live.push_back(restoreObject(value));graph.add(value.id);}
        const Screen screen{{0,0,1920,1080},96};
        Json draw=Json::array();for (const auto index:sceneOrder(live)) draw.push_back(logical(live[index].id));
        require(draw==wanted,"global sequence must retain equal-priority draw order: "+draw.dump()+" expected "+wanted.dump());
        SceneLayoutSystem cache;
        for (auto* cached:{static_cast<SceneLayoutSystem*>(nullptr),&cache}) {
            const auto hit=InputSystem::hitScene(live,graph,screen,screen.toPixels({100,100}),PointerTarget::LeftClick,cached);
            require(hit && logical(live[*hit].id)==wanted.back().get<ObjectId>(),"equal-priority overlapping hit owner must retain global sequence");
        }
    };
    const auto resign=[](Json& manifest) {resignScriptManifest(manifest);};
    for (const auto id:expected) {
        auto value=SceneObject::create(id.get<ObjectId>());value.basic.rectangle.emplace();
        value.name=L"Global order "+std::to_wstring(id.get<ObjectId>());
        value.object.x=100;value.object.y=100;value.object.leftClickAllowed=value.object.dragAllowed=value.object.rightClickAllowed=true;setObjectSize(value,80,80);
        f.scene.objects.push_back(saveObject(value));
    }
    f.scene.selectedId=40;prepare(f.scene);oracle(f.scene,expected);
    const auto unowned=f.scene;
    const auto row=[](const char* id,unsigned order,Json objects) {
        return Json{{"id",id},{"path",std::string("scripts/")+id+".ascrt"},{"order",order},
            {"objectIds",objects},{"userControls",Json::array()}};
    };
    f.accept({{"action","asset.saveSelection"},{"name","Global order fixture"},
        {"assetScripts",Json::array({row("a",0,Json::array({40u,30u})),row("b",1,Json::array({10u,20u}))})}},{40,10,30,20});
    const auto id=f.library.model().at("assets").back().at("id").get<std::string>();
    const auto revision=f.latest(id);
    const auto package=f.package(id,revision);
    const auto saved=loadProbeState(package/L"scene.bin");require(SUCCEEDED(saved.code),"saved global-order binary loads");
    oracle(saved.state,expected);
    const auto first=readJson(package/L"manifest.json");require(first.at("objectOrder")==expected,"new manifest authenticates current stable sequence");
    const auto requirements=content::parseContract(first.at("contentContract")).requirements;
    auto oldHost=content::wallpaperHudRuntime();std::erase(oldHost.supportedCapabilities,"asset-object-order");
    require(content::checkCompatibility(requirements,content::wallpaperHudRuntime()).compatible &&
        !content::checkCompatibility(requirements,oldHost).compatible,"ordered output explicitly requires a host supporting asset-object-order");
    f.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
    auto identity=metadata(f.scene).at("instances").at(0).at("id").get<std::string>();oracle(f.scene,expected,identity);
    AssetScriptEdit reorder;reorder.operation=AssetScriptOperation::Reorder;reorder.order={"b","a"};
    f.scene=asset_script::editWorkspace(f.scene,reorder);oracle(f.scene,expected,identity);
    AssetScriptEdit move;move.operation=AssetScriptOperation::Move;move.scriptId="b";move.objects={runtime(f.scene,identity,30)};
    f.scene=asset_script::editWorkspace(f.scene,move);oracle(f.scene,expected,identity);
    f.saveRevision(id,identity);
    require(readJson(package/L"manifest.json").at("objectOrder")==expected,"file order and membership cannot reorder authored objects");
    const auto source=f.root/L"source-only-order";
    std::filesystem::copy(profile_detail::ioPath(package),profile_detail::ioPath(source),std::filesystem::copy_options::recursive);
    std::filesystem::remove(profile_detail::ioPath(source/L"scene.bin"));
    const auto sourceManifest=readJson(source/L"manifest.json");
    oracle(f.scene,expected,identity); // Fresh source/ZIP consumers below exercise reopening.
    const auto beforeClone=f.scene;const auto clone=reserveObjectId(f.scene.nextObjectId);
    auto copied=object(f.scene,runtime(f.scene,identity,40));copied.id=clone;f.scene.objects.push_back(copied);
    asset_script::reconcileWorkspace(f.scene,&beforeClone,"",{{clone,"a"}});
    const auto clonedInstance=instance(f.scene,identity);
    ObjectId cloneStable{};for (const auto& entry:clonedInstance.at("elements").items())
        if (entry.value()==clone) cloneStable=std::stoull(entry.key());
    auto withClone=expected;withClone.push_back(cloneStable);oracle(f.scene,withClone,identity);
    auto afterClone=f.scene;afterClone.generation=beforeClone.generation+1;
    SceneEditTransaction cloneEdit;cloneEdit.before=beforeClone;require(SUCCEEDED(cloneEdit.prepare(afterClone)),"clone history candidate prepares");
    SceneHistory history;history.record(cloneEdit,{},{});ProbeState undone,redone;SceneHistory::Images images;
    require(SUCCEEDED(history.prepare(cloneEdit.candidate,false,undone,images)),"native history prepares clone Undo");
    asset_script::retainHighwater(undone,cloneEdit.candidate);history.complete(false);oracle(undone,expected,identity);
    require(SUCCEEDED(history.prepare(undone,true,redone,images)),"native history prepares clone Redo");
    asset_script::retainHighwater(redone,undone);history.complete(true);oracle(redone,withClone,identity);
    require(redone.nextObjectId>=afterClone.nextObjectId && instance(undone,identity).at("nextStableId")>=instance(afterClone,identity).at("nextStableId"),"history keeps runtime and stable ID fences");
    f.scene=std::move(redone);const auto beforeDelete=f.scene;const auto removed=runtime(f.scene,identity,30);
    std::erase_if(f.scene.objects,[&](const auto& value){return value.id==removed;});
    asset_script::reconcileWorkspace(f.scene,&beforeDelete,"");auto afterDelete=withClone;
    afterDelete.erase(std::find(afterDelete.begin(),afterDelete.end(),Json(30u)));oracle(f.scene,afterDelete,identity);
    auto deletion=f.scene;deletion.generation=beforeDelete.generation+1;
    SceneEditTransaction deleteEdit;deleteEdit.before=beforeDelete;require(SUCCEEDED(deleteEdit.prepare(deletion)),"delete history candidate prepares");
    history.clear();history.record(deleteEdit,{},{});
    require(SUCCEEDED(history.prepare(deleteEdit.candidate,false,undone,images)),"native history prepares deletion Undo");
    asset_script::retainHighwater(undone,deleteEdit.candidate);history.complete(false);oracle(undone,withClone,identity);
    require(SUCCEEDED(history.prepare(undone,true,redone,images)),"native history prepares deletion Redo");
    asset_script::retainHighwater(redone,undone);history.complete(true);oracle(redone,afterDelete,identity);f.scene=std::move(redone);
    f.saveRevision(id,identity);oracle(f.scene,afterDelete,identity);
    const auto archive=f.root/L"ordered.hudasset";f.accept({{"action","asset.exportLocal"},{"id",id},{"path",profile_detail::utf8(archive.wstring())}});
    Fixture imported(f.root/L"ordered-consumer");imported.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    imported.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
    oracle(imported.scene,afterDelete,metadata(imported.scene).at("instances").at(0).at("id").get<std::string>());
    Fixture sourceConsumer(f.root/L"source-order-consumer");
    sourceConsumer.accept({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
    sourceConsumer.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
    oracle(sourceConsumer.scene,expected,metadata(sourceConsumer.scene).at("instances").at(0).at("id").get<std::string>());
    const auto before=encoded(sourceConsumer.scene);const auto files=durableFiles(sourceConsumer.root);unsigned badIndex=0;
    for (const auto& value:Json::array({Json::array({40u,10u,30u,30u}),Json::array({40u,10u,30u}),Json::array({40u,10u,30u,20u,99u}),
        Json::array({40u,10u,30u,99u}),Json::array({40u,10u,30u,-1}),Json::array({40u,10u,30u,20.5}),Json::array({40u,10u,30u,"20"}),Json(nullptr),Json::object()})) {
        auto invalid=sourceManifest;invalid["assetId"]=id+"-bad-"+std::to_string(badIndex++);invalid["objectOrder"]=value;resign(invalid);writeJson(source/L"manifest.json",invalid);
        require(FAILED(sourceConsumer.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}}).code) && encoded(sourceConsumer.scene)==before && durableFiles(sourceConsumer.root)==files,"invalid authenticated order rejects without saving or changing retained data");
    }
    auto tampered=sourceManifest;tampered["assetId"]=id+"-hash-edit";std::reverse(tampered["objectOrder"].begin(),tampered["objectOrder"].end());writeJson(source/L"manifest.json",tampered);
    require(FAILED(sourceConsumer.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}}).code) && durableFiles(sourceConsumer.root)==files,"order changes are covered by the logical hash");
    auto missingOrder=sourceManifest;
    missingOrder["assetId"]=id+"-missing-order";missingOrder.erase("objectOrder");
    resign(missingOrder);writeJson(source/L"manifest.json",missingOrder);
    const auto missing=sourceConsumer.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
    require(FAILED(missing.code) && !missing.scene && encoded(sourceConsumer.scene)==before &&
        durableFiles(sourceConsumer.root)==files,"authenticated missing object order rejects without applying");
    auto missingCapability=sourceManifest;missingCapability["assetId"]=id+"-missing-order-capability";
    auto& capabilities=missingCapability["contentContract"]["requirements"]["requiredCapabilities"];
    capabilities.erase(std::remove(capabilities.begin(),capabilities.end(),Json("asset-object-order")),capabilities.end());
    writeJson(source/L"manifest.json",missingCapability);
    const auto unsupported=sourceConsumer.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
    require(FAILED(unsupported.code) && !unsupported.scene && encoded(sourceConsumer.scene)==before &&
        durableFiles(sourceConsumer.root)==files,"explicit object order requires its declared capability");
    Fixture pair(f.root/L"two-overlapping-roots");pair.scene=unowned;pair.scene.libraryMetadata.clear();
    std::erase_if(pair.scene.objects,[](const auto& value){return value.id!=10 && value.id!=20;});pair.scene.selectedId=10;prepare(pair.scene);
    const auto pairOrder=Json::array({10u,20u});oracle(pair.scene,pairOrder);
    pair.accept({{"action","asset.saveSelection"},{"assetScripts",Json::array({row("a",0,Json::array({10u})),row("b",1,Json::array({20u}))})}},{10,20});
    const auto pairId=pair.library.model().at("assets").back().at("id").get<std::string>();
    pair.accept({{"action","asset.openForEditing"},{"id",pairId},{"decision","discard"}});
    auto pairIdentity=metadata(pair.scene).at("instances").at(0).at("id").get<std::string>();
    pair.scene=asset_script::editWorkspace(pair.scene,reorder);pair.saveRevision(pairId,pairIdentity);
    oracle(pair.scene,pairOrder,pairIdentity);
    Fixture pairReopened(pair.root/L"fresh-reopen");
    pairReopened.accept({{"action","asset.importSource"},{"path",profile_detail::utf8(pair.package(pairId,pair.latest(pairId)).wstring())}});
    pairReopened.accept({{"action","asset.openForEditing"},{"id",pairId},{"decision","discard"}});
    const auto reopenedIdentity=metadata(pairReopened.scene).at("instances").at(0).at("id").get<std::string>();
    oracle(pairReopened.scene,pairOrder,reopenedIdentity);
}
void assetScriptCurrentFormat(Fixture& f) {
    auto parent=SceneObject::create(40),child=SceneObject::create(10);
    parent.name=L"Parent";child.name=L"Child";
    f.scene.objects={saveObject(parent),saveObject(child)};f.scene.links={{40,10}};f.scene.selectedId=40;
    prepare(f.scene);
    const auto script=[](const char* id,const char* path,unsigned order,ObjectId owner) {
        return Json{{"id",id},{"path",path},{"order",order},{"objectIds",Json::array({owner})},
            {"userControls",Json::array()}};
    };
    f.accept({{"action","asset.saveSelection"},{"name","Current script fixture"},{"assetScripts",Json::array({
        script("root","scripts/분류 😶.ascrt",0,40),script("child","scripts/child.ascrt",1,10)})}},{40});
    const auto id=f.library.model().at("assets").back().at("id").get<std::string>();
    const auto package=f.package(id,f.latest(id));
    const auto manifest=readJson(package/L"manifest.json");
    Fixture imported(f.root/L"current-script-consumer");
    imported.accept({{"action","asset.importSource"},{"path",profile_detail::utf8(package.wstring())}});
    const auto accepted=encoded(imported.scene);
    const auto installed=durableFiles(imported.root);
    const auto copySource=[&](const Path& destination) {
        std::filesystem::copy(profile_detail::ioPath(package),profile_detail::ioPath(destination),
            std::filesystem::copy_options::recursive);
    };
    const auto rejected=[&](const Path& source,const char* message) {
        const auto result=imported.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
        require(FAILED(result.code) && !result.scene && encoded(imported.scene)==accepted &&
            durableFiles(imported.root)==installed,message);
    };

    const auto oldSuffix=f.root/L"legacy-json-source";
    copySource(oldSuffix);
    auto jsonManifest=manifest;jsonManifest["assetId"]=id+"-json";
    auto& entry=jsonManifest.at("scripts").at(0);
    const auto originalPath=entry.at("path").get<std::string>();
    const std::string oldPath="scripts/분류 😶.json";
    std::filesystem::rename(profile_detail::ioPath(oldSuffix/profile_detail::path(originalPath)),
        profile_detail::ioPath(oldSuffix/profile_detail::path(oldPath)));
    entry["path"]=oldPath;
    resignScriptManifest(jsonManifest);writeJson(oldSuffix/L"manifest.json",jsonManifest);
    rejected(oldSuffix,"authenticated JSON declaration paths are rejected without changing installed data");

    for (const unsigned version:{1,2,3}) {
        const auto source=f.root/(L"old-script-v"+std::to_wstring(version));
        copySource(source);
        auto oldManifest=manifest;oldManifest["assetId"]=id+"-v"+std::to_string(version);
        const auto path=source/profile_detail::path(originalPath);
        auto document=readJson(path);document["version"]=version;
        oldManifest["scripts"][0]["sha256"]=scriptSha256(document.dump());
        writeJson(path,document);resignScriptManifest(oldManifest);writeJson(source/L"manifest.json",oldManifest);
        rejected(source,"authenticated old script versions are rejected without changing installed data");
    }

    const auto missingCapability=f.root/L"missing-ascrt-capability";
    copySource(missingCapability);
    auto missing=manifest;missing["assetId"]=id+"-missing-cap";
    auto& capabilities=missing["contentContract"]["requirements"]["requiredCapabilities"];
    capabilities.erase(std::remove(capabilities.begin(),capabilities.end(),Json("asset-script-ascrt")),capabilities.end());
    writeJson(missingCapability/L"manifest.json",missing);
    rejected(missingCapability,"ascrt declarations require their mandatory capability before applying");
}
void assetScriptRoundTrip(Fixture& f) {
    auto source=SceneObject::createGroup(10),target=SceneObject::createGroup(30);
    source.name=L"Source";target.name=L"Inventory";
    for (auto* group:{&source,&target}) {
        auto& config=*group->custom.objectGroup;config.countX=1;config.countY=1;
        config.templateId=group->id+1;config.cells.clear();config.cells[{0,0}]=group->id+1;
        auto cell=SceneObject::createSlot(group->id+1);cell.custom.slot->cell=SlotGridCell{0,0};
        f.scene.objects.push_back(saveObject(*group));f.scene.objects.push_back(saveObject(cell));
        f.scene.links.push_back({group->id,cell.id});
    }
    auto& inventory=object(f.scene,30);inventory.custom.slotPresentation=SlotPresentationComponent{10,true,1.0};
    f.scene.selectedId=10;prepare(f.scene);
    const Json option={{"id","inventory-hotbar-link"},{"label","핫바 연동"},{"target",{{"objectId",30u}}},
        {"field","slotPresentation.sourceEnabled"},{"kind","boolean"}};
    const Json scripts=Json::array({
        {{"id","hotbar"},{"path","scripts/hotbar.ascrt"},{"order",0u},{"objectIds",Json::array({10,11})},
            {"userControls",Json::array()}},
        {{"id","inventory"},{"path","scripts/인벤토리 😶.ascrt"},{"order",1u},{"objectIds",Json::array({30,31})},
            {"userControls",Json::array({option})}}});
    f.accept({{"action","asset.saveSelection"},{"name","Script fixture"},{"assetScripts",scripts}},{10,30});
    const auto asset=f.library.model().at("assets").back().at("id").get<std::string>();
    const auto revision=f.latest(asset);
    const auto first=readJson(f.package(asset,revision)/L"manifest.json");
    require(first.at("version")==12 && !first.contains("studioOptions") && !first.contains("userControls") && first.at("scripts").size()==2,
        "v12 manifest contains only script index rather than mutable global option declarations");
    require(first.at("scripts")[0].at("path")=="scripts/hotbar.ascrt" &&
        first.at("scripts")[1].at("path")=="scripts/인벤토리 😶.ascrt",
        "writer preserves actual ascrt declaration paths");
    const auto requirements=content::parseContract(first.at("contentContract")).requirements;
    auto oldHost=content::wallpaperHudRuntime();std::erase(oldHost.supportedCapabilities,"asset-script-ascrt");
    require(content::checkCompatibility(requirements,content::wallpaperHudRuntime()).compatible &&
        !content::checkCompatibility(requirements,oldHost).compatible,"ascrt output requires explicit host capability support");
    f.accept({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    const auto openedId=metadata(f.scene).at("instances").at(0).at("id").get<std::string>();
    const auto targetId=runtime(f.scene,openedId,30);
    auto workspace=asset_script::readWorkspace(f.scene);
    require(workspace.at("scripts").at(1).at("userControls").at(0).at("target").at("objectId")==targetId,
        "opening maps script-owned options to this exact instance runtime ID");
    object(f.scene,targetId).custom.slotPresentation->sourceEnabled=false;
    workspace["scripts"][1]["path"]="scripts/인벤토리 변경 😶.ascrt";
    asset_script::writeWorkspace(f.scene,workspace);
    require(f.library.studioWorkspaceModel(f.scene).at("dirty").get<bool>(),"value/file metadata participates in workspace dirty fingerprint");
    f.accept({{"action","studio.saveCurrent"}});
    const auto second=readJson(f.package(asset,revision)/L"manifest.json");
    require(second.at("scripts").at(1).at("id")=="inventory" && second.at("scripts").at(1).at("path")=="scripts/인벤토리 변경 😶.ascrt",
        "file rename retains stable script identity in new immutable asset revision");
    const auto document=readJson(f.package(asset,revision)/L"scripts/인벤토리 변경 😶.ascrt");
    const auto object30=std::find_if(document.at("objects").begin(),document.at("objects").end(),[](const Json& value){return value.at("id")==30;});
    require(object30!=document.at("objects").end() && !object30->at("components").at("custom").at("slotPresentation").at("sourceEnabled").get<bool>() &&
        !object30->at("transform").contains("x"),"new revision preserves edited option value while placement stays in layout");
    const auto archive=f.root/L"scripts-export.hudasset";
    f.accept({{"action","asset.exportLocal"},{"id",asset},{"path",profile_detail::utf8(archive.wstring())}});
    Fixture imported(f.root/L"fresh-install");
    imported.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    imported.accept({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    const auto model=imported.library.studioWorkspaceModel(imported.scene);
    require(model.at("scripts").size()==2 && model.at("scripts").at(1).at("path")=="scripts/인벤토리 변경 😶.ascrt" &&
        !model.at("scripts").at(1).at("controls").at(0).at("value").get<bool>() &&
        readJson(imported.package(asset,revision)/L"manifest.json").at("hash")==second.at("hash"),
        "export/fresh install/open preserves filenames, ownership, source option value, and exact logical hash");
    const auto sourceOnly=f.root/L"source-only";
    std::filesystem::copy(f.package(asset,revision),sourceOnly,std::filesystem::copy_options::recursive);
    std::filesystem::remove(sourceOnly/L"scene.bin");
    Fixture compiled(f.root/L"compiled-source");
    compiled.accept({{"action","asset.importSource"},{"path",profile_detail::utf8(sourceOnly.wstring())}});
    compiled.accept({{"action","asset.openForEditing"},{"id",asset}});
    require(compiled.library.studioWorkspaceModel(compiled.scene).at("scripts").size()==2,
        "source-only script declarations compile to a usable derived scene");
    Fixture packSource(f.root/L"pack-source");
    packSource.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    const auto packId=packSource.saveHudPack();
    const auto bundleDirectory=f.root/L"exported-pack-bundle";
    packSource.accept({{"action","preset.exportBundle"},{"id",packId},{"path",profile_detail::utf8(bundleDirectory.wstring())}});
    const auto bundledAsset=bundleDirectory/L"assets"/profile_detail::path(asset+"-"+std::to_string(revision)+".hudasset");
    const auto packRevision=packSource.library.model().at("presets").back().at("latestRevision").get<unsigned>();
    const auto bundledPack=bundleDirectory/L"presets"/profile_detail::path(packId+"-"+std::to_string(packRevision)+".hudpreset");
    library_detail::ZipReader assetZip(profile_detail::ioPath(bundledAsset));
    const auto bundledManifest=Json::parse(assetZip.read("manifest.json"));
    require(bundledManifest.at("hash")==second.at("hash") && assetZip.contains("scripts/hotbar.ascrt") &&
        assetZip.contains("scripts/인벤토리 변경 😶.ascrt"),"preset bundle exports exact script files and asset pin hash");
    Fixture packConsumer(f.root/L"pack-consumer");
    packConsumer.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(bundledAsset.wstring())}});
    packConsumer.accept({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    const auto beforeApplyInstance=metadata(packConsumer.scene).at("instances").at(0).at("id").get<std::string>();
    const auto beforeApplyTarget=runtime(packConsumer.scene,beforeApplyInstance,30);
    object(packConsumer.scene,beforeApplyTarget).custom.slotPresentation->sourceEnabled=true;
    packConsumer.accept({{"action","preset.importLocal"},{"path",profile_detail::utf8(bundledPack.wstring())}});
    packConsumer.accept({{"action","preset.apply"},{"id",packId}});
    const auto appliedInstance=metadata(packConsumer.scene).at("instances").at(0).at("id").get<std::string>();
    require(!object(packConsumer.scene,runtime(packConsumer.scene,appliedInstance,30)).custom.slotPresentation->sourceEnabled,
        "preset bundle applies the exact immutable false option value");
    const auto appliedPackage=profile_detail::path(metadata(packConsumer.scene).at("instances").at(0).at("packagePath").get<std::string>());
    require(readJson(appliedPackage/L"manifest.json").at("hash")==second.at("hash") &&
        std::filesystem::is_regular_file(profile_detail::ioPath(appliedPackage/L"scripts/인벤토리 변경 😶.ascrt")),
        "applied preset uses the exact installed package and retains named source files");
    const auto mismatch=f.root/L"mismatched-derived-binary";
    std::filesystem::copy(f.package(asset,revision),mismatch,std::filesystem::copy_options::recursive);
    auto mismatchedState=loadProbeState(mismatch/L"scene.bin");require(SUCCEEDED(mismatchedState.code),"mismatch fixture binary loads");
    mismatchedState.state.objects.front().name=L"Unexpected binary edit";
    require(SUCCEEDED(saveProbeState(mismatch/L"scene.bin",mismatchedState.state)),"mismatch fixture binary saves");
    require(FAILED(imported.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(mismatch.wstring())}}).code),
        "valid declaration hashes cannot excuse a semantically different valid binary");
    // Alter source without updating its index digest.
    const auto bad=f.root/L"tampered-source";
    std::filesystem::copy(f.package(asset,revision),bad,std::filesystem::copy_options::recursive);
    auto tampered=document;tampered["objects"][0]["name"]="Unexpected source edit";
    writeJson(bad/L"scripts/인벤토리 변경 😶.ascrt",tampered);
    const auto prior=encoded(imported.scene);
    const auto rejected=imported.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(bad.wstring())}});
    require(FAILED(rejected.code) && !rejected.scene && prior==encoded(imported.scene),"tampered declaration is rejected without replacing current scene");
    const auto extra=f.root/L"extra-script-source";
    std::filesystem::copy(f.package(asset,revision),extra,std::filesystem::copy_options::recursive);
    writeJson(extra/L"scripts/unlisted.ascrt",Json::object());
    require(FAILED(imported.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(extra.wstring())}}).code),
        "unindexed script file is rejected rather than silently lost on install");
    auto duplicate=asset_script::readWorkspace(imported.scene);duplicate["scripts"][1]["objectIds"].push_back(duplicate["scripts"][0]["objectIds"][0]);
    bool duplicateRejected=false;try {asset_script::validateWorkspace(imported.scene,duplicate);} catch (...) {duplicateRejected=true;}
    require(duplicateRejected,"duplicate script object ownership is rejected");
    bool aliasRejected=false;try {auto invalid=workspace;invalid["scripts"][1]["path"]="scripts/../outside.ascrt";asset_script::validateWorkspace(f.scene,invalid);} catch (...) {aliasRejected=true;}
    require(aliasRejected,"script traversal path is rejected");
    constexpr auto highId=(std::uint64_t{1}<<63)+17;
    require(asset_script::ids(Json::array({highId})).contains(highId),"script membership accepts full-width unsigned IDs without signed narrowing");
    std::string regressionFailures;
    const auto regression=[&](const char* name,auto&& body) {
        try { body(); }
        catch (const std::exception& error) { regressionFailures+=std::string(name)+": "+error.what()+"; "; }
        catch (HRESULT code) { regressionFailures+=std::string(name)+": HRESULT "+std::to_string(code)+"; "; }
        catch (...) { regressionFailures+=std::string(name)+": unexpected exception; "; }
    };
    regression("derived-order",[&] {
        const auto reordered=f.root/L"reordered-derived-binary";
        std::filesystem::copy(f.package(asset,revision),reordered,std::filesystem::copy_options::recursive);
        auto binary=loadProbeState(reordered/L"scene.bin");require(SUCCEEDED(binary.code),"order fixture loads");
        std::reverse(binary.state.objects.begin(),binary.state.objects.end());
        require(SUCCEEDED(saveProbeState(reordered/L"scene.bin",binary.state)),"order fixture saves");
        Fixture checked(f.root/L"reject-derived-order");const auto before=encoded(checked.scene);
        const auto rejected=checked.raw({{"action","asset.importSource"},{"path",profile_detail::utf8(reordered.wstring())}});
        require(FAILED(rejected.code) && before==encoded(checked.scene),
            "binary-only creation order cannot override the authoritative declarations");
    });
    regression("revision-controls",[&] {
        Fixture edited(f.root/L"revision-controls");const auto [id,identity]=edited.seed();
        edited.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
        const auto currentIdentity=metadata(edited.scene).at("instances").at(0).at("id").get<std::string>();
        AssetScriptEdit add;add.operation=AssetScriptOperation::Add;add.scriptId="child";add.path="scripts/child.ascrt";
        edited.scene=asset_script::editWorkspace(edited.scene,add);
        AssetScriptEdit move;move.operation=AssetScriptOperation::Move;move.scriptId="child";
        move.objects={runtime(edited.scene,currentIdentity,20)};edited.scene=asset_script::editWorkspace(edited.scene,move);
        const auto childRuntime=runtime(edited.scene,currentIdentity,20);
        Json control={{"id","displayName"},{"field","name"},{"kind","text"},
            {"target",{{"objectId",10}}},{"label","Display name"}};
        auto childControl=control;childControl["id"]="childName";childControl["target"]["objectId"]=20u;
        edited.accept({{"action","asset.saveRevision"},{"id",id},{"instanceId",currentIdentity},{"userControls",Json::array({control,childControl})}});
        const auto declared=readJson(edited.package(id,edited.latest(id))/L"scripts/main.ascrt").at("userControls");
        require(declared.size()==1 && declared.at(0).at("id")=="displayName" &&
            readJson(edited.package(id,edited.latest(id))/L"scripts/child.ascrt").at("userControls").at(0).at("id")=="childName",
            "explicit public control is saved in its owning declaration file");
        require(readJson(edited.package(id,edited.latest(id))/L"scripts/child.ascrt").at("userControls").at(0).at("target").at("objectId")==20u &&
            asset_script::readWorkspace(edited.scene).at("scripts").at(1).at("userControls").at(0).at("target").at("objectId")==childRuntime,
            "child control uses its file's stable ID on disk and runtime ID in the workspace");
        edited.saveRevision(id,currentIdentity);
        require(readJson(edited.package(id,edited.latest(id))/L"scripts/main.ascrt").at("userControls")==declared &&
            asset_script::readWorkspace(edited.scene).at("scripts").at(1).at("userControls").size()==1,
            "omitted control input preserves both the saved definition and live workspace ownership");
        childControl["id"]="renamedControl";
        edited.accept({{"action","asset.saveRevision"},{"id",id},{"instanceId",currentIdentity},{"userControls",Json::array({childControl})}});
        require(readJson(edited.package(id,edited.latest(id))/L"scripts/main.ascrt").at("userControls").empty() &&
            readJson(edited.package(id,edited.latest(id))/L"scripts/child.ascrt").at("userControls").size()==1 &&
            readJson(edited.package(id,edited.latest(id))/L"scripts/child.ascrt").at("userControls").at(0).at("id")=="renamedControl",
            "explicit public control replacement does not retain the previous definition");
        const auto exportPath=edited.root/L"controls-export.hudasset";
        edited.accept({{"action","asset.exportLocal"},{"id",id},{"path",profile_detail::utf8(exportPath.wstring())}});
        Fixture restored(edited.root/L"fresh-controls-install");
        restored.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(exportPath.wstring())}});
        restored.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
        require(asset_script::readWorkspace(restored.scene).at("scripts").at(1).at("userControls").at(0).at("id")=="renamedControl",
            "export, fresh install and reopen retain the control's file owner");
        edited.accept({{"action","asset.saveRevision"},{"id",id},{"instanceId",currentIdentity},{"userControls",Json::array()}});
        require(readJson(edited.package(id,edited.latest(id))/L"scripts/main.ascrt").at("userControls").empty() &&
            readJson(edited.package(id,edited.latest(id))/L"scripts/child.ascrt").at("userControls").empty(),"explicit empty controls clears every declaration");
        const auto prior=encoded(edited.scene);
        const auto files=durableFiles(edited.root);
        control["target"]["objectId"]=999999u;
        require(FAILED(edited.raw({{"action","asset.saveRevision"},{"id",id},{"instanceId",currentIdentity},{"userControls",Json::array({control})}}).code) &&
            prior==encoded(edited.scene) && files==durableFiles(edited.root),"invalid public control rejects atomically");
    });
    regression("workspace-revision",[&] {
        Fixture edited(f.root/L"workspace-revision");const auto [id,identity]=edited.seed();
        edited.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
        const auto currentIdentity=metadata(edited.scene).at("instances").at(0).at("id").get<std::string>();
        AssetScriptEdit rename;rename.operation=AssetScriptOperation::Rename;rename.scriptId="main";rename.path="scripts/새 소속 😶.ascrt";
        edited.scene=asset_script::editWorkspace(edited.scene,rename);
        const auto objectId=edited.scene.nextObjectId++;edited.scene.objects.push_back(saveObject(SceneObject::create(objectId)));
        asset_script::reconcileWorkspace(edited.scene,nullptr,"main");
        edited.saveRevision(id,currentIdentity);
        const auto saved=readJson(edited.package(id,edited.latest(id))/L"scripts/새 소속 😶.ascrt");
        require(saved.at("objects").size()==3,"saveRevision preserves current file membership and newly created objects");
        require(asset_script::readWorkspace(edited.scene).at("scripts").at(0).at("path")==rename.path,
            "saveRevision keeps the current workspace source path");
    });
    regression("object-fence",[&] {
        Fixture edited(f.root/L"object-fence");const auto [id,identity]=edited.seed();
        edited.accept({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}});
        const auto currentIdentity=metadata(edited.scene).at("instances").at(0).at("id").get<std::string>();
        const auto addedId=edited.scene.nextObjectId++;
        edited.scene.objects.push_back(saveObject(SceneObject::create(addedId)));
        asset_script::reconcileWorkspace(edited.scene,nullptr,"main");const auto created=edited.scene;
        std::erase_if(edited.scene.objects,[&](const auto& object){return object.id==addedId;});
        asset_script::reconcileWorkspace(edited.scene,&created,"main");
        const auto fence=instance(edited.scene,currentIdentity).at("nextStableId").get<ObjectId>();
        edited.saveRevision(id,currentIdentity);
        require(instance(edited.scene,currentIdentity).at("nextStableId").get<ObjectId>()>=fence,
            "saving a revision preserves the deleted object's stable identity fence");
    });
    require(regressionFailures.empty(),regressionFailures);
}

void assetWorkspaceCompositionAdmission(Fixture& f) {
    const auto [asset,unused]=f.seed();
    const auto [other,unusedOther]=f.seed();
    f.accept({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    const auto identity=metadata(f.scene).at("instances").at(0).at("id").get<std::string>();
    const auto savedState=f.root/L"probe-state.bin";
    require(SUCCEEDED(saveProbeState(savedState,f.scene)),"private initial scene persists");
    const auto before=encoded(f.scene),stateBytes=bytes(savedState);const auto files=durableFiles(f.root);
    for (const auto& command:std::vector<Json>{
        {{"action","asset.add"},{"id",asset}},
        {{"action","asset.removeInstance"},{"instanceId",identity}},
        {{"action","asset.saveSelection"},{"name","must not publish"}}}) {
        const auto result=f.raw(command,{f.scene.objects.front().id});
        require(result.code==E_ACCESSDENIED && result.errorCode=="WORKSPACE_ASSET_COMPOSITION_READ_ONLY" && !result.scene,
            "explicit composition is rejected at admission in an asset workspace");
        require(encoded(f.scene)==before && bytes(savedState)==stateBytes && durableFiles(f.root)==files,
            "rejected composition preserves scene, catalog and immutable bytes");
        asset_script::validateWorkspace(f.scene,asset_script::readWorkspace(f.scene));
    }
    Fixture incoming(f.root/L"incoming");const auto [newAsset,newInstance]=incoming.seed();
    const auto archive=incoming.root/L"incoming.hudasset";
    incoming.accept({{"action","asset.exportLocal"},{"id",newAsset},{"path",profile_detail::utf8(archive.wstring())}});
    const auto imported=f.raw({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    require(SUCCEEDED(imported.code) && !imported.scene && imported.diagnostics.size()==1 &&
        imported.diagnostics.at(0).at("warningCode")=="ASSET_INITIAL_DISPLAY_SKIPPED" && f.latest(newAsset)==1,
        "new import is installed and registered but safely skips initial display");
    require(encoded(f.scene)==before && bytes(savedState)==stateBytes,"safe import preserves authoring scene and ownership");
    const auto installedFiles=durableFiles(f.root);
    const auto repeated=f.raw({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    require(SUCCEEDED(repeated.code) && !repeated.scene && repeated.diagnostics.empty() && durableFiles(f.root)==installedFiles,
        "exact reinstall remains a catalog and scene no-op");
    const auto image=f.root/L"input/catalog.whasset";writeBytes(image,"private catalog-only image resource");
    const auto imageResult=f.raw({{"action","asset.importImage"},{"path",profile_detail::utf8(image.wstring())},{"width",1},{"height",1}});
    require(SUCCEEDED(imageResult.code) && !imageResult.scene && encoded(f.scene)==before,
        "image import remains catalog-only in an asset workspace");
    f.library.reload();
    f.accept({{"action","asset.openForEditing"},{"id",other},{"decision","discard"}});
    f.accept({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    asset_script::validateWorkspace(f.scene,asset_script::readWorkspace(f.scene));
    f.scene.objects.front().transform.x+=5;
    f.accept({{"action","studio.saveCurrent"}});
    require(f.latest(asset)==2,"workspace still opens independently and saves after rejected commands/imports");

    incoming.accept({{"action","asset.openForEditing"},{"id",newAsset},{"decision","discard"}});
    const auto newObject=incoming.scene.nextObjectId++;
    incoming.scene.objects.push_back(saveObject(SceneObject::create(newObject)));
    asset_script::reconcileWorkspace(incoming.scene,nullptr,"main");
    incoming.accept({{"action","studio.saveCurrent"}});
    const auto successor=incoming.root/L"successor.hudasset";
    incoming.accept({{"action","asset.exportLocal"},{"id",newAsset},{"revision",2},{"path",profile_detail::utf8(successor.wstring())}});
    f.accept({{"action","asset.openForEditing"},{"id",newAsset},{"revision",1},{"decision","discard"}});
    const auto successorImport=f.raw({{"action","asset.importLocal"},{"path",profile_detail::utf8(successor.wstring())}});
    require(SUCCEEDED(successorImport.code) && !successorImport.scene && f.latest(newAsset)==2 &&
        f.scene.objects.size()==2 && incoming.scene.objects.size()==3,
        "native topology-changing successor installs without changing the open predecessor");
    const auto predecessorId=metadata(f.scene).at("instances").at(0).at("id").get<std::string>();
    require(SUCCEEDED(saveProbeState(savedState,f.scene)),"predecessor authoring snapshot persists");
    const auto updateBefore=encoded(f.scene),updateStateBytes=bytes(savedState);const auto updateFiles=durableFiles(f.root);
    const auto rejectedUpdate=f.raw({{"action","asset.update"},{"id",newAsset},{"revision",2},{"instanceId",predecessorId}});
    require(rejectedUpdate.code==E_ACCESSDENIED && rejectedUpdate.errorCode=="WORKSPACE_ASSET_COMPOSITION_READ_ONLY" && !rejectedUpdate.scene &&
        updateBefore==encoded(f.scene) && updateStateBytes==bytes(savedState) && updateFiles==durableFiles(f.root),
        "topology-changing update rejects before scene, catalog, owner or packages can change");
    f.library.reload();asset_script::validateWorkspace(f.scene,asset_script::readWorkspace(f.scene));

    Fixture updatingPack(f.root/L"updating-pack");
    updatingPack.accept({{"action","asset.importLocal"},{"path",profile_detail::utf8(archive.wstring())}});
    updatingPack.accept({{"action","asset.importSource"},{"path",profile_detail::utf8(incoming.package(newAsset,2).wstring())}});
    const auto unsavedId=metadata(updatingPack.scene).at("instances").at(0).at("id").get<std::string>();
    updatingPack.accept({{"action","asset.update"},{"id",newAsset},{"revision",2},{"instanceId",unsavedId}});
    require(instance(updatingPack.scene,unsavedId).at("revision")==2 && updatingPack.scene.objects.size()==3,
        "unsaved pack permits a valid successor update");
    const auto oldPackInstance=updatingPack.add(newAsset,1);
    updatingPack.accept({{"action","preset.save"},{"name","Successor update pack"}});
    updatingPack.accept({{"action","asset.update"},{"id",newAsset},{"revision",2},{"instanceId",oldPackInstance}});
    require(instance(updatingPack.scene,oldPackInstance).at("revision")==2 && updatingPack.scene.objects.size()==6,
        "saved preset permits a valid topology-changing successor update");

    Fixture pack(f.root/L"pack");const auto [packAsset,packInstance]=pack.seed();
    const auto second=pack.add(packAsset);pack.accept({{"action","asset.removeInstance"},{"instanceId",second}});
    pack.accept({{"action","preset.save"},{"name","Whole workspace"}});
    const auto third=pack.add(packAsset);pack.accept({{"action","asset.removeInstance"},{"instanceId",third}});
    require(metadata(pack.scene).at("instances").size()==1,"unsaved and saved pack composition remains supported");
}

}

int wmain(int argc,wchar_t** argv) {
    if (argc<2) { std::cerr<<"Expected isolated verification fixture root argument\n"; return 2; }
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED); if (FAILED(com)) return 3;
    const auto output=std::filesystem::absolute(Path(argv[1])).lexically_normal();
    require(output.filename()==L"library"&&output.parent_path().filename()==L"verification-migration01","fixture root must be out/verification-migration01/library");
    const auto run=output/profile_detail::path(profile_detail::token().substr(0,8)); std::filesystem::create_directories(run);
    const std::vector<std::pair<std::string,std::function<void(Fixture&)>>> cases{
        {"asset-workspace-composition-admission",assetWorkspaceCompositionAdmission},
        {"asset-script-global-order",assetScriptGlobalOrder},{"asset-script-roundtrip",assetScriptRoundTrip},
        {"asset-script-current-format",assetScriptCurrentFormat},
        {"explicit-targets",explicitTargets},{"tombstones-and-removal",tombstonesAndRemoval},
        {"layout-user-attachment",layoutAttachment},{"layout-animation-shows",layoutAnimationShows},
        {"old-revision-layout",oldRevisionLayout},
        {"personal-overrides",personalOverrides},{"upstream-deletion-conflict",deletionConflict},
        {"image-filter-override",imageFilterOverride},
        {"nine-slice-density-override",nineSliceDensityOverride},
        {"indicator-bar-preserve-and-grow",indicatorBarPreserveAndGrow},
        {"indicator-bar-local-id-conflict",indicatorBarLocalIdConflict},
        {"indicator-bar-apply-layout-with-local-cells",indicatorBarApplyLayoutWithLocalCells},
        {"indicator-bar-reset-removes-local-cells",indicatorBarResetRemovesLocalCells},
        {"indicator-bar-concurrent-structure-conflict",indicatorBarConcurrentStructureConflict},
        {"retired-stable-id",retiredStableId},{"slot-user-cell-collision",slotCollision},{"slot-shrink-data-loss",slotShrink},
        {"orphan-revision-retry",orphanRevision},{"coordinator-rollback-retry",rollbackAndRetry},
        {"preset-origin-deleted-cards",hudPackOriginAndDeletedCards},{"preset-namespace-resource-roots",hudPackNamespaceAndRoots},
        {"invalid-hudpack-preserves-scene",invalidHudPackPreservesScene},{"catalog-salvage",catalogSalvage},{"future-catalog",futureCatalog},
        {"shared-highlight-ownership",sharedHighlightOwnership},{"typed-action-scope-remap",typedActionRemap},
        {"external-attachment-world-placement",attachmentWorldPlacement},{"independent-item-transform-field-merge",itemTransformFieldMerge},
        {"inactive-slot-remove-user-item",inactiveSlotRemove},
        {"inactive-slot-preserve-update-user-item",inactiveSlotPreserveUpdate},
        {"inactive-slot-apply-layout-user-item",inactiveSlotApplyLayout},
        {"stress-seed-19045",[](Fixture& f){randomSequence(f,19045);}},
        {"stress-seed-111",[](Fixture& f){randomSequence(f,111);}},
        {"stress-seed-20261018",[](Fixture& f){randomSequence(f,20261018);}},
        {"missing-resource-atomicity",missingResource},{"image-file-control-revision",imageFileControlRevision},
        {"deleted-card-retains-placed-controls",deletedCardRetainsPlacedControls},
        {"duplicate-resource-basename",duplicateResourceNames},
        {"late-source-change",lateSourceChange},{"future-asset-manifest",futureManifest},{"locked-catalog-retry",lockedCatalog},
        {"locked-hudpack-revision",lockedHudPackRevision},
        {"empty-hudpack-path-diagnostic",emptyHudPackPathDiagnostic},{"constrained-attachment-world",constrainedAttachmentWorld},
        {"selection-runtime-namespace",selectionNamespace},
        {"child-size-external-update",childSizeExternalAttachmentUpdate},
        {"child-size-external-remove",childSizeExternalParentRemove},
        {"child-size-package-hudpack",childSizePackageHudPackRoundTrip},
        {"duplicate-name-hudpack-update",duplicateNameHudPackUpdateTarget},
        {"component-asset-hudpack-defaults",componentAssetHudPackDefaults}};
    Json results=Json::array(); unsigned failures{};
    unsigned index{};
    for (const auto& [name,test]:cases) {
        const auto directory="c"+std::to_string(index++);
        if (argc>2&&profile_detail::utf8(argv[2])!=name) continue;
        Json result{{"case",name},{"fixture",directory},{"passed",false}};
        try { Fixture fixture(run/profile_detail::path(directory)); test(fixture); result["passed"]=true; }
        catch (const std::exception& error) { result["failure"]=error.what(); ++failures; }
        catch (HRESULT hr) { result["failure"]="unexpected HRESULT"; result["hresult"]=static_cast<std::int32_t>(hr); ++failures; }
        catch (...) { result["failure"]="unexpected exception"; ++failures; }
        std::cout<<result.dump()<<std::endl; results.push_back(std::move(result));
    }
    writeJson(run/L"report.json",{{"suite","migration01-library"},{"cases",results},{"failures",failures}});
    std::cout<<"Evidence: "<<profile_detail::utf8((run/L"report.json").wstring())<<std::endl;
    CoUninitialize(); return failures?1:0;
}
