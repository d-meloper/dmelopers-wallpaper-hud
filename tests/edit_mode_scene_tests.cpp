#include "native/domains/editor/copy_image_component_edit.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_scene.hpp"
#include "native/domains/editor/edit_mode_slot_item_delete.hpp"
#include "native/domains/editor/edit_mode_slot_item_eject.hpp"
#include "native/domains/assets/asset_library.hpp"
#include "native/domains/assets/asset_resource_paths.hpp"
#include "native/image.hpp"
#include "native/image_assets.hpp"
#include "native/profile_transaction.hpp"
#include "native/resource_layer_storage.hpp"
#include "native/domains/editor/object_group_count_preview.hpp"
#include "native/domains/editor/object_group_cut_session.hpp"
#include "native/domains/editor/offscreen_placement.hpp"
#include "native/domains/editor/scene_edit_system.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include "native_probe_host.hpp"
#include <objbase.h>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
using namespace hud::edit_mode;

unsigned failures{};

void check(bool result,const char* label) {
    if (result) return;
    ++failures;
    std::cerr<<"FAIL: "<<label<<'\n';
}

void offscreenPlacementPolicy() {
    using namespace offscreen_placement;
    const Screen single{{0,0,100,100}};
    check(!mostlyOutside({64.9,0,164.9,80},single),"64.9 percent outside requires no confirmation");
    check(mostlyOutside({65,0,165,80},single),"65 percent outside requires confirmation");
    check(mostlyOutside({100,0,200,80},single),"fully outside requires confirmation");
    check(!mostlyOutside({100,0,100,80},single),"empty geometry cannot trigger removal");
    check(!mostlyOutside({100,0,200,80},Screen{}),"missing display data cannot trigger removal");

    Screen monitors{{0,0,100,100}};
    monitors.monitors={
        {L"left",{0,0,100,100},{},96,1,true},
        {L"right",{300,0,500,100},{},144,1,false},
        {L"duplicate",{0,0,100,100},{},96,1,false},
    };
    check(mostlyOutside({100,0,300,80},monitors),"physical gap between monitors is off screen");
    check(!mostlyOutside({288,0,388,80},monitors),"secondary monitor counts in physical pixels");
    check(mostlyOutside({65,0,165,80},monitors),"overlapping monitor rectangles count only once");
    const auto partlyVisible=unionBounds(BoundsRect{30,0,50,80},BoundsRect{120,0,150,80});
    check(partlyVisible && !mostlyOutside(*partlyVisible,single),"visible group bounds protect its outside members");

    const std::array bottomBars{PixelRect{0,80,100,100}};
    check(!mostlyOutside({0,72.98,100,92.98},single,bottomBars),"64.9 percent behind a taskbar stays below the threshold");
    check(mostlyOutside({0,73,100,93},single,bottomBars),"65 percent behind a taskbar reaches the threshold");
    check(mostlyOutside({0,70,100,110},single,bottomBars),"taskbar occlusion and ordinary offscreen area accumulate");
    check(!mostlyOutside({0,75,100,95},single),"an absent taskbar leaves monitor coverage intact");
    const std::array repeatedBars{bottomBars.front(),bottomBars.front()};
    check(!mostlyOutside({0,60,100,100},single,repeatedBars),"overlapping taskbar bounds cannot double-count occlusion");

    Screen stacked=single;
    stacked.monitors={{L"upper",single.pixels},{L"lower",{0,100,100,200}}};
    check(mostlyOutside({0,80,100,99},stacked,bottomBars),"a taskbar counts when the object stops before the adjoining display");
    check(mostlyOutside({0,80,100,100},stacked,bottomBars),"touching the seam without crossing does not exempt taskbar coverage");
    check(!mostlyOutside({0,80,100,105},stacked,bottomBars),"crossing into an adjoining display protects the full shared edge");
    stacked.monitors[1].pixels.right=35;
    check(mostlyOutside({0,80,100,105},stacked,bottomBars),"exactly 65 percent is outside at a partial seam");
    check(!mostlyOutside({0,80,35,105},stacked,bottomBars),"the span that continues into the adjoining display remains visible");
    stacked.monitors[1].pixels={0,101,100,200};
    check(mostlyOutside({0,80,100,105},stacked,bottomBars),"a gap beyond the taskbar is not a shared edge");
    stacked.monitors[1].pixels={100,100,200,200};
    check(mostlyOutside({0,80,100,105},stacked,bottomBars),"corner-only contact cannot shield taskbar area");

    Screen offset=single;
    offset.monitors={{L"primary",single.pixels},{L"secondary",{-120,-30,0,90}},{L"adjacent",{-240,40,-120,90}}};
    const std::array leftBars{PixelRect{-120,-30,-100,90}};
    check(mostlyOutside({-118,-20,-102,20},offset,leftBars),"a vertical taskbar on a negative-origin secondary display counts");
    check(mostlyOutside({-118,50,-102,70},offset,leftBars),"a vertical taskbar counts before crossing the adjoining span");
    check(!mostlyOutside({-125,50,-102,70},offset,leftBars),"crossing a partial vertical seam shields the adjoining span");

    ObjectGraph graph;
    for (const ObjectId id:{1,2,3,4,5,6}) graph.add(id);
    check(graph.connect(1,2) && graph.connect(2,3) && graph.connect(4,5),"construct two object families");
    const EditGroups groups{{"inner",{{ObjectId{3},ObjectId{4}},true}},
        {"outer",{{std::string{"inner"},ObjectId{6}},true}}};
    const EditGroupIndex groupIndex(groups);
    const auto all=[](ObjectId){return true;};
    check(deletionUnits(graph,groups,groupIndex,{2,3,5},all)==std::vector<std::set<ObjectId>>{{1,4,6}},
        "register complete nested group and transform families as one unit");
    check(deletionUnits(graph,{},EditGroupIndex({}),{2,5},all)==std::vector<std::set<ObjectId>>{{1},{4}},
        "independent selections remain independent removal units");
    check(deletionUnits(graph,{},EditGroupIndex({}),{2,3},[](ObjectId id){return id!=1;})==
        std::vector<std::set<ObjectId>>{{2}},"detail edit boundary prevents escalation to its containing scene");
}

SavedObject object(ObjectId id,std::int64_t order,bool exposed=true) {
    SavedObject result;
    result.id=id;
    result.transform.loadOrder=order;
    result.transform.leftClickAllowed=true;
    result.transform.rightClickAllowed=true;
    result.transform.dragAllowed=true;
    result.basic.rectangle.emplace();
    if (exposed) result.basic.editExposure.emplace();
    return result;
}

ProbeState scene(std::initializer_list<SavedObject> objects) {
    ProbeState result;
    result.sceneId="edit-mode-scene";
    result.nextObjectId=100;
    result.objects=objects;
    return result;
}

SceneScope scope() {
    return {"edit-mode-scene",{{1,"asset-instance"},{2,"asset-instance"},{3,"other-instance"}},{1,2,3},{1,2,3}};
}

ObjectOrigin origin(std::string id="object") {
    return {"asset-instance",{"asset",2,std::move(id)}};
}

const SavedObject* find(const ProbeState& scene,ObjectId id) {
    const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& row){return row.id==id;});
    return found==scene.objects.end()?nullptr:&*found;
}

bool sameConversionImage(const SavedObject& left,const SavedObject& right) {
    return left.basic.image && right.basic.image && sameImageComponent(*left.basic.image,*right.basic.image);
}

SceneScope conversionScope(const ProbeState& state) {
    SceneScope result;
    result.sceneId=state.sceneId;
    for (const auto& object:state.objects) {
        result.owners.emplace(object.id,"asset-instance");
        result.members.insert(object.id);
        if (directEditExposure(object)) result.exposed.insert(object.id);
    }
    return result;
}

SceneChange convertGroupTarget(const ProbeState& state,ObjectId id,std::string type,PrefabConversionContent destination) {
    return convertScenePrefab(state,conversionScope(state),id,origin(std::move(type)),std::move(destination),{},{},true);
}

void placementAndIdentity() {
    auto before=scene({object(1,0,false),object(2,1024),object(3,2048)});
    before.links={{1,2}};
    before.libraryMetadata=R"({"version":2,"instances":[{"id":"asset-instance","elements":{"1":1,"2":2}}],"savedState":"unrelated"})";
    auto child=object(0,0);
    child.transform.x=7;
    child.transform.y=-9;
    const std::array nodes{PreparedNode{object(0,0),origin(),{}},PreparedNode{child,origin("image"),0}};
    const Placement placement{"asset-instance",1,{110,95},ObjectPosition::Desktop,SortingLayer::Inventory,false,L"test-display"};
    const auto inserted=insertObjects(before,scope(),nodes,placement);
    check(SUCCEEDED(inserted.code) && inserted.candidate && inserted.selected==100 &&
        inserted.affected==std::set<ObjectId>({100,101}),"allocate fresh IDs for all unplaced public nodes");
    if (!inserted.candidate) return;
    const auto& candidate=*inserted.candidate;
    const auto root=find(candidate,100),copy=find(candidate,101);
    check(root && copy && root->transform.x==110 && root->transform.y==95 && copy->transform.x==7 && copy->transform.y==-9 &&
        root->transform.sortingLayer==SortingLayer::Inventory && root->transform.monitorId==L"test-display",
        "apply destination display and position and keep copied child-local offsets");
    check(std::find(candidate.links.begin(),candidate.links.end(),ObjectLink{1,100})!=candidate.links.end() &&
        std::find(candidate.links.begin(),candidate.links.end(),ObjectLink{100,101})!=candidate.links.end(),
        "attach the created tree to the authorized parent with fresh edges");
    const auto oldMetadata=nlohmann::json::parse(before.libraryMetadata);
    const auto metadata=nlohmann::json::parse(candidate.libraryMetadata);
    const auto edits=readSceneEditsFromJson(metadata);
    check(candidate.nextObjectId==102 && edits.objects==std::map<ObjectId,ObjectOrigin>{{100,origin()},{101,origin("image")}} &&
        metadata.at("instances")==oldMetadata.at("instances") && metadata.at("savedState")=="unrelated",
        "record scene origin without corrupting the immutable instance mapping or other metadata");
    auto wrongParent=placement;
    wrongParent.parent=3;
    check(insertObjects(before,scope(),nodes,wrongParent).code==E_ACCESSDENIED && before.nextObjectId==100,
        "a different instance cannot become the paste parent");
    auto invalid=nodes;
    invalid[1].parent=1;
    check(FAILED(insertObjects(before,scope(),invalid,placement).code),"a prepared tree cannot refer to itself");
    invalid=nodes;
    invalid[1].object.basic.childSize.emplace();
    check(FAILED(insertObjects(before,scope(),invalid,placement).code),"private components cannot cross the public insertion boundary");
}

void sharedImageValues() {
    auto before=scene({object(1,0)});
    auto image=object(999,0);
    image.basic.rectangle.reset();
    image.basic.image=SavedImage{L"C:\\edit-mode-fixture\\image.whasset",64,64};
    const ImageVisualTransform pastedValues{11,-3,2};
    const ImageVisualTransform sharedValues{4,7,1.5};
    const std::array nodes{PreparedNode{image,origin("image"),{},pastedValues}};
    const Placement placement{"asset-instance",{}, {53,17}};
    const auto inserted=insertObjects(before,scope(),nodes,placement);
    check(inserted.candidate && imageVisualFor(inserted.candidate->imageVisuals,image.basic.image->path)==pastedValues,
        "pasting the last copy of a resource installs its public image adjustment");
    before.objects.front().basic.image=image.basic.image;
    before.imageVisuals[imageVisualIdentity(image.basic.image->path)]=sharedValues;
    const auto existing=insertObjects(before,scope(),nodes,placement);
    check(existing.candidate && imageVisualFor(existing.candidate->imageVisuals,image.basic.image->path)==sharedValues,
        "pasting cannot overwrite another live object's shared image adjustment");
}

void publicClockText() {
    const auto before=scene({object(1,0)});
    const auto declaration=parseDeclaration({
        {"version",1},{"emptyMenu",{"add"}},{"objectMenu",nlohmann::json::array()},
        {"anchors",nlohmann::json::array()},
        {"prefabs",nlohmann::json::array({
            {{"id","clock-text"},{"name",{{"ko-KR","시계"},{"en-US","Clock"}}},
                {"components",{"text","clock-text","edit-exposure"}}}
        })}
    });
    const auto& prefab=declaration.prefabs.front();
    const auto source=origin(prefab.id);
    const std::array nodes{PreparedNode{instantiatePrefab(prefab,0,{},true),source,{}}};
    const Placement placement{"asset-instance",{}, {40,60}};
    const auto added=insertObjects(before,scope(),nodes,placement);
    check(added.candidate.has_value(),"a declared public ClockText prefab can be placed");
    if (!added.candidate) return;
    const auto* placed=find(*added.candidate,100);
    check(placed && placed->custom.clockText && placed->basic.text && placed->transform.updateMs==1000 &&
        readSceneEdits(added.candidate->libraryMetadata).objects.at(100)==source,
        "the scene retains the clock text, positive update time and approved prefab origin");
}

void groupsAndRemapping() {
    auto before=scene({object(1,0),object(3,1024),object(2,2048),object(4,3072),object(5,4096)});
    before.objects.front().transform.dragEnabled=false;
    before.objects.front().transform.x=30;
    before.objects[2].transform.x=130;
    writeSceneEdits(before,SceneEdits{{{1,origin()}},{}});
    auto legacy=nlohmann::json::parse(before.libraryMetadata);
    legacy["editMode"]["locked"]={1};before.libraryMetadata=legacy.dump();
    auto verified=scope();
    verified.owners[4]="asset-instance";verified.owners[5]="other-instance";
    verified.exposed.insert({4,5});verified.members.insert({4,5});
    check(canGroupObjects(before,verified,{1,3}),"group boundaries allow different verified owners on the same surface");
    auto mismatch=before;mismatch.objects[2].transform.monitorId=L"other monitor";
    check(!canGroupObjects(mismatch,verified,{1,2}),"group boundaries reject different monitors");
    const auto grouped=groupObjects(before,verified,{1,2});
    check(grouped.candidate && grouped.selection==std::set<ObjectId>{1,2},"create one group with its exact selected leaves");
    if (!grouped.candidate) return;
    const auto& first=*grouped.candidate;
    auto edits=readSceneEdits(first.libraryMetadata);
    const auto inner=edits.groups.begin()->first;
    check(edits.objects==std::map<ObjectId,ObjectOrigin>{{1,origin()}} && edits.groups.at(inner).dragEnabled &&
        !find(first,1)->transform.dragEnabled && find(first,2)->transform.dragEnabled && first.links==before.links,
        "ignore legacy locks, retain individual drag values and initialize the new group from its direct members");
    check(find(first,3)->transform.loadOrder<find(first,1)->transform.loadOrder &&
        find(first,1)->transform.loadOrder<find(first,2)->transform.loadOrder &&
        find(first,2)->transform.loadOrder<find(first,4)->transform.loadOrder && find(first,1)->transform.x==30,
        "coalesce at the frontmost member without changing exterior relative order or positions");
    const auto disabled=setEditDragEnabled(first,verified,{1},false);
    check(disabled.candidate && !readSceneEdits(disabled.candidate->libraryMetadata).groups.at(inner).dragEnabled &&
        find(*disabled.candidate,2)->transform.dragEnabled,"group dragging changes only the group value");
    if (!disabled.candidate) return;
    const auto nested=groupObjects(*disabled.candidate,verified,{1,2,4});
    if (!nested.candidate) {check(false,"group a complete lower group with another verified peer");return;}
    edits=readSceneEdits(nested.candidate->libraryMetadata);
    const EditGroupIndex index(edits.groups);
    const auto outer=*index.parent(inner);
    check(edits.groups.at(outer).dragEnabled && index.leaves(edits.groups,outer)==std::set<ObjectId>{1,2,4},
        "nested group initialization considers the lower group's own setting and the peer");
    constexpr ObjectId largeId=9007199254740993ULL;
    auto remapped=*nested.candidate;
    remapSceneEdits(remapped,{{1,largeId},{2,11}});
    const auto kept=readSceneEdits(remapped.libraryMetadata);
    check(kept.objects==std::map<ObjectId,ObjectOrigin>{{largeId,origin()}} && kept.groups.size()==1 &&
        EditGroupIndex(kept.groups).leaves(kept.groups,inner)==std::set<ObjectId>{11,largeId},
        "remapping preserves a usable nested group and exact wide placement IDs");
    const auto promoted=remapEditGroups(edits.groups,{{1,largeId},{4,12}});
    check(promoted.size()==1 && EditGroupIndex(promoted).leaves(promoted,outer)==std::set<ObjectId>{12,largeId},
        "a partial application promotes surviving direct members into their live parent group");
    pruneSceneEdits(remapped);
    check(readSceneEdits(remapped.libraryMetadata).groups.empty(),"prune removes groups with fewer than two surviving direct units");
    const auto step=reorder(*nested.candidate,verified,1,ObjectReorderOperation::Forward);
    check(step.candidate && step.affected==std::set<ObjectId>{1,2,4} &&
        find(*step.candidate,5)->transform.loadOrder<find(*step.candidate,1)->transform.loadOrder,
        "an order step moves the entire outer block across one neighbouring scene unit");
    if (!step.candidate) return;
    check(!reorder(*step.candidate,verified,1,ObjectReorderOperation::Forward).candidate,"an edge step is a no-op");
    const auto ungrouped=ungroupObjects(*step.candidate,verified,outer,1);
    check(ungrouped.candidate && ungrouped.affected==std::set<ObjectId>{1,2,4} &&
        ungrouped.selection==std::set<ObjectId>{1,2} && ungrouped.selected==1 &&
        readSceneEdits(ungrouped.candidate->libraryMetadata).groups.contains(inner) &&
        find(*ungrouped.candidate,4)->transform.loadOrder==find(*step.candidate,4)->transform.loadOrder,
        "ungroup keeps all children in place and selects only the branch containing the anchor");
    const auto removed=deleteObjects(*step.candidate,verified,1);
    check(removed.candidate && removed.affected==std::set<ObjectId>{1,2,4} &&
        readSceneEdits(removed.candidate->libraryMetadata).groups.empty(),"group deletion is one candidate and clears its metadata");
    try {
        (void)EditGroupIndex(EditGroups{{"a",{{ObjectId{1},std::string("b")},true}},
            {"b",{{ObjectId{2},std::string("a")},false}}});
        check(false,"cyclic group metadata must fail admission");
    } catch (HRESULT code) {check(code==E_INVALIDARG,"group metadata rejects a cycle");}
}

void deletion() {
    auto before=scene({object(1,0),object(2,1024),object(3,2048)});
    before.links={{1,2}};
    before.selectedId=2;
    writeSceneEdits(before,SceneEdits{{{1,origin()},{2,origin()}},{}});
    const auto removed=deleteObjects(before,scope(),1);
    check(SUCCEEDED(removed.code) && removed.candidate && removed.affected==std::set<ObjectId>{1,2} &&
        removed.candidate->objects.size()==1 && removed.candidate->links.empty() &&
        readSceneEdits(removed.candidate->libraryMetadata).objects.empty(),"deletion removes only the authorized subtree and its origin records");
    auto privateChild=before;
    privateChild.objects[1].basic.editExposure.reset();
    check(deleteObjects(privateChild,scope(),1).code==E_ACCESSDENIED,"a private descendant prevents whole-subtree deletion");
    auto foreignScope=scope();
    foreignScope.owners[2]="other-instance";
    check(deleteObjects(before,foreignScope,1).code==E_ACCESSDENIED,"a foreign descendant prevents whole-subtree deletion");
    check(deleteObjects(before,foreignScope,std::set<ObjectId>{1,2}).code==E_ACCESSDENIED,
        "selecting a foreign descendant separately cannot bypass whole-subtree authorization");
    auto referenced=before;
    referenced.objects[2].basic.hoverSend.emplace();
    referenced.objects[2].basic.hoverSend->targetIds={2};
    check(deleteObjects(referenced,scope(),1).code==E_ACCESSDENIED && referenced.objects.size()==3,
        "a surviving object's reference rejects deletion without changing the scene");
    auto withoutOtherBase=scene({object(1,0),object(2,1024)});
    withoutOtherBase.libraryMetadata=R"({"version":2,"instances":[{"id":"asset-instance","elements":{"9":1}}]})";
    writeSceneEdits(withoutOtherBase,SceneEdits{{{2,origin()}},{}});
    const auto lastBase=deleteObjects(withoutOtherBase,scope(),1);
    if (lastBase.candidate) {
        const auto metadata=nlohmann::json::parse(lastBase.candidate->libraryMetadata);
        const auto& owner=metadata.at("instances").at(0);
        check(owner.at("tombstones")==nlohmann::json::array({9}) && owner.at("elements").size()==1 &&
            readSceneEditsFromJson(metadata).objects.contains(2),
            "deleting the last exact member retains the provenance for its editable scene-owned additions");
    } else {
        check(false,"the last exact member can be deleted while its editable scene-owned additions survive");
    }
}

void ordering() {
    auto before=scene({object(1,0),object(2,1024),object(3,2048)});
    before.objects[1].transform.position=ObjectPosition::Topmost;
    const auto moved=reorder(before,scope(),1,ObjectReorderOperation::Forward);
    check(SUCCEEDED(moved.code) && moved.candidate && moved.affected==std::set<ObjectId>{1},
        "order compares cross-instance nodes while the moved closure is explicit");
    if (moved.candidate) {
        check(find(*moved.candidate,1)->transform.loadOrder>find(*moved.candidate,3)->transform.loadOrder &&
            find(*moved.candidate,2)->transform.loadOrder==1024 && uniqueManagedOrders(*moved.candidate),
            "moving forward respects bands and retains global managed labels");
    }
    before.objects[0].basic.inputGroup.emplace();
    before.links={{1,2}};
    check(reorder(before,scope(),1,ObjectReorderOperation::Front).candidate.has_value(),
        "ordinary InputGroup ordering still carries the existing public subtree");
    auto stale=scope();
    stale.sceneId="closed-scene";
    check(reorder(before,stale,1,ObjectReorderOperation::Front).code==HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
        "stale structural operations cannot modify another scene");
}

void occupiedSlotStructuralEdits() {
    auto before=scene({object(1,0),object(2,1024,false),object(3,2048)});
    before.objects[0].basic.inputGroup.emplace();
    before.objects[0].custom.slot.emplace();
    before.objects[1].custom.item.emplace();
    before.links={{1,2}};
    auto verified=scope();
    verified.exposed.erase(2);

    const auto removed=deleteObjects(before,verified,1);
    check(removed.candidate && removed.affected==std::set<ObjectId>{1,2} &&
        removed.candidate->objects.size()==1 && find(*removed.candidate,3) && removed.candidate->links.empty(),
        "delete a public Slot with its own verified Item without direct exposure");
    const auto moved=reorder(before,verified,1,ObjectReorderOperation::Front);
    check(moved.candidate && moved.affected==std::set<ObjectId>{1,2} &&
        find(*moved.candidate,1)->transform.loadOrder>find(*moved.candidate,3)->transform.loadOrder &&
        find(*moved.candidate,2)->transform.loadOrder==find(before,2)->transform.loadOrder,
        "the verified Item follows Slot order visually and keeps its standalone order key");
    auto multi=before;
    multi.objects.push_back(object(4,3072,false));
    const auto movedSelection=reorder(multi,verified,std::set<ObjectId>{1,3},ObjectReorderOperation::Front);
    check(movedSelection.candidate && movedSelection.affected==std::set<ObjectId>{1,2,3},
        "public ordering also carries the Item in a selection across independent instances");

    check(deleteObjects(before,verified,2).code==E_ACCESSDENIED &&
        reorder(before,verified,2,ObjectReorderOperation::Front).code==E_ACCESSDENIED &&
        setEditDragEnabled(before,verified,{2},false).code==E_ACCESSDENIED,
        "inherited Item permission requires a structural edit of its Slot");
    const auto blocksSlot=[&](const ProbeState& state,const SceneScope& allowed,const char* message) {
        check(deleteObjects(state,allowed,1).code==E_ACCESSDENIED &&
            reorder(state,allowed,1,ObjectReorderOperation::Front).code==E_ACCESSDENIED &&
            reorder(state,allowed,std::set<ObjectId>{1,3},ObjectReorderOperation::Front).code==E_ACCESSDENIED,message);
    };
    auto unverified=verified;
    unverified.members.erase(2);
    blocksSlot(before,unverified,"an unverified Item cannot follow a Slot in a structural edit");
    unverified=verified;
    unverified.owners.at(2)="other-instance";
    blocksSlot(before,unverified,"a foreign Item cannot follow a Slot in a structural edit");

    auto protectedScene=before;
    protectedScene.libraryMetadata=R"({"version":2,"instances":[],"editMode":{"version":1,"objects":{},"locked":[2]}})";
    check(deleteObjects(protectedScene,verified,1).candidate.has_value(),"legacy locks are ignored for verified Slot content");
    protectedScene=before;
    protectedScene.objects[1].basic.editExposure.emplace();
    protectedScene.objects[1].disabledComponents.insert(ComponentType::EditExposure);
    blocksSlot(protectedScene,verified,"an Item with selection ignored blocks both Slot operations");
    protectedScene.objects[1].disabledComponents.erase(ComponentType::EditExposure);
    protectedScene.objects[1].disabledComponents.insert(ComponentType::EditExposure);
    blocksSlot(protectedScene,verified,"a disabled EditExposure blocks both Slot operations");
    protectedScene=before;
    protectedScene.objects[1].disabledComponents.insert(ComponentType::Item);
    blocksSlot(protectedScene,verified,"a disabled Item is not carried as Slot content");
    protectedScene=before;
    protectedScene.objects[0].disabledComponents.insert(ComponentType::Slot);
    blocksSlot(protectedScene,verified,"a disabled Slot does not grant structural permission to an Item");
    protectedScene=before;
    protectedScene.objects[1].custom.item.reset();
    blocksSlot(protectedScene,verified,"another kind of private child still blocks both Slot operations");
    protectedScene=before;
    protectedScene.objects[2].basic.hoverSend.emplace().targetIds={2};
    check(deleteObjects(protectedScene,verified,1).code==E_ACCESSDENIED,
        "a surviving object cannot lose its reference to inherited Slot content");
}

void slotItemOrderInDetailScene() {
    auto slot=object(1,0);
    slot.custom.slot.emplace();
    slot.basic.inputGroup.emplace();
    auto item=object(2,1024,false);
    item.custom.item.emplace();
    item.transform.sortingLayer=SortingLayer::DesktopHighlight;
    auto peer=object(3,2048);
    peer.transform.sortingLayer=item.transform.sortingLayer;
    const auto created=detail_scene::create(scene({slot,item,peer}),L"Slot order");
    if (!created.candidate) {check(false,"create the detail-scene order fixture");return;}
    auto before=*created.candidate;
    const auto content=detail_scene::readRegistry(before).contents.front();
    before.links.insert(before.links.end(),{{content,1},{1,2},{content,3}});
    const auto prepared=prepareSceneCandidate(before);
    if (FAILED(prepared)) {check(false,"prepare the fixture with an occupied Slot");return;}
    auto verified=scope();
    verified.exposed.erase(2);
    UserEditBindingPlan bindings;
    bindings.sceneId=before.sceneId;
    const auto world=scene_detail::groupWorld(scene_detail::SceneIndex(before));
    const auto ejected=ejectSlotItem(before,verified,bindings,1,2,world.at(1),world.at(2),1,
        Screen{{0,0,1200,700},96});
    if (!ejected.candidate) {check(false,"eject the Item into its enclosing detail scene");return;}
    const auto& detached=*ejected.candidate;
    const auto& pose=find(detached,2)->transform;
    check(std::ranges::find(detached.links,ObjectLink{content,2})!=detached.links.end() &&
        pose.sortingLayer==item.transform.sortingLayer && pose.loadOrder==item.transform.loadOrder,
        "detail-scene ejection reparents the Item while preserving its standalone order keys");
    verified.exposed.insert(2);
    const auto reordered=reorder(detached,verified,2,ObjectReorderOperation::Front);
    check(reordered.candidate && find(*reordered.candidate,2)->transform.loadOrder>find(*reordered.candidate,3)->transform.loadOrder &&
        find(*reordered.candidate,1)->transform.loadOrder==find(detached,1)->transform.loadOrder,
        "bring-to-front independently orders the ejected Item within its layer");
}

void groupedClipboard() {
    auto slot=object(1,0);
    slot.custom.slot.emplace();slot.basic.inputGroup.emplace();
    slot.transform.x=30;slot.transform.y=22;
    auto item=object(2,1024,false);item.custom.item.emplace();
    auto sibling=object(3,2048);
    sibling.transform.x=145;sibling.transform.y=75;
    auto before=scene({slot,item,sibling});
    before.links={{1,2}};
    auto verified=scope();verified.owners[3]="asset-instance";verified.exposed.erase(2);
    const auto grouped=groupObjects(before,verified,{1,3});
    if (!grouped.candidate) {check(false,"group an approved Slot and sibling together");return;}
    const auto snapshot=SceneSnapshot::fromState(*grouped.candidate);
    UserEditBindingPlan plan;plan.sceneId=before.sceneId;plan.editWorkspaceMembers=verified.members;
    plan.editModeOwners=verified.owners;
    const auto sources=[](ObjectId id) {return std::optional(origin("item-"+std::to_string(id)));};
    std::map<ObjectId,ObjectId> roots;
    const std::array selected{ObjectId{1},ObjectId{3}};
    const auto clipboard=captureClipboard(plan,*snapshot,selected,sources,&roots);
    check(clipboard.size()==3 && clipboard[1].parent==0 && clipboard[2].relativeX==115 && clipboard[2].relativeY==53,
        "the copied unit includes the Slot's verified implicit Item and its sibling's relative pose");
    const auto copiedGroups=remapEditGroups(snapshot->editModeEdits().groups,roots);
    std::vector<PreparedNode> nodes;
    for (const auto& node:clipboard) nodes.push_back({instantiateClipboardNode(node,0),{"asset-instance",node.source},node.parent});
    const auto pasted=insertObjects(*grouped.candidate,verified,nodes,Placement{"asset-instance",{}, {150,150}},copiedGroups);
    if (!pasted.candidate) {check(false,"paste the entire typed group as one native candidate");return;}
    const auto edits=readSceneEdits(pasted.candidate->libraryMetadata);
    const EditGroupIndex index(edits.groups);
    check(edits.groups.size()==2 && index.parent(ObjectId{100}) &&
        index.parent(ObjectId{100})!=index.parent(ObjectId{1}) && index.parent(ObjectId{100})==index.parent(ObjectId{102}) &&
        pasted.selection==std::set<ObjectId>{100,102} && find(*pasted.candidate,102)->transform.x==265 &&
        std::ranges::find(pasted.candidate->links,ObjectLink{100,101})!=pasted.candidate->links.end(),
        "paste renews the group ID, keeps attachment and geometry, and selects only its direct roots");
    try {
        (void)captureClipboard(plan,*snapshot,selected,[&](ObjectId id) {return id==2?std::nullopt:sources(id);});
        check(false,"a missing approved Item source cannot result in a partial copy");
    } catch (const ClipboardObjectError& error) {check(error.object==2,"the refused copy identifies the missing Item");}
}

void sameSceneDuplicate() {
    auto host=object(1,0,false);
    auto source=object(2,1024);
    source.name=L"Source with shadow";
    source.transform.x=30;
    source.transform.y=-12;
    source.transform.rotation=17;
    source.basic.rectangle.reset();
    source.basic.image=SavedImage{L"C:\\edit-mode-fixture\\image.whasset",64,64};
    auto& shadow=source.basic.image->shadow;
    shadow.enabled=true;
    shadow.type=ImageShadowType::Floor;
    shadow.floor.thicknessDip=7;
    auto& outline=source.basic.outline.emplace();
    outline.enabled=true;
    outline.options.value={0x137397,4};
    outline.options.explicitOptions=true;
    source.basic.clickAction=makeObjectAction({4,ObjectActionMode::Toggle});
    auto child=object(4,2048);
    child.transform.x=6;
    child.basic.clickAction=makeObjectAction({3,ObjectActionMode::Enable});
    child.disabledComponents.insert(ComponentType::Rectangle);
    auto before=scene({host,source,child,object(3,3072)});
    before.links={{1,2},{2,4}};
    before.libraryMetadata=R"({"version":2,"instances":[{"id":"asset-instance","elements":{"1":1,"2":2,"4":4}}]})";
    auto verified=scope();
    verified.owners.emplace(4,"asset-instance");
    verified.exposed.insert(4);
    verified.members.insert(4);
    const std::map<ObjectId,ObjectOrigin> origins{{2,origin("image")},{4,origin("child")}};
    std::set<ObjectId> drafts;
    check(SUCCEEDED(prepareSceneCandidate(before)),"normalize the source once before exact duplication");
    const auto duplicated=duplicateObjects(before,verified,{2},2,origins,{},drafts);
    if (!duplicated.candidate) {check(false,"duplicate the complete verified scene subtree");return;}
    const auto& after=*duplicated.candidate;
    const auto* copy=find(after,100);
    const auto* childCopy=find(after,101);
    auto expected=*find(before,2);
    expected.id=100;
    expected.transform.x+=16;
    expected.transform.y-=16;
    expected.transform.loadOrder=copy?copy->transform.loadOrder:0;
    expected.basic.clickAction=makeObjectAction({101,ObjectActionMode::Toggle});
    auto expectedChild=*find(before,4);
    expectedChild.id=101;
    expectedChild.transform.loadOrder=childCopy?childCopy->transform.loadOrder:0;
    check(copy && childCopy && sameSavedObject(expected,*copy) && sameSavedObject(expectedChild,*childCopy),
        "apply the root offset and preserve the remaining pose, name, shadow, outline, disabled components and external references");
    check(duplicated.selected==100 && duplicated.selection==std::set<ObjectId>{100} &&
        duplicated.affected==std::set<ObjectId>({100,101}) && after.nextObjectId==102 && uniqueManagedOrders(after) &&
        std::ranges::find(after.links,ObjectLink{1,100})!=after.links.end() &&
        std::ranges::find(after.links,ObjectLink{100,101})!=after.links.end() &&
        sameSavedObject(*find(before,2),*find(after,2)),
        "duplicate as same-parent sibling with fresh IDs, a cloned subtree, and a single new root selection");
    const auto edits=readSceneEdits(after.libraryMetadata);
    check(edits.objects.at(100)==origins.at(2) && edits.objects.at(101)==origins.at(4),
        "each copied node retains its verified origin");
    verified.owners.at(4)="other-instance";
    check(duplicateObjects(before,verified,{2},2,origins,{},drafts).code==E_ACCESSDENIED && before.nextObjectId==100,
        "refuse a partially foreign subtree before submitting any edits");
}

void duplicateAuthoredImageSources() {
    using nlohmann::json;
    auto source=object(1,0);
    auto child=object(2,1024);
    source.basic.image=SavedImage{L"C:\\edit-mode-fixture\\image.whasset",64,64};
    child.basic.image=SavedImage{{},64,64};
    auto before=scene({source,child});
    before.links={{1,2}};
    const json declaredImage={{"layer","default-draft"},{"state","selected"},
        {"sourceImage",{{"managedFile","image.whasset"},{"assetResourceSource","asset/default/images/canvas.png"}}}};
    const json draftImage={{"assetId","asset"},{"image",{{"layer","default-draft"},{"state","cleared"}}}};
    const json layers={{"version",1},{"instances",{{"asset-instance",{{"assetId","asset"},
        {"objects",{{"21",{{"image",declaredImage}}}}}}}}},{"authoredObjects",{{"2",draftImage}}}};
    const json descriptor={{"id","main"},{"path","scripts/main.ascrt"},{"order",0u},
        {"objectIds",json::array({1,2})},{"userControls",json::array()}};
    before.libraryMetadata=json{{"version",2},{"instances",json::array({{{"id","asset-instance"},{"assetId","asset"},
        {"elements",{{"21",1},{"22",2}}},{"nextStableId",23}}})},
        {asset_script::workspaceKey,{{"version",asset_script::workspaceVersion()},{"assetId","asset"},
            {"scripts",json::array({descriptor})}}},
        {resource_layers::selectionKey,layers}}.dump();
    const std::map<ObjectId,ObjectOrigin> origins{{1,origin("root")},{2,origin("child")}};
    std::set<ObjectId> drafts;
    const auto duplicated=duplicateObjects(before,scope(),{1},1,origins,{},drafts);
    if (!duplicated.candidate) {check(false,"duplicate the authored image sources");return;}
    const auto metadata=json::parse(duplicated.candidate->libraryMetadata);
    const auto& selections=metadata.at(resource_layers::selectionKey);
    const auto& copied=selections.at("authoredObjects");
    check(copied.at("100")==json{{"assetId","asset"},{"image",declaredImage}} &&
        copied.at("101")==draftImage && copied.at("2")==draftImage &&
        selections.at("instances")==layers.at("instances"),
        "a clone carries source links from stable objects and explicit clears from runtime drafts without changing originals");
}

void duplicateOccupiedSlotAdmission() {
    auto slot=object(1,0);
    slot.custom.slot.emplace();
    auto item=object(2,1024);
    item.custom.item.emplace();
    item.basic.editExposure->selectInSlot=true;
    auto before=scene({slot,item});
    before.links={{1,2}};
    const std::map<ObjectId,ObjectOrigin> origins{{1,origin("slot")},{2,origin("item")}};
    std::set<ObjectId> drafts;
    check(!allowsDuplicateSibling(item,slot) &&
        duplicateObjects(before,scope(),{2},2,origins,{},drafts).code==E_ACCESSDENIED,
        "menu admission and execution exclude a second Item under an occupied Slot");
    item.disabledComponents.insert(ComponentType::Item);
    slot.disabledComponents.insert(ComponentType::Slot);
    check(!allowsDuplicateSibling(item,slot),"disabled components still occupy the structural Slot Item position");
    const auto duplicate=duplicateObjects(before,scope(),{1,2},2,origins,{},drafts);
    const auto* copy=duplicate.candidate?find(*duplicate.candidate,100):nullptr;
    check(copy && copy->custom.slot && duplicate.selected==100 &&
        std::ranges::find(duplicate.candidate->links,ObjectLink{100,101})!=duplicate.candidate->links.end(),
        "a nested Item selection follows the duplicated Slot root instead of being admitted as its sibling");
}

void authoredItemPresetRoundTrip(LibraryManager& library,const ProbeState& source,ObjectId itemId,
    ObjectId parentId,ObjectId displayId,ObjectId textId) {
    const auto plan=library.compileUserEditBindings(source);
    const auto& origin=plan->editModeSources.at(itemId);
    const auto* definition=plan->editModePolicies.at(origin.instanceId)->publicCopy(origin.source);
    if (!definition || !definition->tooltip) throw std::runtime_error("read the copied Item's exact verified asset definition");
    const auto basis=SceneSnapshot::fromState(source);
    auto clipboard=captureClipboard(*plan,*basis,std::array{itemId},[&](ObjectId id) {
        return id==itemId?std::optional(origin):std::nullopt;
    });
    if (clipboard.size()!=1) throw std::runtime_error("copy the Item without the private helpers");
    const auto targets=resolveItemTooltipTargets(*definition->tooltip,[&](ObjectId stable) -> ObjectId {
        const auto& elements=basis->instanceDefinition(origin.instanceId)->at("elements");
        const auto found=elements.find(std::to_string(stable));
        return found==elements.end()?0:stateUnsigned(*found);
    });
    if (!targets || targets->display!=displayId || targets->text!=textId)
        throw std::runtime_error("resolve the Item's own exact asset helper pair");
    const std::array nodes{PreparedNode{instantiatePublicObjectCopy(clipboard.front(),0,*definition),
        origin,std::nullopt,std::nullopt,targets}};
    const Placement placement{origin.instanceId,parentId,{640,200},ObjectPosition::Normal,SortingLayer::Inventory};
    const SceneScope scope{source.sceneId,plan->editModeOwners,plan->editWorkspaceMembers,plan->editWorkspaceMembers};
    auto wrongOwner=scope;
    wrongOwner.owners.at(displayId)="foreign-instance";
    check(insertObjects(source,wrongOwner,nodes,placement).code==E_ACCESSDENIED,
        "a copied Item cannot introduce a different instance's display");
    const auto inserted=insertObjects(source,scope,nodes,placement);
    if (!inserted.candidate || !inserted.selected) throw std::runtime_error("insert the verified Item copy");
    const auto saved=library.execute({{"action","preset.save"},{"name","Item copy round trip"}},*inserted.candidate,{});
    if (FAILED(saved.code)) throw std::runtime_error("save the verified Item copy to the isolated public preset");
    const auto pack=library.model().at("presets").back().at("id");
    const auto applied=library.execute({{"action","preset.apply"},{"id",pack}},*inserted.candidate,{});
    if (FAILED(applied.code) || !applied.scene) throw std::runtime_error("restore the Item copy from the isolated public preset");
    const auto reopened=SceneSnapshot::fromState(*applied.scene);
    const auto& elements=reopened->instanceDefinition(origin.instanceId)->at("elements");
    const auto reopenedId=[&](ObjectId stable) {return stateUnsigned(elements.at(std::to_string(stable)));};
    const auto original=reopenedId(itemId);
    const auto& edits=reopened->editModeEdits();
    const auto copied=std::find_if(edits.objects.begin(),edits.objects.end(),[&](const auto& entry) {
        return entry.first!=original && entry.second==origin;
    });
    if (copied==edits.objects.end()) throw std::runtime_error("restore the same authored source as a separate public placement");
    const auto* object=reopened->object(copied->first);
    check(object && object->custom.item && object->custom.item->name==L"Public Fixture Item" &&
        object->custom.item->tooltip && object->custom.item->tooltip->enabled &&
        object->custom.item->tooltip->displayObjectId==reopenedId(displayId) &&
        object->custom.item->tooltip->textObjectId==reopenedId(textId),
        "public preset restores the copied name and resolves private helpers for the new scene");
}

struct TemporaryProfile {
    std::filesystem::path parent=profile_detail::normalized(std::filesystem::weakly_canonical(std::filesystem::temp_directory_path()));
    std::filesystem::path root=parent/profile_detail::path("hud-edit-mode-"+profile_detail::token());
    TemporaryProfile() {
        profile_detail::ordinaryPath(parent,root);
        if (!std::filesystem::create_directory(profile_detail::ioPath(root)))
            throw std::runtime_error("create a fresh isolated edit-mode profile");
    }
    ~TemporaryProfile() {
        // WebView may release its cache handles shortly after the host exits.
        constexpr unsigned cleanupAttempts=100;
        for (unsigned attempt=0;attempt<cleanupAttempts;++attempt) {
            try { profile_detail::removeOwned(parent,root); return; }
            catch (const std::filesystem::filesystem_error& error) {
                const auto code=error.code();
                if (attempt+1==cleanupAttempts || (code!=std::errc::permission_denied &&
                    code.value()!=ERROR_SHARING_VIOLATION && code.value()!=ERROR_DIR_NOT_EMPTY)) {
                    std::cerr<<"Could not remove the isolated edit-mode profile: "<<error.what()<<'\n';
                    break;
                }
                Sleep(100);
            }
            catch (HRESULT code) {
                std::cerr<<"Could not verify ownership of the isolated edit-mode profile: "<<std::hex<<code<<std::dec<<'\n';
                break;
            }
            catch (...) { break; }
        }
        check(false,"remove the isolated edit-mode profile");
    }
};

void ejectCurrentSlotItem(const ProbeState& slotted,const SceneScope& verified) {
    auto source=slotted;
    auto& original=source.objects[1];
    original.custom.item->name=L"Ejected fixture";
    original.transform.sortingLayer=SortingLayer::DesktopHighlight;
    original.basic.clickAction=LaunchAction{L"https://launch.example",true,LaunchType::Text};
    source.objects[3].basic.clickAction=makeObjectAction({original.id,ObjectActionMode::Enable});
    const ObjectOrigin slotOrigin{"asset-instance",{"fixture",40,"slot-occupant"}};
    const ObjectOrigin launchOrigin{"asset-instance",{"fixture",40,"general-object-current"}};
    auto edits=readSceneEdits(source.libraryMetadata);
    edits.objects.emplace(original.id,slotOrigin);
    writeSceneEdits(source,edits);
    UserEditBindingPlan plan;
    plan.sceneId=source.sceneId;
    plan.editWorkspaceMembers.insert(original.id);
    plan.editModeSources.emplace(original.id,slotOrigin);
    auto package=std::make_shared<UserEditVerifiedInstance>();
    package->assetId="fixture";package->revision=40;
    package->definitions.try_emplace({40,launchOrigin.source.prefabId});
    package->prefabEditorLayouts={{"general-object",{{"editor",nlohmann::json::array()}}}};
    plan.verifiedInstances.emplace(slotOrigin.instanceId,package);
    auto policy=std::make_shared<InstancePolicy>();
    policy->assetId="fixture";policy->revision=40;
    PrefabDefinition launchRecipe;
    launchRecipe.id=launchOrigin.source.prefabId;
    launchRecipe.replacesPrefab="general-object";
    launchRecipe.components={PrefabComponent::EditExposure,PrefabComponent::Item};
    policy->declaration.prefabs.push_back(std::move(launchRecipe));
    plan.editModePolicies.emplace(slotOrigin.instanceId,policy);

    const Screen screen{{0,0,1200,700},96};
    const auto& slotPose=source.objects.front().transform;
    const auto itemPose=composeTransform(slotPose,original.transform);
    constexpr double surfaceScale=1.3;
    const auto ejection=ejectSlotItem(source,verified,plan,1,2,slotPose,itemPose,surfaceScale,screen);
    check(SUCCEEDED(ejection.code) && ejection.candidate && ejection.holdObjectEditor &&
        !ejection.selection && ejection.affected==std::set<ObjectId>{1,2},
        "eject one real Item and keep the existing Slot selection");
    if (!ejection.candidate) return;
    const auto& after=*ejection.candidate;
    const auto* ejected=find(after,2);
    const auto* vacated=find(after,1);
    const std::vector<ObjectLink> links{{2,3},{3,6},{4,5}};
    check(ejected && vacated && !vacated->custom.slot->itemSizeLink && after.selectedId==1 &&
        after.links==links && sameSavedObject(*find(source,3),*find(after,3)) &&
        sameSavedObject(*find(source,4),*find(after,4)),
        "ejecting clears the old Slot ratio and preserves the Item subtree and external references");
    if (!ejected) return;
    auto expected=original;
    if (!expected.basic.editExposure) expected.basic.editExposure.emplace();
    expected.transform=ejected->transform;
    const auto slotBounds=scene_detail::objectBodyInPixels(slotPose,screen);
    const auto itemBounds=scene_detail::objectBodyInPixels(ejected->transform,screen);
    check(sameSavedObject(expected,*ejected) && ejected->transform.width==itemPose.width &&
        ejected->transform.height==itemPose.height && ejected->transform.scale==itemPose.scale*surfaceScale &&
        ejected->transform.sortingLayer==original.transform.sortingLayer && ejected->transform.loadOrder==original.transform.loadOrder &&
        ejected->transform.rotation==itemPose.rotation && slotBounds && itemBounds &&
        std::abs(itemBounds->left-slotBounds->right-12)<=0.5 && itemBounds->bottom<=screen.pixels.bottom+0.5,
        "ejected Item keeps its content and displayed size and goes right when the lower exit is outside the work area");
    check(FAILED(ejectSlotItem(source,verified,plan,1,5,slotPose,itemPose,surfaceScale,screen).code),
        "ejecting rejects another Slot's Item");

    const auto attached=SceneSnapshot::fromState(source);
    const auto detached=SceneSnapshot::fromState(after);
    auto standalonePlan=plan;
    standalonePlan.editModeSources.insert_or_assign(2,detached->editModeEdits().objects.at(2));
    check(detached->editModeEdits().objects.at(2)==launchOrigin,
        "detachment saves the normal launch prefab origin");
    check(plan.editorLayoutFor(*attached,2)==nullptr && standalonePlan.editorLayoutFor(*detached,2)==nullptr,
        "a scoped Item or an empty launch declaration has no independent editor layout");
    auto& layout=package->prefabEditorLayouts.at("general-object");
    layout["editor"].push_back({{"id","launch"},{"title",{{"ko-KR","실행 객체"},{"en-US","Launch object"}}},
        {"items",nlohmann::json::array({{{"group","item.launch"}}})}});
    check(standalonePlan.editorLayoutFor(*detached,2)==&layout &&
        objectEditorModel(standalonePlan,*detached,{2}).value("customEditor","")=="launch-object",
        "the detached launch Item resolves its verified replacement prefab's declared layout");

    SceneEditTransaction history;
    history.before=source;
    auto approved=after;
    ++approved.generation;
    const auto commit=history.prepare(std::move(approved));
    check(SUCCEEDED(commit),"approve the ejection as one scene transaction");
    if (FAILED(commit)) return;
    ProbeState undone;
    check(SUCCEEDED(history.reverse(history.candidate,undone)) && undone.links==source.links &&
        readSceneEdits(undone.libraryMetadata).objects.at(2)==slotOrigin &&
        sameSavedObject(*find(source,1),*find(undone,1)) && sameSavedObject(*find(source,2),*find(undone,2)),
        "one Undo returns the Item to its Slot with its former pose and size link");
    TemporaryProfile profile;
    const auto path=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(path,history.candidate)),"save the approved ejection");
    const auto reopened=loadProbeState(path);
    const auto* coldItem=find(reopened.state,2);
    check(SUCCEEDED(reopened.code) && reopened.found && reopened.state.links==links &&
        readSceneEdits(reopened.state.libraryMetadata).objects.at(2)==launchOrigin &&
        coldItem && sameSavedObject(*ejected,*coldItem),"reopening retains the prefab, size and detached topology");
}

void deleteCurrentSlotItem() {
    auto slot=object(1,0);
    slot.custom.slot.emplace();
    slot.transform.x=175;
    slot.transform.y=40;
    slot.transform.rotation=30;
    slot.transform.scale=1.5;
    auto item=object(2,1024,false);
    item.custom.item.emplace();
    item.transform.x=15;
    item.transform.y=-10;
    item.transform.rotation=90;
    item.transform.scale=2;
    slot.custom.slot->itemSizeLink=captureSlotItemLink(slot,item,false);
    auto child=object(3,2048,false);
    child.transform.x=3;
    child.transform.y=4;
    child.transform.rotation=-20;
    child.transform.scale=0.5;
    auto otherSlot=object(4,3072);
    otherSlot.custom.slot.emplace();
    auto otherItem=object(5,4096,false);
    otherItem.custom.item.emplace();
    auto grandchild=object(6,5120,false);
    grandchild.transform.x=-7;
    auto before=scene({slot,item,child,otherSlot,otherItem,grandchild});
    before.links={{1,2},{2,3},{3,6},{4,5}};
    before.selectedId=1;
    before.libraryMetadata=R"({"version":2,"instances":[{"id":"asset-instance","assetId":"fixture","elements":{"1":1,"2":2,"3":3,"4":4,"5":5,"6":6}}]})";
    const auto prepared=prepareSceneCandidate(before);
    check(SUCCEEDED(prepared),"prepare the occupied Slot with its private descendants");
    if (FAILED(prepared)) return;
    auto verified=conversionScope(before);
    verified.members.erase(3);
    verified.members.erase(6);
    ejectCurrentSlotItem(before,verified);

    const auto removal=deleteSlotItem(before,verified,1,2);
    check(SUCCEEDED(removal.code) && removal.candidate && removal.selected==1 &&
        removal.selection==std::set<ObjectId>{1} && removal.affected==std::set<ObjectId>{1,2,3},
        "removing one direct Item retains its selected Slot and marks its reparented child");
    if (!removal.candidate) return;
    const auto& after=*removal.candidate;
    const auto *remainingSlot=find(after,1),*promotedChild=find(after,3),*remainingGrandchild=find(after,6);
    const std::vector<ObjectLink> links{{1,3},{3,6},{4,5}};
    check(!find(after,2) && remainingSlot && remainingSlot->custom.slot && !remainingSlot->custom.slot->itemSizeLink &&
        find(after,5) && sameSavedObject(*find(before,5),*find(after,5)) && after.links==links && promotedChild && remainingGrandchild,
        "the Slot and unrelated Item survive, the obsolete size link is cleared, and deeper links stay attached");
    if (!remainingSlot || !promotedChild || !remainingGrandchild) return;
    const auto previousWorld=composeTransform(composeTransform(find(before,1)->transform,find(before,2)->transform),
        find(before,3)->transform);
    const auto currentWorld=composeTransform(remainingSlot->transform,promotedChild->transform);
    check(std::abs(previousWorld.x-currentWorld.x)<1e-9 && std::abs(previousWorld.y-currentWorld.y)<1e-9 &&
        previousWorld.rotation==currentWorld.rotation && previousWorld.scale==currentWorld.scale &&
        sameSavedObject(*find(before,6),*remainingGrandchild),
        "reparenting keeps the world position, angle and scale and leaves the grandchild's authored values intact");
    const auto metadata=nlohmann::json::parse(after.libraryMetadata);
    check(metadata.at("instances").at(0).at("tombstones")==nlohmann::json::array({2}),
        "retire only the removed Item's exact stable ID");

    const auto clickedOtherItem=deleteSlotItem(before,verified,1,5);
    check(FAILED(clickedOtherItem.code) && !clickedOtherItem.candidate,"another Slot's Item cannot be deleted");
    auto referenced=before;
    referenced.objects[3].basic.hoverSend.emplace().targetIds={2};
    const auto rejected=deleteSlotItem(referenced,verified,1,2);
    check(FAILED(rejected.code) && !rejected.candidate && referenced.links==before.links,
        "an existing reference to the Item prevents the entire removal and reparenting candidate");
    auto conflicting=before;
    conflicting.objects[2].custom.item.emplace();
    conflicting.objects[5].custom.item.emplace();
    conflicting.links={{1,2},{2,3},{2,6},{4,5}};
    const auto validBefore=prepareSceneCandidate(conflicting);
    const auto invalidAfter=deleteSlotItem(conflicting,verified,1,2);
    check(SUCCEEDED(validBefore) && FAILED(invalidAfter.code) && !invalidAfter.candidate,
        "a valid Item tree is preserved when promoting both children would give the Slot two Items");

    SceneEditTransaction history;
    history.before=before;
    auto approved=after;
    ++approved.generation;
    const auto commit=history.prepare(std::move(approved));
    check(SUCCEEDED(commit),"approve the deletion and reparenting in one scene edit");
    if (FAILED(commit)) return;
    ProbeState undone,redone;
    check(SUCCEEDED(history.reverse(history.candidate,undone)) && find(undone,2) &&
        find(undone,1)->custom.slot->itemSizeLink==find(before,1)->custom.slot->itemSizeLink && undone.links==before.links &&
        SUCCEEDED(history.reapply(undone,redone)) && !find(redone,2) && redone.links==links,
        "one Undo restores the former Item, size link and full tree, and Redo repeats the single deletion");

    TemporaryProfile profile;
    const auto path=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(path,history.candidate)),"save the approved Item deletion");
    const auto reopened=loadProbeState(path);
    check(SUCCEEDED(reopened.code) && reopened.found && reopened.state.selectedId==1 &&
        !find(reopened.state,2) && find(reopened.state,3) && find(reopened.state,5) && reopened.state.links==links &&
        sameSavedObject(*find(history.candidate,3),*find(reopened.state,3)),
        "reopening keeps the Slot selection, the remaining Item and the promoted child's saved pose");
}

void nestedGroupsSplitByAnchor() {
    auto before=scene({});
    before.nextObjectId=200;
    SceneScope verified{before.sceneId};
    for (ObjectId id=1;id<=104;++id) {
        auto value=object(id,static_cast<std::int64_t>(id)*1024);
        value.transform.x=static_cast<double>(id);
        before.objects.push_back(std::move(value));
        verified.owners.emplace(id,"asset-instance");
        verified.members.insert(id);
        verified.exposed.insert(id);
    }
    SceneEdits initial;
    for (ObjectId id=7;id<=103;id+=2)
        initial.groups.emplace("existing-"+std::to_string(id),EditGroup{{id,id+1},true});
    writeSceneEdits(before,initial);
    const auto first=groupObjects(before,verified,{1,2});
    if (!first.candidate) {check(false,"create the 50th group");return;}
    const auto second=groupObjects(*first.candidate,verified,{3,4});
    if (!second.candidate) {check(false,"create an independent group beyond 50");return;}
    const std::set<ObjectId> twoGroups{1,2,3,4};
    check(canGroupObjects(*second.candidate,verified,twoGroups) &&
        !canGroupObjects(*second.candidate,verified,{1,3,4}),"group the two complete roots and reject a partial root");
    const auto joined=groupObjects(*second.candidate,verified,twoGroups);
    if (!joined.candidate) {check(false,"join two complete groups");return;}
    const std::set<ObjectId> all{1,2,3,4,5};
    const auto nested=groupObjects(*joined.candidate,verified,all);
    if (!nested.candidate) {check(false,"nest the joined group one more level");return;}
    const auto& state=*nested.candidate;
    const auto groups=readSceneGroups(state.libraryMetadata);
    const EditGroupIndex index(groups);
    const auto left=*index.parent(ObjectId{1}),right=*index.parent(ObjectId{3});
    const auto joinedId=*index.parent(left),root=*index.parent(joinedId);
    check(groups.size()==53 && left!=right && index.parent(right)==joinedId &&
        index.outer(ObjectId{4})==GroupMember{root} && index.outer(ObjectId{7})!=GroupMember{root} &&
        nested.selection==all,"resolve all descendants to the new root and keep other groups independent");
    check(ungroupObjects(state,verified,joinedId,4).code==E_ACCESSDENIED &&
        ungroupObjects(state,verified,root,6).code==E_ACCESSDENIED,"reject a nested group or foreign anchor");

    const auto leaf=ungroupObjects(state,verified,root,5);
    check(leaf.candidate && leaf.selection==std::set<ObjectId>{5} && leaf.selected==5,
        "select one direct object if the anchor belongs to that object");
    const auto firstSplit=ungroupObjects(state,verified,root,4);
    if (!firstSplit.candidate) {check(false,"remove the outer group");return;}
    check(firstSplit.affected==all && firstSplit.selection==twoGroups && firstSplit.selected==4 &&
        readSceneGroups(firstSplit.candidate->libraryMetadata).contains(joinedId) &&
        !readSceneGroups(firstSplit.candidate->libraryMetadata).contains(root),"the first split retains both nested groups");
    const auto secondSplit=ungroupObjects(*firstSplit.candidate,verified,joinedId,4);
    if (!secondSplit.candidate) {check(false,"remove the next outer group");return;}
    const auto releasedGroups=readSceneGroups(secondSplit.candidate->libraryMetadata);
    check(secondSplit.selection==std::set<ObjectId>{3,4} && secondSplit.selected==4 &&
        releasedGroups.contains(left) && releasedGroups.contains(right) && !releasedGroups.contains(joinedId),
        "the second split selects only the right branch and preserves the left branch");
    const auto finalSplit=ungroupObjects(*secondSplit.candidate,verified,right,4);
    check(finalSplit.candidate && finalSplit.selection==std::set<ObjectId>{4} &&
        readSceneGroups(finalSplit.candidate->libraryMetadata).contains(left) &&
        std::ranges::equal(state.objects,finalSplit.candidate->objects,sameSavedObject),
        "the third split keeps the object placement and sorting order of the entire scene");

    std::map<ObjectId,ObjectOrigin> origins;
    for (const auto id:all) origins.emplace(id,origin());
    std::set<ObjectId> drafts;
    const auto copy=duplicateObjects(state,verified,{4},4,origins,{},drafts);
    check(copy.candidate && copy.affected==std::set<ObjectId>{200,201,202,203,204} &&
        readSceneGroups(copy.candidate->libraryMetadata).size()==57,"duplicate the complete nested root with fresh group IDs");
    const auto removed=deleteObjects(state,verified,4);
    check(removed.candidate && removed.affected==all && readSceneGroups(removed.candidate->libraryMetadata)==initial.groups,
        "delete the complete nested root without touching independent groups");

    TemporaryProfile profile;
    const auto path=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(path,state)),"save more than 50 groups through native persistence");
    const auto reopened=loadProbeState(path);
    check(SUCCEEDED(reopened.code) && reopened.found && readSceneGroups(reopened.state.libraryMetadata)==groups,
        "cold reload preserves the entire nested group tree above 50 groups");
}

void bundleMembershipInEditGroups() {
    auto first=object(1,0);
    auto second=object(2,1024);
    first.basic.rectangle.reset();
    second.basic.rectangle.reset();
    first.custom.objectGroup.emplace();
    second.custom.objectGroup.emplace();
    auto state=scene({first,second,object(3,2048),object(4,3072)});
    writeSceneEdits(state,SceneEdits{{{1,origin("object-group")},{2,origin("object-group")},{3,origin()},{4,origin()}},{}});
    auto member=object(0,0);
    member.basic.rectangle.reset();
    member.basic.image=SavedImage{L"",60,60};
    initializePublicObjectGroup(state,1,"image-object",member);
    initializePublicObjectGroup(state,2,"image-object",member);
    const auto scope=conversionScope(state);
    const auto firstGrid=*find(state,1)->custom.objectGroup;
    const auto secondGrid=*find(state,2)->custom.objectGroup;
    const auto cell=firstGrid.cells.begin()->second;
    const auto anotherCell=std::next(firstGrid.cells.begin())->second;
    const auto firstLayer=groupObjects(state,scope,{1,3});
    if (!firstLayer.candidate) {check(false,"an exposed bundle and its sibling form a manual group");return;}
    check(firstLayer.selection==std::set<ObjectId>{1,3} && firstLayer.candidate->links==state.links &&
        find(*firstLayer.candidate,1)->custom.objectGroup==firstGrid && firstLayer.affected.contains(cell) &&
        firstLayer.affected.contains(anotherCell) && !firstLayer.affected.contains(firstGrid.templateId),
        "manual grouping registers the grid root and orders its visible cells together");
    check(!canGroupObjects(state,scope,{cell,anotherCell}) && !canGroupObjects(state,scope,{firstGrid.templateId,cell}),
        "managed cells and the hidden grid template cannot become independent edit-group members");
    const auto checkEligibility=[&](const SceneScope& verified,const std::set<ObjectId>& selected,bool expected) {
        const auto accepted=SceneSnapshot::fromState(*firstLayer.candidate);
        const edit_mode::scene_detail::SceneIndex graph(*firstLayer.candidate);
        std::set<ObjectId> lookedUp;
        const auto result=canGroupObjects(accepted->header().sceneId,verified,accepted->editModeEdits().groups,
            accepted->editGroupIndex(),graph.graph,selected,[&](ObjectId id) {
                lookedUp.insert(id);
                return accepted->object(id);
            });
        check(result==expected && result==canGroupObjects(*firstLayer.candidate,verified,selected),
            "accepted group eligibility agrees with structural authoring");
        return lookedUp;
    };
    check(checkEligibility(scope,{1,2,3},true)==std::set<ObjectId>{1,2,3},
        "group menu eligibility reads the selected roots and avoids unrelated objects and bundle cells");
    checkEligibility(scope,{1,2},false);
    checkEligibility(scope,{cell,4},false);
    auto mixed=scope;
    mixed.owners.at(4)="other-instance";
    checkEligibility(mixed,{2,4},false);
    mixed=scope;
    mixed.exposed.erase(1);
    checkEligibility(mixed,{2,4},true);
    checkEligibility(mixed,{1,3,4},false);
    mixed=scope;
    mixed.sceneId="different-scene";
    checkEligibility(mixed,{1,2,3},false);
    const auto nested=groupObjects(*firstLayer.candidate,scope,{1,2,3});
    if (!nested.candidate) {check(false,"an independent bundle can join an existing manual group");return;}
    const auto groups=readSceneGroups(nested.candidate->libraryMetadata);
    const EditGroupIndex index(groups);
    const auto inner=*index.parent(ObjectId{1});
    const auto outer=*index.parent(ObjectId{2});
    check(inner!=outer && index.parent(inner)==outer && index.leaves(groups,outer)==std::set<ObjectId>{1,2,3} &&
        nested.candidate->links==state.links && find(*nested.candidate,2)->custom.objectGroup==secondGrid,
        "nest both bundle roots without changing cell ownership or topology");

    const auto reversed=ungroupObjects(*nested.candidate,scope,outer,1);
    check(reversed.candidate && reversed.selection==std::set<ObjectId>{1,3} &&
        readSceneGroups(reversed.candidate->libraryMetadata)==readSceneGroups(firstLayer.candidate->libraryMetadata) &&
        reversed.candidate->links==state.links,"undo one group level without detaching a bundle's managed cells");
    const auto moved=planReorder(*nested.candidate,scope,{1},ObjectReorderOperation::Front);
    check(moved.affectedIds.contains(cell) && moved.affectedIds.contains(secondGrid.cells.begin()->second) &&
        !moved.affectedIds.contains(firstGrid.templateId),"ordering a manual group takes the cells of both bundle roots");
    const auto origins=readSceneEdits(nested.candidate->libraryMetadata).objects;
    std::set<ObjectId> drafts;
    const auto copy=duplicateObjects(*nested.candidate,scope,{1},1,origins,{},drafts);
    check(copy.candidate && copy.affected.size()==9 && readSceneGroups(copy.candidate->libraryMetadata).size()==4,
        "duplicate both configurable bundles and all of their managed objects with the enclosing groups");
    const auto removed=deleteObjects(*nested.candidate,scope,1);
    check(removed.candidate && removed.affected.size()==9 && removed.candidate->objects.size()==1 &&
        removed.candidate->objects.front().id==4,"delete the two bundle subtrees and their peer without touching another object");
    auto referenced=*nested.candidate;
    std::ranges::find(referenced.objects,ObjectId{4},&SavedObject::id)->basic.hoverSend=HoverSendComponent{{1}};
    check(deleteObjects(referenced,scope,1).code==E_ACCESSDENIED,"an external reference rejects an entire manual group's deletion");

    auto fixed=state;
    auto& fixedGrid=*std::ranges::find(fixed.objects,ObjectId{2},&SavedObject::id)->custom.objectGroup;
    fixedGrid.publicPrefab.reset();
    fixedGrid.fixedCells=true;
    const auto fixedLayer=groupObjects(fixed,scope,{2,3});
    if (!fixedLayer.candidate) {check(false,"a fixed bundle can join a manual group for transform control");return;}
    check(std::ranges::equal(fixedLayer.candidate->objects,fixed.objects,sameSavedObject) &&
        duplicateObjects(*fixedLayer.candidate,scope,{3},3,origins,{},drafts).code==E_ACCESSDENIED &&
        deleteObjects(*fixedLayer.candidate,scope,3).code==E_ACCESSDENIED &&
        reorder(*fixedLayer.candidate,scope,3,ObjectReorderOperation::Front).code==E_ACCESSDENIED,
        "a grouped fixed bundle preserves OIL and blocks whole-group reorder, deletion and duplication");
    TemporaryProfile profile;
    const auto path=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(path,*nested.candidate)),"save nested object bundles through native persistence");
    const auto reopened=loadProbeState(path);
    const auto* reopenedRoot=find(reopened.state,1);
    check(SUCCEEDED(reopened.code) && reopened.found && reopened.state.links==state.links &&
        readSceneGroups(reopened.state.libraryMetadata)==groups && reopenedRoot && reopenedRoot->custom.objectGroup==firstGrid,
        "cold reopen restores the same manual and managed bundle topology");
}

void groupingNewRootsWithClosedDetailGroups() {
    const auto created=detail_scene::create(scene({object(1,0)}),L"도구 😶");
    if (!created.candidate) {check(false,"create the detail scene for a root grouping regression");return;}
    const auto detail=detail_scene::readRegistry(*created.candidate).contents.front();
    const auto pair=std::array{PreparedNode{object(0,0),origin(),{}},PreparedNode{object(0,1),origin(),{}}};
    const auto detailObjects=insertObjects(*created.candidate,conversionScope(*created.candidate),pair,
        Placement{"asset-instance",detail,{25,40}});
    if (!detailObjects.candidate || !detailObjects.selection) {check(false,"create grouping members in the detail scene");return;}
    const auto detailGroup=groupObjects(*detailObjects.candidate,conversionScope(*detailObjects.candidate),*detailObjects.selection);
    if (!detailGroup.candidate) {check(false,"group the detail scene objects before returning to desktop");return;}

    const auto rootObjects=insertObjects(*detailGroup.candidate,conversionScope(*detailGroup.candidate),pair,
        Placement{"asset-instance",{}, {120,160}});
    if (!rootObjects.candidate || !rootObjects.selection) {check(false,"create the desktop grouping members");return;}
    const auto& state=*rootObjects.candidate;
    const auto& selected=*rootObjects.selection;
    auto desktop=conversionScope(state);
    for (const auto id:*detailObjects.selection) desktop.exposed.erase(id);
    const edit_mode::scene_detail::SceneIndex index(state);
    const auto existingGroups=readSceneGroups(state.libraryMetadata);
    check(canGroupObjects(state,desktop,selected) && canGroupObjects(state.sceneId,desktop,existingGroups,
        EditGroupIndex(existingGroups),index.graph,selected,[&](ObjectId id){return index.find(id);}),
        "a closed detail scene's group cannot disable grouping two newly added desktop objects");
    const auto desktopGroup=groupObjects(state,desktop,selected);
    if (!desktopGroup.candidate) {check(false,"approve the desktop group with the closed detail group present");return;}
    const auto groups=readSceneGroups(desktopGroup.candidate->libraryMetadata);
    const auto root=*selected.begin();
    const auto grouped=EditGroupIndex(groups).parent(root);
    check(groups.size()==2 && grouped && groups.at(existingGroups.begin()->first)==existingGroups.begin()->second &&
        desktopGroup.candidate->links==state.links,"desktop grouping keeps the detail group's definition and all parent edges");
    check(grouped && ungroupObjects(*desktopGroup.candidate,desktop,*grouped,root).candidate,
        "ungroup validates its visible branch while leaving the closed detail group intact");
    check(!canGroupObjects(state,desktop,{root,*detailObjects.selection->begin()}),
        "desktop grouping still rejects a hidden leaf in a different parent boundary");
}

void mixedSourceEditGrouping() {
    auto a=object(1,0);
    auto b=object(3,1024);
    b.transform.sortingLayer=SortingLayer::DesktopHighlight;
    auto state=scene({a,b});
    const SceneEdits edits{{{1,origin()},{3,{"other-instance",{"other-asset",1,"object"}}}},{}};
    writeSceneEdits(state,edits);
    const auto verified=scope();
    const auto grouped=groupObjects(state,verified,{1,3});
    if (!grouped.candidate) {
        check(false,"group exposed siblings across asset sources and sorting layers");
        return;
    }
    const auto& candidate=*grouped.candidate;
    const auto groupedEdits=readSceneEdits(candidate.libraryMetadata);
    check(groupedEdits.objects==edits.objects && groupedEdits.groups.size()==1 && candidate.links==state.links,
        "logical grouping preserves independent sources and scene graph");
    check(find(candidate,1)->transform==a.transform && find(candidate,3)->transform==b.transform,
        "objects on different layers retain their transforms and order");
    const auto members=outerEditSelection(groupedEdits.groups,EditGroupIndex(groupedEdits.groups),{1});
    check(members==std::set<ObjectId>{1,3} &&
        !singleInstanceTargets(verified,members,"asset-instance") &&
        !singleInstanceTargets(verified,members,"asset-instance",&edits.objects),
        "a mixed group cannot be cut, copied or duplicated under a single member's source");
    check(singleInstanceTargets(verified,{1},"asset-instance",&edits.objects) &&
        singleInstanceTargets(verified,{1,2},"asset-instance") &&
        !singleInstanceTargets(verified,{1,2},"asset-instance",&edits.objects),
        "only copy and duplicate require a source recipe for every selected root");
    auto unexposed=verified;
    unexposed.exposed.erase(1);
    check(!singleInstanceTargets(unexposed,{1},"asset-instance") &&
        !singleInstanceTargets(unexposed,{1},"asset-instance",&edits.objects),
        "a known source alone cannot grant access to an unexposed object");
    const auto group=groupedEdits.groups.begin()->first;
    check(ungroupObjects(candidate,verified,group,3).candidate.has_value(),"ungroup across asset sources and sorting layers");

    auto changed=state;
    changed.objects.back().transform.monitorId=L"other";
    check(!canGroupObjects(changed,verified,{1,3}),"grouping rejects different monitors");
    changed=state;
    changed.objects.back().transform.behindDesktopIcons=!b.transform.behindDesktopIcons;
    check(!canGroupObjects(changed,verified,{1,3}),"grouping rejects different presentation surfaces");
    changed=state;
    changed.links.push_back({1,3});
    check(!canGroupObjects(changed,verified,{1,3}),"grouping rejects different parents");
    auto missingOwner=verified;
    missingOwner.owners.erase(3);
    check(!canGroupObjects(state,missingOwner,{1,3}),"grouping still verifies each member's owner");
}

void managedCellObjectCommands() {
    auto root=object(1,0);
    root.basic.rectangle.reset();
    root.custom.objectGroup.emplace();
    auto state=scene({root,object(2,1024)});
    writeSceneEdits(state,SceneEdits{{{1,origin("object-group")},{2,origin()}},{}});
    auto slot=object(0,0);
    slot.custom.slot.emplace();
    auto item=object(0,0);
    item.custom.item.emplace();
    const auto made=initializePublicObjectGroup(state,1,"bubble-slot",slot,{},{},PreparedSlotItem{"slot-item",item});
    const auto grid=*find(state,1)->custom.objectGroup;
    const auto first=grid.cells.at({0,0}),second=grid.cells.at({1,0});
    const auto placedItem=grid.publicPrefab->appliedDefaults.at({0,0}).itemId;
    if (!placedItem || !find(state,placedItem)) {check(false,"create the managed cell Item");return;}
    const std::wstring expectedItemName=L"개별 실행 객체 😶";
    std::ranges::find(state.objects,placedItem,&SavedObject::id)->name=expectedItemName;
    if (FAILED(prepareSceneCandidate(state))) {check(false,"prepare the managed command fixture");return;}

    const auto scope=conversionScope(state);
    const edit_mode::scene_detail::SceneIndex index(state);
    const auto lookup=[&](ObjectId id){return index.find(id);};
    const auto targets=normalizeCommandTargets(index.graph,scope,{first,second,placedItem},lookup);
    check(targets==std::set<ObjectId>{1} && commandTarget(index.graph,scope,grid.templateId,lookup)==grid.templateId,
        "several cells and an attached Item select their grid once, without exposing the hidden template as a command target");
    const auto locked=setEditDragEnabled(state,scope,{first,placedItem},false);
    check(locked.candidate && locked.affected==targets && !find(*locked.candidate,1)->transform.dragEnabled &&
        find(*locked.candidate,placedItem)->transform.dragEnabled==find(state,placedItem)->transform.dragEnabled,
        "a managed member move lock changes only the grid's native setting");
    const auto order=planReorder(state,scope,{placedItem,second},ObjectReorderOperation::Back);
    check(order.affectedIds.contains(1) && order.affectedIds.contains(first) && order.affectedIds.contains(second) &&
        order.affectedIds.contains(placedItem) && !order.affectedIds.contains(grid.templateId),
        "managed Item ordering carries the displayed grid block while leaving the hidden template in place");

    const auto origins=readSceneEdits(state.libraryMetadata).objects;
    std::set<ObjectId> drafts;
    const auto duplicated=duplicateObjects(state,scope,{first,placedItem},placedItem,origins,{},drafts);
    const auto removed=deleteObjects(state,scope,{first,placedItem});
    check(duplicated.candidate && duplicated.selected && duplicated.affected.size()==made.createdObjects.size()+1 &&
        removed.candidate && removed.candidate->objects.size()==1 && find(*removed.candidate,2),
        "duplicate and delete apply exactly once to the full managed subtree");
    const auto grouped=groupObjects(state,scope,{first,second,2});
    if (!grouped.candidate || grouped.selection!=std::set<ObjectId>{1,2}) {
        check(false,"grouping uses the grid and its peer as two distinct units");return;
    }

    UserEditBindingPlan bindings;
    bindings.sceneId=scope.sceneId;
    bindings.editModeOwners=scope.owners;
    bindings.editWorkspaceMembers=scope.members;
    const auto snapshot=SceneSnapshot::fromState(*grouped.candidate);
    const auto owner=[&](ObjectId id) -> std::optional<ObjectOrigin> {
        const auto found=origins.find(id);
        return found==origins.end()?std::nullopt:std::optional(found->second);
    };
    const auto roots=std::array{ObjectId{1},ObjectId{2}};
    std::map<ObjectId,ObjectId> captured;
    auto clip=captureClipboard(bindings,*snapshot,roots,owner,&captured);
    check(clip.size()==state.objects.size() && clip.front().managedObject && !clip.back().managedObject &&
        captured.contains(grid.templateId),"clipboard captures the full grid and the ordinary peer through their own verified copy paths");
    std::vector<PreparedNode> nodes;
    for (auto& node:clip) {
        auto copy=node.managedObject?*node.managedObject:instantiateClipboardNode(node,0);
        copy.transform.x=node.relativeX;
        copy.transform.y=node.relativeY;
        nodes.push_back({std::move(copy),{"asset-instance",node.source},node.parent,{}, {},std::move(node.galleryLayer),{}, {},
            node.sourceObject,node.managedObject.has_value()});
    }
    const auto pasting=insertObjects(*grouped.candidate,scope,nodes,Placement{"asset-instance",{}, {225,180}},
        remapEditGroups(snapshot->editModeEdits().groups,captured));
    if (!pasting.candidate || !pasting.selected || !pasting.selection) {check(false,"paste the managed clipboard candidate");return;}
    const auto& pasted=*pasting.candidate;
    const auto* pastedRoot=find(pasted,*pasting.selected);
    if (!pastedRoot || !pastedRoot->custom.objectGroup || !pastedRoot->custom.objectGroup->publicPrefab) {
        check(false,"paste retains the public grid definition");return;
    }
    const auto& copiedGrid=*pastedRoot->custom.objectGroup;
    const auto itemCopy=copiedGrid.publicPrefab->appliedDefaults.at({0,0}).itemId;
    const auto* slotCopy=find(pasted,copiedGrid.cells.at({0,0}));
    const auto* copiedItem=find(pasted,itemCopy);
    check(pasting.selection->size()==2 && readSceneGroups(pasted.libraryMetadata).size()==2 &&
        copiedGrid.templateId!=grid.templateId && slotCopy && slotCopy->id!=first && itemCopy!=placedItem &&
        slotCopy->custom.slot && slotCopy->custom.slot->itemSizeLink && slotCopy->custom.slot->itemSizeLink->itemId==itemCopy &&
        copiedItem && copiedItem->name==expectedItemName &&
        std::ranges::find(pasted.links,ObjectLink{slotCopy->id,itemCopy})!=pasted.links.end(),
        "paste retains cell data and creates new grid, slot, Item, baseline, edge and edit-group references");
    bindings.editModeOwners.at(placedItem)="foreign-instance";
    try {
        (void)captureClipboard(bindings,*snapshot,roots,owner);
        check(false,"a foreign Item cannot be partially omitted from a managed copy");
    } catch (const ClipboardObjectError& error) {
        check(error.object==placedItem,"managed copy rejects the exact unauthorized descendant");
    }
}

void slotPrefabUsesInstanceReceiver() {
    const auto path="resources/"+std::string(64,'a')+".whasset";
    HoverFeedbackComponent feedback;
    feedback.scale=1.25;feedback.outlineEnabled=false;
    const auto recipe=edit_mode::detail::parsePrefab({
        {"id","bubble-slot"},{"name",{{"ko-KR","Slot"},{"en-US","Slot"}}},
        {"components",{"image","slot","edit-exposure","hover-feedback"}},
        {"image",{{"path",path},{"width",242},{"height",240},{"scale",.37}}},
        {"editAttachedItemThroughSlot",true},
        {"slotAppearance",{{"hoverReceiver",1},{"authoredSlots",{44,47}},{"hoverFeedback",hoverFeedbackJson(feedback)}}}
    });
    auto placed=edit_mode::instantiatePrefab(recipe,0,std::wstring(path.begin(),path.end()),false);
    const auto authoredSender=placed.basic.hoverSend;
    const auto receiverId=edit_mode::preparePrefabHoverTarget(placed,recipe,{{1,500}});
    check(recipe.slotAppearance->authoredSlots==std::vector<ObjectId>{44,47} &&
        authoredSender && authoredSender->targetIds==std::vector<ObjectId>{1} &&
        !placed.basic.hoverSend && receiverId==500 && placed.basic.hoverFeedback==feedback &&
        placed.custom.slot && !placed.custom.item && placed.transform.width==242 && placed.transform.height==240,
        "the public prefab carries the runtime receiver separately from its authored sender");

    ProbeState before;
    initializeSceneIdentity(before);
    before.nextObjectId=1000;
    SavedObject receiver;
    receiver.id=500;
    receiver.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredObject};
    before.objects.push_back(receiver);
    const edit_mode::SceneScope scope{before.sceneId,{{500,"instance"}},{},{500}};
    const edit_mode::Placement placement{"instance",std::nullopt,{70,100}};
    const edit_mode::ObjectOrigin origin{"instance",{"asset",2,recipe.id}};
    const std::array nodes{edit_mode::PreparedNode{placed,origin,std::nullopt,std::nullopt,std::nullopt,{},receiverId}};
    const auto inserted=edit_mode::insertObjects(before,scope,nodes,placement);
    check(SUCCEEDED(inserted.code) && inserted.candidate && inserted.selected==1000 &&
        inserted.candidate->objects.back().basic.hoverSend &&
        inserted.candidate->objects.back().basic.hoverSend->targetIds==std::vector<ObjectId>{500},
        "inserting a standalone Slot accepts its validated HoverDisplay reference");
    auto privateNodes=nodes;
    privateNodes.front().object.basic.hoverSend=HoverSendComponent{{500}};
    check(edit_mode::insertObjects(before,scope,privateNodes,placement).code==E_INVALIDARG,
        "inserting a prebound sender still rejects private data");
    auto wrongOwner=scope;
    wrongOwner.owners.at(500)="other-instance";
    wrongOwner.owners.emplace(501,"instance");
    check(edit_mode::insertObjects(before,wrongOwner,nodes,placement).code==E_ACCESSDENIED,
        "a standalone Slot cannot bind another instance's HoverDisplay");
}

void refreshedImageResetDefaults() {
    const auto root=std::filesystem::absolute(L"refreshed-image-default-fixture");
    const auto oldFile=std::string(64,'a')+".whasset";
    const auto liveFile=std::string(64,'b')+".whasset";
    const auto oldPath=asset_resource_paths::retainedImagePath(root,oldFile,std::string(64,'c')).wstring();
    const auto livePath=asset_resource_paths::retainedImagePath(root,liveFile,std::string(64,'d')).wstring();
    auto exact=object(44,0);
    exact.basic.image=SavedImage{oldPath,64,64};
    exact.custom.slot.emplace();
    exact.basic.image->nineSlice.enabled=true;
    exact.basic.image->nineSlice.left=3;
    auto currentSlice=exact.basic.image->nineSlice;
    currentSlice.left=5;
    auto edited=exact;
    edited.id=11;
    edited.basic.image->path=(root/L"images"/(std::wstring(64,L'e')+L".whasset")).wstring();

    auto state=scene({edited});
    auto baselineImage=resource_data::imageSettings(*exact.basic.image);
    baselineImage["path"]=profile_detail::utf8(oldPath);
    const Json baselineObject={{"id",exact.id},{"components",{{"basic",{{"image",baselineImage}}}}}};
    auto instance=Json{{"id","asset-instance"},{"assetId","asset"},{"revision",40},{"devRevision","r1.dev.40"},
        {"hash",std::string(64,'f')},{"elements",{{"44",edited.id}}},
        {"baseline",{{"objects",Json::array({baselineObject})}}}};
    const auto metadata=Json{{"version",2},{"instances",Json::array({instance})}};
    state.libraryMetadata=metadata.dump();
    const auto snapshot=SceneSnapshot::fromState(state);
    auto gallery=std::make_shared<asset_gallery::Defaults>();
    asset_gallery::Image skin;
    skin.id="round";
    skin.runtimeFile=liveFile;
    skin.sha256=std::string(64,'d');
    skin.nineSlice=currentSlice;
    skin.highlightId="round-highlight";
    gallery->images.push_back(std::move(skin));
    gallery->retainedSlotSkins.emplace(oldFile,asset_gallery::Defaults::RetainedSlotSkin{"round",exact.basic.image->nineSlice});
    auto verified=std::make_shared<UserEditVerifiedInstance>();
    verified->assetId="asset";
    verified->revision=40;
    verified->packageHash=std::string(64,'f');
    verified->developmentGalleryProfileRoot=root;
    verified->galleryDefaults=gallery;
    UserEditBinding binding;
    binding.instanceId="asset-instance";
    binding.controlId="slot-image";
    binding.field="image.path";
    binding.objectId=edited.id;
    binding.assetAuthoring=true;
    binding.declaration={{"field","image.path"},{"kind","imageFile"},{"componentTemplate",true}};
    UserEditBindingPlan plan;
    plan.sceneId=state.sceneId;
    plan.installedDevelopmentHeads.insert(binding.instanceId);
    plan.editModeOwners.emplace(edited.id,binding.instanceId);
    plan.verifiedInstances.emplace(binding.instanceId,verified);
    plan.controls.emplace(std::pair{binding.instanceId,binding.controlId},binding);
    const Json command={{"instanceId",binding.instanceId},{"controlId",binding.controlId}};

    const auto effective=objectEditorRefreshedImageDefault(plan,*snapshot,binding.instanceId,edited.id,*exact.basic.image);
    check(effective && effective->path==livePath && effective->nineSlice==currentSlice,
        "section reset resolves the current Slot image and its current slice");
    if (!effective) return;
    const auto section=evaluateObjectEditorResetBinding(plan,*snapshot,binding,profile_detail::utf8(effective->path),{},true);
    check(SUCCEEDED(section.code) && section.objects.size()==1 && section.objects.front().basic.image &&
        section.objects.front().basic.image->path==livePath,"section reset admits the verified current managed path");
    check(resource_layers::canResetImageOverride(*snapshot,plan,command),"an explicit image change is resettable");
    const auto reset=resource_layers::resetImageOverride(state,plan,command);
    const auto* restored=find(reset,edited.id);
    const auto resetMetadata=Json::parse(reset.libraryMetadata);
    const auto* layer=gallery_scene::selection(resetMetadata,edited.id);
    check(restored && restored->basic.image && restored->basic.image->path==livePath &&
        restored->basic.image->nineSlice==currentSlice && layer &&
        layer->at("base")==profile_detail::utf8(oldPath) && layer->at("applied")==profile_detail::utf8(livePath),
        "native restore uses current pixels and keeps the exact authored image underneath");
    check(!resource_layers::canResetImageOverride(*SceneSnapshot::fromState(reset),plan,command),
        "the established current default is not shown as a pending override");

    plan.installedDevelopmentHeads.clear();
    const auto historical=resource_layers::resetImageOverride(state,plan,command);
    check(find(historical,edited.id)->basic.image->path==oldPath,
        "a non-current package keeps its exact archived baseline");
}

void detailSceneAssetAndPresetRoundTrip() {
    const auto project=std::filesystem::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
    TemporaryProfile profile;
    LibraryManager library(profile.root);
    auto current=scene({});
    const auto import=[&](const std::filesystem::path& source) {
        std::ifstream file(profile_detail::ioPath(source/L"manifest.json"),std::ios::binary);
        const auto id=Json::parse(file).at("assetId").get<std::string>();
        const auto result=library.execute({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}},current,{});
        if (FAILED(result.code)) throw result.code;
        return id;
    };
    const auto assetSource=project/L"content/assets";
    const auto spongeSource=assetSource/L"sponge-hud/revisions/r1.dev.40";
    const auto sponge=import(spongeSource),block=import(assetSource/L"block-hud/revisions/r1.dev.40");
    const auto distinctSource=profile.root/L"matching-detail-source";
    std::filesystem::copy(profile_detail::ioPath(spongeSource),profile_detail::ioPath(distinctSource),
        std::filesystem::copy_options::recursive);
    auto manifest=[&] {
        std::ifstream file(profile_detail::ioPath(distinctSource/L"manifest.json"),std::ios::binary);
        return Json::parse(file);
    }();
    manifest["assetId"]=newStateIdentity();
    profile_detail::write(distinctSource/L"manifest.json",manifest.dump(2));
    const auto matchingAsset=import(distinctSource);
    const auto instances=[](const ProbeState& value) {return Json::parse(value.libraryMetadata).at("instances");};
    const auto apply=[&](Json command) {
        const auto action=command.at("action").get<std::string>();
        auto result=library.execute(command,current,{});
        if (FAILED(result.code)) throw std::runtime_error(action+": "+profile_detail::utf8(result.message));
        if (!result.scene) throw std::runtime_error(action+": missing accepted scene candidate");
        current=std::move(*result.scene);
    };
    const auto add=[&](const std::string& id) {
        apply({{"action","asset.add"},{"id",id}});
        return instances(current).back().at("id").get<std::string>();
    };
    const auto runtime=[&](const std::string& instanceId,ObjectId stable) {
        const auto all=instances(current);
        const auto instance=std::ranges::find_if(all,[&](const Json& entry){return entry.at("id")==instanceId;});
        if (instance==all.end()) throw std::runtime_error("find the preserved source instance");
        return stateUnsigned(instance->at("elements").at(std::to_string(stable)));
    };
    const auto opens=[&](const std::string& instance,ObjectId stable,std::wstring_view name) {
        const auto* object=find(current,runtime(instance,stable));
        return object && object->basic.clickAction && object->basic.clickAction->type==LaunchType::DetailScene &&
            object->basic.clickAction->path==name && object->basic.clickAction->shellId.empty();
    };
    const auto names=[&] {
        const auto snapshot=SceneSnapshot::fromState(current);
        return detail_scene::orderedNames(detail_scene::readRegistry(*snapshot),*snapshot);
    };

    const auto first=add(sponge);
    const auto initialShell=detail_scene::readRegistry(current);
    const auto inventory=add(block);
    std::vector<unsigned char> beforeDuplicate,afterDuplicate;
    if (FAILED(encodeProbeState(current,beforeDuplicate))) throw std::runtime_error("encode the composed scene");
    const auto duplicate=library.execute({{"action","asset.add"},{"id",sponge}},current,{});
    check(duplicate.code==S_OK && !duplicate.scene &&
        SUCCEEDED(encodeProbeState(current,afterDuplicate)) && beforeDuplicate==afterDuplicate,
        "adding the exact Sponge pin again preserves the composed scene byte for byte");

    const auto second=add(matchingAsset);
    const auto combinedInstances=instances(current);
    check(first!=second && inventory!=second && combinedInstances.size()==3 &&
        combinedInstances.back().at("assetId")==matchingAsset,
        "the same-name source is admitted as a distinct asset and instance");
    const auto combined=detail_scene::readRegistry(current);
    check(combined.root==initialShell.root && combined.backdrop==initialShell.backdrop &&
        names()==std::vector<std::wstring>{L"더보기",L"인벤토리",L"더보기 (2)"} &&
        opens(first,52,L"더보기") && opens(inventory,13,L"인벤토리") && opens(second,52,L"더보기 (2)"),
        "asset addition shares the detail backdrop and rewrites the duplicate source's names only");

    auto renamed=detail_scene::rename(current,runtime(first,3),L"즐겨찾기 장면");
    if (FAILED(renamed.code) || !renamed.candidate) throw std::runtime_error("rename the first detail scene");
    current=std::move(*renamed.candidate);
    auto empty=detail_scene::create(current,L"빈 장면");
    if (FAILED(empty.code) || !empty.candidate) throw std::runtime_error("add an empty detail scene to the preset fixture");
    current=std::move(*empty.candidate);
    const auto saved=library.execute({{"action","preset.save"},{"name","Detail scenes round trip"}},current,{});
    if (FAILED(saved.code)) throw std::runtime_error("preset.save: "+profile_detail::utf8(saved.message));
    const auto preset=library.model().at("presets").back().at("id");
    const auto previousSceneId=current.sceneId;
    apply({{"action","preset.apply"},{"id",preset}});
    check(current.sceneId!=previousSceneId &&
        names()==std::vector<std::wstring>{L"즐겨찾기 장면",L"인벤토리",L"더보기 (2)",L"빈 장면"} &&
        opens(first,52,L"즐겨찾기 장면") && opens(inventory,13,L"인벤토리") && opens(second,52,L"더보기 (2)"),
        "preset replacement restores renamed, duplicate and empty detail scenes in their saved order with exact openers");
    const auto restored=detail_scene::readRegistry(current);
    check(std::ranges::none_of(current.links,[&](const ObjectLink& link){return link.parent==restored.contents.back();}) &&
        std::ranges::any_of(current.links,[&](const ObjectLink& link){return link.parent==runtime(first,3) && link.child==runtime(first,152);}) &&
        std::ranges::any_of(current.links,[&](const ObjectLink& link){return link.parent==runtime(inventory,77) && link.child==runtime(inventory,52);}),
        "the empty scene stays empty and both imported detail-scene helpers retain their owning subtrees");

    const auto stateFile=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(stateFile,current)),"save the verified detail scene registry and scoped opens");
    const auto cold=loadProbeState(stateFile);
    if (FAILED(cold.code) || !cold.found) throw std::runtime_error("reopen the saved detail-scene fixture");
    current=cold.state;
    check(names().back()==L"빈 장면" && opens(first,52,L"즐겨찾기 장면"),
        "cold storage retains the ordered detail sections and exact named launch");

    auto deleted=detail_scene::erase(current,runtime(first,3));
    if (FAILED(deleted.code) || !deleted.candidate) throw std::runtime_error("delete the first asset's renamed detail scene");
    current=std::move(*deleted.candidate);
    check(!opens(first,52,L"즐겨찾기 장면") && opens(second,52,L"더보기 (2)"),
        "deleting one imported detail scene clears only its matching launch target");
    apply({{"action","asset.update"},{"id",sponge},{"instanceId",first},{"mode","layout"}});
    check(names()==std::vector<std::wstring>{L"인벤토리",L"더보기 (2)",L"빈 장면",L"더보기"} &&
        opens(first,52,L"더보기") && opens(second,52,L"더보기 (2)"),
        "reapplying the asset restores its original detail scene and leaves the other source's target intact");
}

void spongePrefabDefaults(bool slotHighlightRastersOnly=false) {
    const auto project=std::filesystem::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
    const auto source=project/L"content/assets/sponge-hud/revisions/r1.dev.40";
    TemporaryProfile profile;
    LibraryManager library(profile.root);
    const auto imported=library.execute({{"action","asset.importSource"},
        {"path",profile_detail::utf8(source.wstring())}},scene({}),{});
    if (FAILED(imported.code)) throw imported.code;
    std::ifstream file(source/L"scripts/edit-mode.ascrt",std::ios::binary);
    const auto declaration=Json::parse(file).at("editMode");
    auto recipes=declaration;
    recipes.erase("prefabControls");
    recipes.erase("publicObjects");
    recipes.erase("retainedDefinitions");
    recipes.erase("previousPrefabIds");
    InstancePolicy policy;
    policy.declaration=parseDeclaration(recipes);
    policy.slotItemPrefabId=policy.declaration.slotItemPrefabId;
    for (const auto& prefab:policy.declaration.prefabs) if (prefab.image)
        policy.managedImagePaths.emplace(prefab.image->path,(source/prefab.image->path).wstring());
    const auto recipe=[&](std::string_view id) -> const PrefabDefinition& {
        const auto found=std::ranges::find(policy.declaration.prefabs,id,&PrefabDefinition::id);
        if (found==policy.declaration.prefabs.end()) throw std::runtime_error("Sponge prefab recipe is missing");
        return *found;
    };
    const auto create=[&](const PrefabDefinition& prefab) {
        return instantiatePrefab(prefab,0,*policy.managedImagePath(prefab),false);
    };
    const auto& slot=recipe("bubble-slot");
    const auto item=prepareDefaultSlotItem(policy,slot,false);
    if (!item) throw std::runtime_error("Sponge Slot cannot resolve its launch object recipe");
    const auto launch=create(recipe("general-object"));
    check(item->prefabId=="general-object" && item->object.custom.item && item->object.basic.image &&
        sameConversionImage(item->object,launch) && savedObjectSize(item->object)==savedObjectSize(launch),
        "a new Sponge Slot launch object uses the canonical Sponge launch prefab");
    auto slotObject=create(slot);
    slotObject.basic.hoverSend.reset();
    const auto before=scene({object(1,0,false)});
    const SceneScope scope{before.sceneId,{{1,"asset-instance"}},{},{1}};
    const Placement placement{"asset-instance",{}, {30,40}};
    const std::array nodes{PreparedNode{slotObject,origin(slot.id)}};
    const auto standalone=insertObjects(before,scope,nodes,placement);
    const auto* newSlot=standalone.candidate?find(*standalone.candidate,100):nullptr;
    check(newSlot && newSlot->custom.slot && standalone.candidate->links.empty(),"Sponge standalone Slot starts empty");

    auto root=object(1,0);
    root.basic.rectangle.reset();
    root.custom.objectGroup.emplace();
    auto groupState=scene({root});
    SceneEdits edits;
    edits.objects.emplace(1,origin("object-group"));
    writeSceneEdits(groupState,edits);
    auto emptyGroup=groupState;
    initializePublicObjectGroup(emptyGroup,1,slot.id,slotObject);
    const auto& blankGrid=*find(emptyGroup,1)->custom.objectGroup;
    check(blankGrid.cells.size()==2 && std::ranges::all_of(blankGrid.cells,[&](const auto& cell) {
        return !blankGrid.publicPrefab->appliedDefaults.at(cell.first).itemId;
    }),"new Sponge group Slot defaults and visible cells start empty");
    const auto originalImage=create(recipe("image-object"));
    initializePublicObjectGroup(groupState,1,"image-object",originalImage);
    // This synthetic group has no scene hover receiver. The earlier fixture covers that binding.
    auto conversionRecipe=slot;
    conversionRecipe.slotAppearance.reset();
    auto slotConversion=preparePrefabConversionContent(policy,conversionRecipe,false);
    slotConversion.root=slotObject;
    const auto conversion=convertGroupTarget(groupState,1,slot.id,std::move(slotConversion));
    check(conversion.candidate.has_value(),"Sponge public group type change applies in one candidate");
    if (!conversion.candidate) return;
    groupState=*conversion.candidate;
    const auto& grid=*find(groupState,1)->custom.objectGroup;
    std::set<ObjectId> itemIds;
    for (const auto& [cell,slotId]:grid.cells) {
        const auto child=grid.publicPrefab->appliedDefaults.at(cell).itemId;
        const auto* slotCell=find(groupState,slotId);
        const auto* itemCell=find(groupState,child);
        check(slotCell && sameConversionImage(*slotCell,slotObject) && itemCell && itemCell->custom.item &&
            itemCell->custom.item->name.empty() && sameConversionImage(*itemCell,originalImage) &&
            savedObjectSize(*itemCell)==savedObjectSize(originalImage) &&
            std::ranges::find(groupState.links,ObjectLink{slotId,child})!=groupState.links.end(),
            "Sponge Slot group keeps recipe shells and transfers each source image into its linked Item");
        itemIds.insert(child);
    }
    check(itemIds.size()==grid.cells.size() && SUCCEEDED(prepareSceneCandidate(groupState)),
        "Sponge grouped Item IDs are independent and the replacement candidate validates");

    const auto image=create(recipe("image-object"));
    const auto& launchShadow=launch.basic.image->shadow;
    const auto& imageShadow=image.basic.image->shadow;
    check(savedObjectSize(launch)==std::pair{130.0,97.0} && launch.custom.item && !launch.basic.clickAction &&
        launchShadow.enabled && launchShadow==imageShadow && launch.basic.image->path==item->object.basic.image->path,
        "Sponge launch prefab keeps its dimensions and uses the shared image shadow defaults");
    check(savedObjectSize(image)==std::pair{130.0,97.0} && !image.custom.item &&
        image.basic.image->path==launch.basic.image->path && imageShadow.enabled &&
        imageShadow.type==ImageShadowType::Original && imageShadow.blur==10 && imageShadow.angle==45 && imageShadow.distance==7,
        "Sponge image prefab uses the burger image, its dimensions, and the shared shadow defaults");

    const auto asset=library.model().at("assets").at(0).at("id");
    const auto placed=library.execute({{"action","asset.add"},{"id",asset}},scene({}),{});
    if (FAILED(placed.code)) throw placed.code;
    if (!placed.scene) throw std::runtime_error("place the verified Sponge asset");
    const auto placedBindings=library.compileUserEditBindings(*placed.scene);
    if (placedBindings->editModePolicies.size()!=1) throw std::runtime_error("bind the exact placed Sponge asset");
    const auto accepted=SceneSnapshot::fromState(*placed.scene);
    const auto& [instanceId,verifiedPolicy]=*placedBindings->editModePolicies.begin();
    const auto* instance=accepted->instanceDefinition(instanceId);
    if (!instance) throw std::runtime_error("locate the accepted Sponge instance");
    const auto& verified=*placedBindings->verifiedInstances.at(instanceId);
    if (!verified.galleryDefaults || !verified.slotHighlightImages)
        throw std::runtime_error("prepare verified Sponge highlights");
    const auto& gallery=*verified.galleryDefaults;
    const auto& highlights=*verified.slotHighlightImages;
    check(!gallery.retainedSlotSkins.empty(),"the Sponge package contains exact retained slot bodies");
    for (const auto& [retainedFile,retained]:gallery.retainedSlotSkins) {
        const auto* current=gallery.byId(retained.imageId);
        if (!current || current->highlightId.empty()) throw std::runtime_error("locate the declared highlight pair");
        const auto verifyPair=[&](const std::string& file,const std::string& resource) {
            const auto paired=highlights.find(profile_detail::path(file).wstring());
            const auto body=readImageAsset(gallery.packageRoot/profile_detail::path(resource),{});
            check(paired!=highlights.end() && paired->second->width==body->width &&
                paired->second->height==body->height && !paired->second->pixels.empty(),
                "the verified highlight raster matches the exact current or retained slot body dimensions");
        };
        verifyPair(current->runtimeFile,current->resourcePath);
        verifyPair(retainedFile,"resources/"+retainedFile);
    }
    if (slotHighlightRastersOnly) return;
    const auto slotId=stateUnsigned(instance->at("elements").at("47"));
    const auto* authoredSlot=accepted->object(slotId);
    if (!authoredSlot || !authoredSlot->basic.hoverFeedback) throw std::runtime_error("locate the fixed Sponge Slot");
    auto changedSlot=*authoredSlot;
    changedSlot.basic.hoverFeedback->scale=1.75;
    const auto changed=accepted->patch({changedSlot},std::nullopt,accepted->generation());
    const auto slotDefaults=objectEditorPrefabResetDefaults(*placedBindings,*changed,slotId,false);
    check(slotDefaults && slotDefaults->fields.at("hoverFeedback.scale")==1.25 &&
        changed->object(slotId)->basic.hoverFeedback->scale==1.75,
        "section reset resolves the fixed Slot's authored property independently of the accepted override");

    const auto provenance=[&](std::string prefab) {
        return ObjectOrigin{instanceId,{verifiedPolicy->assetId,verifiedPolicy->revision,std::move(prefab)}};
    };
    const auto sceneScope=[](const UserEditBindingPlan& bindings) {
        return SceneScope{bindings.sceneId,bindings.editModeOwners,bindings.editWorkspaceMembers,bindings.editWorkspaceMembers};
    };
    const auto launchPrefab=preparePrefabConversionContent(*verifiedPolicy,recipe("general-object"),false);
    const std::array addedNodes{PreparedNode{launchPrefab.root,provenance("general-object")}};
    const auto added=insertObjects(*placed.scene,sceneScope(*placedBindings),addedNodes,{instanceId,{}, {30,40}});
    if (FAILED(added.code)) throw added.code;
    if (!added.candidate || !added.selected) throw std::runtime_error("insert the verified launch prefab");
    const auto addedBindings=library.compileUserEditBindings(*added.candidate);
    const auto addedSnapshot=SceneSnapshot::fromState(*added.candidate);
    const auto addedDefaults=objectEditorPrefabResetDefaults(*addedBindings,*addedSnapshot,*added.selected,false);
    check(addedDefaults && addedDefaults->size==savedObjectSize(launch) && addedDefaults->shadow==launchShadow,
        "section reset resolves the exact authored launch prefab default for a newly added object");

    const auto destination=preparePrefabConversionContent(*verifiedPolicy,recipe("image-object"),false);
    const auto converted=convertScenePrefab(*added.candidate,sceneScope(*addedBindings),*added.selected,
        provenance("image-object"),destination);
    if (FAILED(converted.code)) throw converted.code;
    if (!converted.candidate) throw std::runtime_error("convert the launch prefab to the verified image prefab");
    const auto path=profile.root/L"section-defaults.bin";
    if (const auto code=saveProbeState(path,*converted.candidate);FAILED(code)) throw code;
    const auto reopened=loadProbeState(path);
    if (FAILED(reopened.code)) throw reopened.code;
    if (!reopened.found) throw std::runtime_error("reopen the converted prefab fixture");
    const auto reopenedBindings=library.compileUserEditBindings(reopened.state);
    const auto reopenedSnapshot=SceneSnapshot::fromState(reopened.state);
    const auto convertedDefaults=objectEditorPrefabResetDefaults(*reopenedBindings,*reopenedSnapshot,*added.selected,false);
    const auto* reopenedObject=reopenedSnapshot->object(*added.selected);
    check(convertedDefaults && convertedDefaults->size==savedObjectSize(image) && convertedDefaults->shadow==imageShadow &&
        reopenedObject && reopenedObject->basic.image && reopenedObject->basic.image->path==launchPrefab.root.basic.image->path,
        "section reset resolves the converted object's destination defaults after cold reopen while retaining its current image");

    const auto settleSpongeFixture=[](probe_test::NativeProbeHost& probe,std::string_view variant) {
        const auto accepted=probe.acceptedScene();
        probe.flushInteractive();
        if (!probe.waitScene([&](const ProbeState& saved) {
            return saved.sceneId==accepted.sceneId && saved.generation==accepted.generation &&
                probe.interactiveStatus().at("durableGeneration")==accepted.generation;
        },45000)) {
            throw std::runtime_error("the isolated Sponge "+std::string(variant)+
                " edits did not finish saving: "+probe.interactiveStatus().dump());
        }
        if (!probe.close())
            throw std::runtime_error("close the isolated Sponge "+std::string(variant)+" after the durable edit");
    };
    const auto stateFile=profile.root/L"scene.bin";
    if (const auto code=saveProbeState(stateFile,*placed.scene);FAILED(code)) throw code;
    std::atomic_bool failEditorWrite=false;
    probe_test::NativeProbeHost host;
    host.start(stateFile,SW_HIDE,true,{},[&](const ProbeState&) {
        return failEditorWrite.exchange(false)?E_FAIL:S_OK;
    },false);
    host.checkRetainedSlotEditContinuity(stateUnsigned(instance->at("elements").at("44")),
        stateUnsigned(instance->at("elements").at("46")));
    host.checkSubsceneSlotInputContinuity(false);
    host.checkExternalOccupiedSlotFit();
    host.checkRenamedDetailContextMenu(stateUnsigned(instance->at("elements").at("52")),
        stateUnsigned(instance->at("elements").at("3")));
    host.checkObjectEditorBindingFailureFallback();
    host.checkObjectEditorClosePersistence(stateUnsigned(instance->at("elements").at("44")),
        stateUnsigned(instance->at("elements").at("46")),[&] {failEditorWrite=true;});
    settleSpongeFixture(host,"installed scene");

    const auto authored=library.execute({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}},*placed.scene,{});
    if (FAILED(authored.code)) throw authored.code;
    if (!authored.scene) throw std::runtime_error("open the isolated Sponge authoring workspace");
    const auto authoredBindings=library.compileUserEditBindings(*authored.scene);
    if (!authoredBindings || authoredBindings->editorAuthoringInstance.empty())
        throw std::runtime_error("compile the exact Sponge authoring bindings before the native input check");
    if (const auto code=saveProbeState(stateFile,*authored.scene);FAILED(code)) throw code;
    probe_test::NativeProbeHost authoringHost;
    authoringHost.start(stateFile,SW_HIDE,true,{}, {},false);
    authoringHost.seedInteractiveBindings(authoredBindings);
    const auto authoredInstances=Json::parse(authored.scene->libraryMetadata).at("instances");
    const auto& authoredElements=authoredInstances.at(0).at("elements");
    authoringHost.checkRetainedSlotEditContinuity(stateUnsigned(authoredElements.at("44")),stateUnsigned(authoredElements.at("46")));
    authoringHost.checkSubsceneSlotInputContinuity(true);
    authoringHost.checkExternalOccupiedSlotFit();
    settleSpongeFixture(authoringHost,"authoring workspace");
}

void publicObjectGroupSessionGrid() {
    const auto initialize=[](bool slots) {
        auto root=object(1,0);
        root.basic.rectangle.reset();
        root.custom.objectGroup.emplace();
        auto state=scene({root});
        SceneEdits edits;
        edits.objects.emplace(1,origin("object-group"));
        writeSceneEdits(state,edits);
        auto member=object(0,0);
        if (slots) member.custom.slot.emplace();
        else {
            member.basic.rectangle.reset();
            member.basic.image=SavedImage{L"",60,60};
        }
        auto item=object(0,0);
        item.custom.item.emplace();
        initializePublicObjectGroup(state,1,slots?"slot":"image-object",member,{}, {},
            slots?std::optional(PreparedSlotItem{"slot-item",item}):std::nullopt);
        resizePublicObjectGroup(state,1,3,2,0,0);
        if (const auto code=prepareSceneCandidate(state);FAILED(code)) throw code;
        return state;
    };
    const auto grid=[](const ProbeState& state) -> const ObjectGroupComponent& { return *find(state,1)->custom.objectGroup; };
    const auto ids=[&](const ProbeState& state) {
        const auto& shape=grid(state);
        std::vector<ObjectId> ordered;
        for (unsigned y=0;y<shape.countY;++y) for (unsigned x=0;x<shape.countX;++x)
            ordered.push_back(shape.cells.at({x,y}));
        return ordered;
    };
    const auto apply=[&](ProbeState& state,PublicObjectGroupSession& session,unsigned x,unsigned y) {
        auto candidate=state;
        auto staged=session;
        const auto change=resizePublicObjectGroup(candidate,1,x,y,0,0,&staged);
        reconcilePublicObjectGroupStructure(state,candidate,1,change);
        if (const auto code=prepareSceneCandidate(candidate);FAILED(code)) throw code;
        state=std::move(candidate);
        session=std::move(staged);
    };

    for (const bool slots:{false,true}) {
        const auto before=initialize(slots);
        const auto original=ids(before);
        const std::vector<ObjectId> vertical{original[0],original[3],original[1],original[2],original[4],original[5]};
        for (const bool expandedFirst:{false,true}) {
            auto horizontal=before;
            auto upright=before;
            PublicObjectGroupSession acrossSession,downSession;
            if (expandedFirst) {
                apply(horizontal,acrossSession,6,2);
                apply(upright,downSession,3,6);
            } else {
                apply(horizontal,acrossSession,3,1);
                apply(upright,downSession,1,2);
            }
            apply(horizontal,acrossSession,6,1);
            apply(upright,downSession,1,6);
            check(ids(horizontal)==original && ids(upright)==vertical,
                "grid reshaping keeps coordinate survivors and packs displaced cells row-major in either axis order");
        }
    }

    auto customized=initialize(false);
    const auto baseIds=ids(customized);
    PublicObjectGroupSession customizedSession;
    apply(customized,customizedSession,6,2);
    const auto edited=grid(customized).cells.at({3,0});
    const auto connected=grid(customized).cells.at({4,0});
    std::ranges::find(customized.objects,edited,&SavedObject::id)->name=L"edited";
    auto linked=object(reserveObjectId(customized.nextObjectId),0);
    linked.basic.clickAction=makeObjectAction({connected,ObjectActionMode::Enable});
    customized.objects.push_back(std::move(linked));
    apply(customized,customizedSession,6,1);
    check(grid(customized).cells.at({3,0})==edited && grid(customized).cells.at({4,0})==connected &&
        grid(customized).cells.at({5,0})==baseIds[3] && customizedSession.groups.at(1)->parked.size()==2,
        "generated cells with user values or incoming links retain their coordinates ahead of displaced cells");

    auto state=initialize(true);
    const auto original=ids(state);
    const auto parkedSlot=grid(state).cells.at({0,1});
    const auto parkedItem=grid(state).publicPrefab->appliedDefaults.at({0,1}).itemId;
    auto& item=*std::ranges::find(state.objects,parkedItem,&SavedObject::id);
    item.custom.item->name=L"saved per-cell Item";
    const std::wstring itemImage=L"C:\\유니코드\\선택.whasset";
    const std::wstring itemUnderlay=L"C:\\유니코드\\기본.whasset";
    item.basic.image=SavedImage{itemImage,48,48};
    state.imageVisuals.emplace(imageVisualIdentity(itemImage),ImageVisualTransform{1,2,1.125});
    const auto itemLayer=Json{{"image",{{"assetId","asset"},{"key","placeholder"},
        {"base",profile_detail::utf8(itemUnderlay)},{"applied",profile_detail::utf8(itemImage)},{"missing",false}}}};
    auto metadata=gallery_scene::metadata(state);
    gallery_scene::assignObjectLayer(metadata,item,itemLayer);
    const auto assetHash=std::string(64,'a');
    const Json stableImage={{"layer","default-draft"},{"state","selected"},
        {"sourceImage",{{"managedFile","user-image.whasset"},{"assetResourceSource","asset/default/images/custom.png"}}}};
    metadata.at("instances").push_back({{"id","asset-instance"},{"assetId","asset"},{"devRevision",40},{"hash",assetHash},
        {"elements",{{"74",parkedSlot},{"75",parkedItem}}}});
    const Json stableOwner={{"assetId","asset"},{"devRevision",40},{"hash",assetHash},{"objects",{{"75",{{"image",stableImage}}}}}};
    metadata[resource_layers::selectionKey]={{"version",1},{"instances",{{"asset-instance",stableOwner}}}};
    state.libraryMetadata=metadata.dump();
    const auto descendant=reserveObjectId(state.nextObjectId);
    state.objects.push_back(object(descendant,10));
    state.links.push_back({parkedItem,descendant});
    auto origins=readSceneEdits(state.libraryMetadata);
    origins.objects.emplace(descendant,origin("descendant"));
    writeSceneEdits(state,origins);
    if (const auto code=prepareSceneCandidate(state);FAILED(code)) throw code;
    const auto unshrunk=state;
    PublicObjectGroupSession session;
    apply(state,session,3,1);
    check(!find(state,parkedSlot) && !find(state,parkedItem) && !find(state,descendant) &&
        session.groups.at(1)->parked.front()->id==parkedSlot,
        "overflow is held in the edit session and excluded from the saved scene");
    std::vector<std::wstring> held;
    session.appendResourcePaths(held);
    check(std::ranges::find(held,itemImage)!=held.end() && std::ranges::find(held,itemUnderlay)!=held.end() &&
        !gallery_scene::selection(gallery_scene::metadata(state),parkedItem),
        "parked gallery selections leave scene metadata while pinning both Unicode image paths");
    auto cutPlacement=state;
    cutPlacement.objects.push_back(object(50,0));
    cutPlacement.objects.push_back(object(51,0));
    cutPlacement.links.push_back({50,51});
    const scene_detail::SceneIndex cutSource(cutPlacement);
    auto destinationGraph=cutSource.graph;
    check(destinationGraph.connect(51,1),"build a cross-detail target for the parked subtree");
    cutPlacement.links.assign(destinationGraph.links().begin(),destinationGraph.links().end());
    const detail_scene::Registry details{50,52,{51}};
    const auto movedSession=rebindCutParkedGroupTooltips(session,cutPlacement,cutSource.graph,destinationGraph,details,
        std::set<ObjectId>{1},"asset-instance",[&](ProbeState& scratch,const ObjectGraph& before,const ObjectGraph& after,
            const std::set<ObjectId>& parked) {
            check(parked.contains(parkedItem) && before.parent(descendant)==parkedItem &&
                detail_scene::contentAncestor(details,before,parkedItem)==std::nullopt &&
                detail_scene::contentAncestor(details,after,parkedItem)==51,
                "CUT feeds the normal Item binding resolver both dormant graph contexts");
            std::ranges::find(scratch.objects,parkedItem,&SavedObject::id)->custom.item->tooltip=ItemTooltipOptions{true};
        });
    const auto parkedTooltip=[&](const PublicObjectGroupSession& preserved) {
        const auto& cell=preserved.groups.at(1)->parked.front();
        return std::ranges::find_if(cell->members,[&](const auto& member){return member.object.id==parkedItem;})->object.custom.item->tooltip;
    };
    check(movedSession && parkedTooltip(*movedSession) && !parkedTooltip(session),
        "CUT stages authored tooltip changes with the preserved group ID and leaves the accepted reservation untouched");
    std::vector<SceneObject> live;
    for (const auto& object:state.objects) live.push_back(restoreObject(object));
    ObjectGroupCountPreview preview;
    preview.groupId=1;
    preview.prepare(state,session,live,6,1);
    check(preview.graph.parent(parkedItem)==parkedSlot && preview.graph.parent(descendant)==parkedItem &&
        session.groups.at(1)->parked.front()->id==parkedSlot && !find(state,parkedSlot),
        "count preview projects held children without consuming or changing the live scene");

    SceneEditSystem history;
    history.acceptDurableScene(unshrunk,{});
    ++state.generation;
    history.acceptNative(SceneSnapshot::fromState(state),{},100,true,{}, {},
        std::make_shared<const PublicObjectGroupSession>(session));
    history.admitInteractiveSave(history.acceptedSnapshot(),1);
    check(history.completeInteractiveSave(1,E_FAIL,false,101) && history.undoCount()==1 &&
        history.objectGroupSession().groups.at(1)->parked.front()->id==parkedSlot,
        "save failure leaves the accepted grid and its matching session reservation");
    history.complete(false);
    check(history.objectGroupSession().groups.empty(),"Undo restores the previous grid reservation state");
    history.complete(true);
    check(history.objectGroupSession().groups.at(1)->parked.front()->id==parkedSlot,
        "Redo restores the matching held cells");
    history.endObjectGroupSession();
    history.complete(false);
    history.complete(true);
    check(history.objectGroupSession().groups.empty(),"history traversal after edit-mode exit does not reactivate held cells");

    apply(state,session,6,1);
    const auto prepared=scene_detail::SceneIndex(state);
    const auto restoredMetadata=gallery_scene::metadata(state);
    check(ids(state)==original && find(state,parkedItem) && find(state,parkedItem)->custom.item->name==L"saved per-cell Item" &&
        prepared.graph.parent(parkedItem)==parkedSlot && prepared.graph.parent(descendant)==parkedItem &&
        prepared.graph.links()==preview.graph.links(),
        "confirmed grid uses the same placement as preview and preserves per-cell data and descendants");
    const auto* restoredLayer=gallery_scene::selection(restoredMetadata,parkedItem);
    const auto& instances=restoredMetadata.at("instances");
    check(restoredLayer && *restoredLayer==itemLayer.at("image") &&
        state.imageVisuals.at(imageVisualIdentity(itemImage))==ImageVisualTransform{1,2,1.125},
        "retained cells restore the exact gallery selection and shared image adjustment");
    check(instances.size()==1 && instances.front().at("elements").at("75")==parkedItem &&
        instances.front().at("tombstones").empty() && restoredMetadata.at(resource_layers::selectionKey).at("version")==1 &&
        restoredMetadata.at(resource_layers::selectionKey).at("instances").at("asset-instance").at("objects").at("75").at("image")==stableImage,
        "parking the last published members preserves instance provenance and restores the exact stable image layer");

    state=initialize(false);
    session={};
    const auto previous=ids(state);
    auto overridden=std::ranges::find(state.objects,previous.back(),&SavedObject::id);
    overridden->basic.image->path=L"C:\\fixture\\group-override.whasset";
    apply(state,session,3,1);
    auto slot=object(0,0);
    slot.custom.slot.emplace();
    auto fallback=object(0,0);
    fallback.custom.item.emplace();
    auto converted=convertScenePrefab(state,conversionScope(state),1,origin("slot"),
        {slot,PreparedSlotItem{"slot-item",fallback}},{},{},true,SceneCandidateEncoding::Verify,&session);
    check(SUCCEEDED(converted.code) && converted.candidate.has_value(),"type change stages the suspended cells with the active grid");
    if (!converted.candidate) return;
    state=std::move(*converted.candidate);
    apply(state,session,6,1);
    const auto attached=grid(state).publicPrefab->appliedDefaults.at({5,0}).itemId;
    const auto topology=scene_detail::SceneIndex(state);
    const auto children=topology.graph.children(previous.back());
    const auto* restored=children.empty()?nullptr:find(state,*children.begin());
    check(ids(state)==previous && find(state,previous.back())->custom.slot &&
        restored && restored->basic.image && restored->basic.image->path.empty() &&
        (!attached || attached==restored->id),
        "restored cells use the converted target's image in the resulting Item");

    state=initialize(false);
    session={};
    const auto parkedId=ids(state).back(),targetId=grid(state).templateId;
    auto& parkedObject=*std::ranges::find(state.objects,parkedId,&SavedObject::id);
    parkedObject.name=L"parked local name";
    apply(state,session,3,1);
    const auto initialTargetName=find(state,targetId)->name;
    auto accepted=SceneSnapshot::fromState(state);
    SceneEditSystem changes;
    changes.acceptNative(accepted,{},0,false,{}, {},std::make_shared<const PublicObjectGroupSession>(session));
    const auto changeTarget=[&](std::wstring name,std::uint64_t time) {
        auto before=SceneSnapshot::fromState(state);
        std::ranges::find(state.objects,targetId,&SavedObject::id)->name=std::move(name);
        resetPublicObjectGroup(state,1);
        ++state.generation;
        auto next=SceneSnapshot::fromState(state);
        check(publicGroupDefaultSourceChanged(*before,*next,1,{targetId}),"detect a structural source edit with parked cells");
        auto staged=changes.objectGroupSession();
        auto parkedState=staged.markParkedDefaults(1)?
            std::make_shared<const PublicObjectGroupSession>(std::move(staged)):SceneEditSystem::GroupSession{};
        changes.acceptInteractive(std::move(next),"target",time,true,std::move(parkedState));
    };
    changeTarget(L"changed while parked",1);
    changeTarget(initialTargetName,2);
    check(changes.undoCount()==1 && changes.objectGroupSession().groups.at(1)->pendingDefaults.contains(parkedId),
        "coalesced target edits still record the parked reset when defaults return to the prior value");
    changes.complete(false);
    auto undoState=state;
    auto undoSession=changes.objectGroupSession();
    apply(undoState,undoSession,6,1);
    check(find(undoState,parkedId)->name==L"parked local name","one Undo restores the parked local setting");
    changes.complete(true);
    auto redoSession=changes.objectGroupSession();
    apply(state,redoSession,6,1);
    check(find(state,parkedId)->name==initialTargetName,"one Redo reapplies the target to the parked cell on restore");
}

void publicObjectGroupGrid() {
    auto root=object(1,0);
    root.basic.rectangle.reset();
    root.custom.objectGroup.emplace();
    auto state=scene({root});
    SceneEdits edits;
    edits.objects.emplace(1,origin("object-group"));
    writeSceneEdits(state,edits);
    const auto objectAt=[&](ObjectId id)->SavedObject& { return *std::ranges::find(state.objects,id,&SavedObject::id); };
    const auto group=[&]()->ObjectGroupComponent& { return *objectAt(1).custom.objectGroup; };
    const auto cell=[&](unsigned x,unsigned y) { return group().cells.at({x,y}); };
    const auto addImage=[](SavedObject value) {
        value.basic.rectangle.reset();
        value.basic.image=SavedImage{L"",60,60};
        return value;
    };
    auto initial=addImage(object(0,0));
    initial.transform.sizeExplicit=true;
    initial.transform.width=initial.transform.height=60;
    const auto added=initializePublicObjectGroup(state,1,"image-object",initial);
    const auto first=cell(0,0),second=cell(1,0),templateId=group().templateId;
    check(added.createdObjects.size()==3 && group().countX==2 && group().countY==1 &&
        templateId!=first && templateId!=second && first!=second && !objectAt(templateId).transform.active &&
        objectAt(first).transform.active && objectAt(first).transform.leftClickAllowed &&
        !objectAt(first).transform.dragAllowed && !objectAt(first).transform.rightClickAllowed &&
        group().hoverLayout==SlotHoverLayoutSettings{2,0.0} && group().publicPrefab->hoverEnabled,
        "public group creates a hidden default and two separate left-click cells");
    check(SUCCEEDED(prepareSceneCandidate(state)),"public group passes scene candidate validation and encoding");

    const auto accepted=SceneSnapshot::fromState(state);
    const edit_mode::scene_detail::SceneIndex spacingIndex(state);
    const auto spacingPatch=planPublicObjectGroupSpacingPatch(*accepted,spacingIndex.graph,1,-75.25,8);
    check(spacingPatch && spacingPatch->objects.size()==2,"spacing edits only the group and the displaced cell");
    if (spacingPatch) {
        auto full=state;
        resizePublicObjectGroup(full,1,2,1,-75.25,8);
        auto sparse=accepted->patch(spacingPatch->objects,std::nullopt,state.generation)->materialize();
        std::vector<unsigned char> fullBytes,sparseBytes;
        check(SUCCEEDED(prepareSceneCandidate(full)) && SUCCEEDED(encodeProbeState(full,fullBytes)) &&
            SUCCEEDED(encodeProbeState(sparse,sparseBytes)) && fullBytes==sparseBytes,
            "signed spacing preserves exact scene data across the structural and interactive paths");
    }

    objectAt(templateId).name=L"shared name";
    objectAt(templateId).basic.image->flipX=true;
    objectAt(first).name=L"local name";
    const auto beforeExpansion=state;
    const auto expanded=resizePublicObjectGroup(state,1,2,2,12,8);
    check(expanded.createdObjects.size()==2 && cell(0,0)==first && cell(1,0)==second &&
        objectAt(cell(1,1)).name==L"shared name" && objectAt(cell(1,1)).basic.image->flipX,
        "expansion keeps existing IDs and applies current defaults to new cells");
    SceneEditTransaction history;
    history.before=beforeExpansion;
    auto confirmed=state;
    ++confirmed.generation;
    ProbeState undone,redone;
    check(SUCCEEDED(history.prepare(std::move(confirmed))) &&
        SUCCEEDED(history.reverse(history.candidate,undone)) &&
        find(undone,1) && find(undone,1)->custom.objectGroup==find(beforeExpansion,1)->custom.objectGroup &&
        undone.links==beforeExpansion.links &&
        SUCCEEDED(history.reapply(undone,redone)) &&
        find(redone,1) && find(redone,1)->custom.objectGroup==find(state,1)->custom.objectGroup &&
        redone.links==history.candidate.links &&
        readSceneEdits(redone.libraryMetadata).objects==readSceneEdits(state.libraryMetadata).objects,
        "one Undo and Redo restore the public grid, links, reset baselines and member origins");
    const auto oldLast=cell(1,1);
    objectAt(first).basic.image->flipY=true;
    const auto beforeDefaults=state;
    resetPublicObjectGroup(state,1);
    check(objectAt(first).name==L"shared name" && objectAt(first).basic.image->flipX &&
        !objectAt(first).basic.image->flipY,"group defaults replace unprotected image appearance and object names");
    SceneEditTransaction defaultsHistory;
    defaultsHistory.before=beforeDefaults;
    auto acceptedDefaults=state;
    ++acceptedDefaults.generation;
    ProbeState revertedDefaults;
    check(SUCCEEDED(defaultsHistory.prepare(std::move(acceptedDefaults))) &&
        SUCCEEDED(defaultsHistory.reverse(defaultsHistory.candidate,revertedDefaults)) &&
        find(revertedDefaults,first) && find(revertedDefaults,first)->name==L"local name",
        "one Undo restores an overwritten cell override");
    const auto shrunk=resizePublicObjectGroup(state,1,1,1,12,8);
    check(shrunk.removedObjects.size()==3 && shrunk.removedObjects.contains(oldLast) &&
        !find(state,oldLast) && cell(0,0)==first,"shrink discards only trimmed cells");
    resizePublicObjectGroup(state,1,2,2,12,8);
    check(cell(1,1)>oldLast,"expansion never recycles a trimmed cell ID");

    auto general=addImage(object(0,0));
    general.custom.item.emplace();
    general.basic.clickAction=LaunchAction{L"https://default.example",false,LaunchType::Text};
    objectAt(first).basic.image->flipY=true;
    auto changedToGeneral=convertGroupTarget(state,1,"general-object",{general});
    check(changedToGeneral.candidate.has_value(),"image group converts to a launch group");
    if (!changedToGeneral.candidate) return;
    state=std::move(*changedToGeneral.candidate);
    const auto generalTemplate=group().templateId,generalCell=cell(0,0);
    check(generalTemplate==templateId && generalCell==first && objectAt(generalTemplate).custom.item &&
        !objectAt(generalCell).basic.image->flipY && !objectAt(cell(1,1)).basic.image->flipY,
        "target conversion keeps member IDs and applies the shared image appearance");
    objectAt(generalTemplate).basic.image->flipY=true;
    resetPublicObjectGroup(state,1);
    check(objectAt(generalCell).basic.image->flipY && objectAt(cell(1,1)).basic.image->flipY,
        "cells with inherited image values receive the new target defaults");
    objectAt(generalTemplate).basic.clickAction=LaunchAction{L"C:\\fixture\\default.exe",true,LaunchType::File};
    objectAt(generalCell).basic.clickAction=LaunchAction{L"https://local.example",false,LaunchType::Text};
    resetPublicObjectGroup(state,1);
    check(objectAt(generalCell).basic.clickAction==LaunchAction{L"C:\\fixture\\default.exe",true,LaunchType::File},
        "group defaults replace the individual launch target and confirmation setting");

    objectAt(generalCell).basic.clickAction=LaunchAction{L"https://local.example",true,LaunchType::Text};
    auto slot=addImage(object(0,0));
    slot.custom.slot.emplace();
    auto emptyItem=object(0,0);
    emptyItem.basic.rectangle.reset();
    emptyItem.custom.item.emplace();
    const auto switched=convertGroupTarget(state,1,"bubble-slot",{slot,PreparedSlotItem{"slot-item",emptyItem}});
    check(switched.candidate.has_value(),"launch group converts to a Slot group");
    if (!switched.candidate) return;
    const auto& converted=*switched.candidate;
    const auto& convertedGroup=*find(converted,1)->custom.objectGroup;
    const auto* localLaunch=find(converted,convertedGroup.publicPrefab->appliedDefaults.at({0,0}).itemId);
    const auto* inheritedLaunch=find(converted,convertedGroup.publicPrefab->appliedDefaults.at({1,1}).itemId);
    check(convertedGroup.cells.at({0,0})==generalCell && convertedGroup.templateId==generalTemplate &&
        convertedGroup.countX==2 && convertedGroup.countY==2 && convertedGroup.spaceX==12 &&
        convertedGroup.spaceY==8 && convertedGroup.publicPrefab->prefabId=="bubble-slot" &&
        localLaunch && localLaunch->basic.clickAction==LaunchAction{L"C:\\fixture\\default.exe",true,LaunchType::File} &&
        inheritedLaunch && inheritedLaunch->basic.clickAction==LaunchAction{L"C:\\fixture\\default.exe",true,LaunchType::File},
        "switching to Slot keeps the grid and copies the target's execution settings to its Items");

    state=scene({root});
    writeSceneEdits(state,edits);
    initializePublicObjectGroup(state,1,"bubble-slot",slot);
    resizePublicObjectGroup(state,1,2,2,12,8);
    const auto slotTemplate=group().templateId;
    const auto addSlotItem=[&](ObjectId parent,const wchar_t* name) {
        auto item=addImage(object(reserveObjectId(state.nextObjectId),0));
        item.custom.item.emplace();
        item.custom.item->name=name;
        item.name=name;
        const auto id=item.id;
        state.objects.push_back(std::move(item));
        state.links.push_back({parent,id});
        auto currentEdits=readSceneEdits(state.libraryMetadata);
        currentEdits.objects.emplace(id,origin("slot-item"));
        writeSceneEdits(state,currentEdits);
        return id;
    };
    const auto local=addSlotItem(cell(0,0),L"local item");
    const auto itemTemplate=addSlotItem(slotTemplate,L"default item");
    auto receivedEdits=readSceneEdits(state.libraryMetadata);
    receivedEdits.objects.at(local)={"other-instance",{"other-asset",40,"slot-item"}};
    writeSceneEdits(state,receivedEdits);
    auto receivedMetadata=gallery_scene::metadata(state);
    auto& imageLayers=receivedMetadata[resource_layers::selectionKey];
    imageLayers={{"version",1},{"instances",Json::object()}};
    imageLayers["authoredObjects"][std::to_string(local)]={{"assetId","other-asset"},
        {"image",{{"layer","default-draft"},{"state","cleared"}}}};
    state.libraryMetadata=receivedMetadata.dump();
    resetPublicObjectGroup(state,1);
    const auto inherited=group().publicPrefab->appliedDefaults.at({1,0}).itemId;
    check(inherited && objectAt(inherited).name==L"default item" && find(state,local) &&
        objectAt(local).name==L"default item" && objectAt(local).custom.item->name==L"default item" &&
        !group().publicPrefab->appliedDefaults.at({0,0}).itemId &&
        readSceneEdits(state.libraryMetadata).objects.at(local)==receivedEdits.objects.at(local) &&
        !gallery_scene::metadata(state).contains(resource_layers::selectionKey),
        "group reset updates the foreign Item and clears its old image choice while keeping its independent origin");
    if (!inherited) return;
    objectAt(inherited).custom.item->name=L"item override";
    objectAt(itemTemplate).basic.image->flipY=true;
    const auto disposable=group().publicPrefab->appliedDefaults.at({0,1}).itemId;
    const auto ejected=group().publicPrefab->appliedDefaults.at({1,1}).itemId;
    std::erase_if(state.links,[&](const auto& value){return value.child==ejected;});
    objectAt(inherited).basic.image->flipX=true;
    resetPublicObjectGroup(state,1);
    check(objectAt(inherited).name==L"default item" && objectAt(inherited).custom.item->name==L"default item" &&
        !objectAt(inherited).basic.image->flipX &&
        objectAt(inherited).basic.image->flipY && objectAt(disposable).basic.image->flipY &&
        objectAt(local).basic.image->flipY && !objectAt(ejected).basic.image->flipY &&
        scene_detail::SceneIndex(state).graph.children(cell(1,1)).empty(),
        "every occupied cell follows the target's Item, and the ejected Item and empty cell stay separate");
    std::erase_if(state.objects,[&](const auto& value){return value.id==itemTemplate;});
    std::erase_if(state.links,[&](const auto& value){return value.child==itemTemplate;});
    pruneSceneEdits(state);
    resetPublicObjectGroup(state,1);
    check(find(state,local) && !find(state,inherited) && !find(state,disposable) && find(state,ejected) &&
        group().publicPrefab->appliedDefaults.at({0,1}).item.empty() &&
        objectAt(local).basic.image->flipY,
        "removing the target Item removes inherited occupants and keeps independent Items");
    const auto removedSlot=cell(1,0);
    const auto cropped=resizePublicObjectGroup(state,1,1,2,12,8);
    check(cropped.removedObjects.contains(removedSlot) && !find(state,inherited) &&
        !readSceneEdits(state.libraryMetadata).objects.contains(inherited),
        "shrinking a slot group removes the trimmed cells after their inherited Items are retired");
    if (FAILED(prepareSceneCandidate(state))) {
        check(false,"slot grid with edited defaults passes save validation");
        return;
    }
    TemporaryProfile profile;
    const auto file=profile.root/L"scene.bin";
    check(SUCCEEDED(saveProbeState(file,state)),"write grouped scene through the standard persistence path");
    const auto cold=loadProbeState(file);
    const auto* reopened=find(cold.state,1);
    check(SUCCEEDED(cold.code) && cold.found && reopened && reopened->custom.objectGroup==group() &&
        readSceneEdits(cold.state.libraryMetadata).objects==readSceneEdits(state.libraryMetadata).objects,
        "cold reload keeps the hidden template, topology, per-cell defaults and origins");

    auto imageChoices=scene({root});
    writeSceneEdits(imageChoices,edits);
    auto picturedSlot=slot;
    picturedSlot.basic.image->path=L"C:\\group-fixture\\slot-default.whasset";
    picturedSlot.transform.sizeExplicit=true;
    picturedSlot.transform.width=50;
    picturedSlot.transform.height=60;
    const SlotItemPositionRatios templatePosition{0.275,0.15};
    picturedSlot.custom.slot->itemSizeLink=SlotItemSizeLink{1,1,1,templatePosition,false};
    auto picturedItem=addImage(emptyItem);
    picturedItem.basic.image->path=L"C:\\group-fixture\\item-default.whasset";
    picturedItem.transform.x=14;
    picturedItem.transform.y=9;
    initializePublicObjectGroup(imageChoices,1,"bubble-slot",picturedSlot,{}, {},
        PreparedSlotItem{"slot-item",picturedItem});
    resetPublicObjectGroup(imageChoices,1);
    const auto choiceObject=[&](ObjectId id) -> SavedObject& {
        return *std::ranges::find(imageChoices.objects,id,&SavedObject::id);
    };
    const auto& choiceGroup=*choiceObject(1).custom.objectGroup;
    const auto slotChoice=choiceGroup.cells.at({0,0}),itemChoice=choiceGroup.cells.at({1,0});
    const auto localItem=choiceGroup.publicPrefab->appliedDefaults.at({1,0}).itemId;
    const auto& followingPosition=choiceObject(slotChoice).custom.slot->itemSizeLink;
    check(followingPosition && followingPosition->positionRatios==templatePosition,
        "default Item position preserves a template percentage that already resolves to its rounded local position");
    choiceObject(slotChoice).basic.image->path=L"C:\\group-fixture\\slot-choice.whasset";
    choiceObject(itemChoice).basic.image->path=L"C:\\group-fixture\\other-slot.whasset";
    choiceObject(localItem).basic.image->path=L"C:\\group-fixture\\item-choice.whasset";
    const auto flattened=convertGroupTarget(imageChoices,1,"image-object",{initial});
    const auto* keptSlot=flattened.candidate?find(*flattened.candidate,slotChoice):nullptr;
    const auto* keptItem=flattened.candidate?find(*flattened.candidate,itemChoice):nullptr;
    check(keptSlot && keptSlot->basic.image && keptSlot->basic.image->path==picturedItem.basic.image->path &&
        keptItem && keptItem->basic.image && keptItem->basic.image->path==picturedItem.basic.image->path,
        "flattening takes the target Item's image despite differing per-cell Slot and Item images");

    auto scaledItems=scene({root});
    writeSceneEdits(scaledItems,edits);
    auto picturedGeneral=general;
    picturedGeneral.basic.image->path=L"C:\\group-fixture\\general-default.whasset";
    initializePublicObjectGroup(scaledItems,1,"general-object",picturedGeneral);
    const auto scaledCell=find(scaledItems,1)->custom.objectGroup->cells.at({0,0});
    std::ranges::find(scaledItems.objects,scaledCell,&SavedObject::id)->transform.scale=3;
    auto destinationSlot=slot;
    destinationSlot.transform.scale=1.5;
    const auto groupedSlot=convertGroupTarget(scaledItems,1,"bubble-slot",{destinationSlot,PreparedSlotItem{"slot-item",emptyItem}});
    const auto* slotContent=groupedSlot.candidate?find(*groupedSlot.candidate,1):nullptr;
    const auto scaleItem=slotContent?slotContent->custom.objectGroup->publicPrefab->appliedDefaults.at({0,0}).itemId:ObjectId{};
    const auto defaultScaleItem=slotContent?slotContent->custom.objectGroup->publicPrefab->appliedDefaults.at({1,0}).itemId:ObjectId{};
    const auto* placedScale=groupedSlot.candidate?find(*groupedSlot.candidate,scaleItem):nullptr;
    const auto* fittedScale=groupedSlot.candidate?find(*groupedSlot.candidate,defaultScaleItem):nullptr;
    check(placedScale && fittedScale && placedScale->transform.scale==fittedScale->transform.scale,
        "converting to a Slot fits the same target Item scale for all cells");
}

void prefabConversionTransactions() {
    constexpr std::array<std::string_view,3> types{"image-object","general-object","bubble-slot"};
    const auto recipe=[](std::string_view type) {
        PrefabConversionContent result;
        auto& root=result.root;
        root=object(0,0);
        root.basic.rectangle.reset();
        if (type=="object-group") root.custom.objectGroup.emplace();
        else {
            root.basic.image=SavedImage{L"C:\\conversion-fixture\\default.whasset",48,32};
            if (type=="general-object") root.custom.item.emplace();
            if (type=="bubble-slot") {
                root.custom.slot.emplace();
                SavedObject child=object(0,0);
                child.basic.rectangle.reset();
                child.custom.item.emplace();
                result.item=PreparedSlotItem{"slot-item",std::move(child)};
                result.itemIsFallback=true;
            }
        }
        return result;
    };
    for (const auto sourceType:types) {
        auto source=recipe(sourceType).root;
        source.id=1;
        source.transform.x=120;
        source.transform.y=73;
        source.transform.scale=2;
        source.transform.rotation=90;
        source.transform.dragEnabled=false;
        source.basic.image->path=L"C:\\conversion-fixture\\user-image.whasset";
        source.basic.image->flipX=true;
        auto before=scene({source,object(2,1024,false)});
        SceneEdits edits;
        edits.objects.emplace(1,origin(std::string(sourceType)));
        if (source.custom.slot) {
            auto child=recipe("general-object").root;
            child.id=3;
            child.transform.x=4;
            child.transform.y=-3;
            child.transform.width=32;
            child.transform.height=24;
            child.transform.sizeExplicit=true;
            child.basic.image->path=L"C:\\conversion-fixture\\slot-content.whasset";
            child.basic.clickAction=LaunchAction{L"https://launch.example",true,LaunchType::Text};
            before.objects.front().custom.slot->itemSizeLink=SlotItemSizeLink{child.id,1,1};
            before.objects.push_back(std::move(child));
            before.links.push_back({1,3});
            edits.objects.emplace(3,origin("slot-item"));
        }
        const Json imageSelection={{"assetId","asset"},{"image",{{"layer","default-draft"},{"state","selected"},
            {"sourceImage",{{"managedFile","user-image.whasset"},{"assetResourceSource","asset/default/images/custom.png"}}}}}};
        if (sourceType=="image-object") {
            const Json instance={{"id","asset-instance"},{"assetId","asset"},{"elements",{{"2",ObjectId{2}}}}};
            before.libraryMetadata=Json{{"version",2},{"instances",Json::array({instance})},
                {resource_layers::selectionKey,{{"version",1},{"instances",Json::object()},
                    {"authoredObjects",{{"1",imageSelection}}}}}}.dump();
        }
        writeSceneEdits(before,edits);

        for (const auto destinationType:types) {
            if (sourceType==destinationType) continue;
            const auto converted=convertScenePrefab(before,conversionScope(before),1,
                origin(std::string(destinationType)),recipe(destinationType));
            check(converted.candidate && converted.selected==1 && converted.holdObjectEditor &&
                readSceneEdits(converted.candidate->libraryMetadata).objects.at(1).source.prefabId==destinationType,
                "cross-type conversion retains the selected root and updates its exact source");
            if (sourceType=="image-object" && destinationType=="bubble-slot" && converted.candidate) {
                const auto& slot=*converted.candidate;
                const auto item=std::ranges::find(slot.links,ObjectId{1},&ObjectLink::parent);
                const auto metadata=Json::parse(slot.libraryMetadata);
                const auto& objects=metadata.at(resource_layers::selectionKey).at("authoredObjects");
                check(item!=slot.links.end() && !objects.contains("1") && objects.at(std::to_string(item->child))==imageSelection,
                    "the explicit image source moves from the old root to the newly created Slot Item");
            }
        }

        const auto wrapped=convertScenePrefab(before,conversionScope(before),1,
            origin("object-group"),recipe("object-group"),std::string(sourceType),recipe(sourceType));
        check(wrapped.candidate && wrapped.selection==std::set<ObjectId>{1},
            "wrapping each standalone type produces a selected group in one candidate");
        if (!wrapped.candidate) continue;
        const auto& grouped=*wrapped.candidate;
        const auto* group=find(grouped,1);
        if (!group || !group->custom.objectGroup) {
            check(false,"wrapped candidate has an ObjectGroup component");
            continue;
        }
        const auto& grid=*group->custom.objectGroup;
        const auto* first=find(grouped,grid.cells.at({0,0}));
        const auto* second=find(grouped,grid.cells.at({1,0}));
        check(group->transform.x==source.transform.x && group->transform.y==source.transform.y && !group->transform.dragEnabled &&
            grid.countX==2 && grid.countY==1 && grid.spaceX==0 && grid.spaceY==0 && first && second &&
            first->transform.x==0 && first->transform.y==0 && second->transform.x>0 && second->transform.y==0 &&
            sameConversionImage(*first,source),
            "wrap keeps the first cell at the source origin and adds the second to its right");
        if (!first) continue;

        auto moved=grouped;
        auto& movedRoot=*std::ranges::find(moved.objects,1,&SavedObject::id);
        movedRoot.transform.x=450;
        movedRoot.transform.y=220;
        movedRoot.transform.rotation=180;
        movedRoot.transform.scale=3;
        const auto logicalTemplate=find(moved,grid.templateId);
        for (const auto destinationType:types) {
            const auto unwrapped=convertScenePrefab(moved,conversionScope(moved),1,
                origin(std::string(destinationType)),recipe(destinationType));
            if (!unwrapped.candidate) {
                check(false,"public group can unwrap into each eligible standalone type");
                continue;
            }
            const auto& standalone=*unwrapped.candidate;
            const auto* converted=find(standalone,1);
            check(converted && !converted->custom.objectGroup && !find(standalone,grid.templateId) &&
                !find(standalone,first->id) && unwrapped.selection==std::set<ObjectId>{1},
                "unwrap uses the hidden defaults and removes only the group-owned descendant roots");
            if (!converted || sourceType!=destinationType || !logicalTemplate) continue;
            const auto pose=composeTransform(movedRoot.transform,logicalTemplate->transform);
            check(converted->transform.x==pose.x && converted->transform.y==pose.y &&
                converted->transform.rotation==pose.rotation && converted->transform.scale==pose.scale &&
                converted->transform.active && sameConversionImage(*converted,source),
                "same-type unwrap preserves the first cell placement, active state and item or body image");
            if (source.custom.slot) {
                const auto link=converted->custom.slot->itemSizeLink;
                const auto* item=link?find(standalone,link->itemId):nullptr;
                check(item && item->basic.image && item->basic.image->path==L"C:\\conversion-fixture\\slot-content.whasset" &&
                    std::ranges::find(standalone.links,ObjectLink{1,item->id})!=standalone.links.end(),
                    "a same-type Slot round trip retains the Item content and remaps its size link");
            }
        }

        auto referenced=grouped;
        auto& external=*std::ranges::find(referenced.objects,2,&SavedObject::id);
        external.basic.clickAction=makeObjectAction({first->id,ObjectActionMode::Enable});
        const auto denied=convertScenePrefab(referenced,conversionScope(referenced),1,
            origin(std::string(sourceType)),recipe(sourceType));
        check(denied.code==E_ACCESSDENIED && !denied.candidate && find(referenced,first->id),
            "unwrap rejects an external reference to a removed grid member without partially editing");

        if (sourceType=="image-object") {
            SceneEditTransaction history;
            history.before=before;
            auto confirmed=grouped;
            ++confirmed.generation;
            ProbeState undone,redone;
            check(SUCCEEDED(history.prepare(std::move(confirmed))) &&
                SUCCEEDED(history.reverse(history.candidate,undone)) &&
                find(undone,1) && sameConversionImage(*find(undone,1),source) && !find(undone,1)->custom.objectGroup &&
                SUCCEEDED(history.reapply(undone,redone)) &&
                find(redone,1)->custom.objectGroup==group->custom.objectGroup &&
                readSceneEdits(redone.libraryMetadata).objects==readSceneEdits(grouped.libraryMetadata).objects,
                "one Undo and Redo restore the standalone and its full converted grid");

            TemporaryProfile profile;
            const auto file=profile.root/L"scene.bin";
            check(SUCCEEDED(saveProbeState(file,grouped)),"save the converted grid");
            const auto loaded=loadProbeState(file);
            check(SUCCEEDED(loaded.code) && loaded.found && find(loaded.state,1) &&
                find(loaded.state,1)->custom.objectGroup==group->custom.objectGroup,
                "cold reload keeps the converted group, cell IDs and last applied defaults");
        }
    }
}

std::shared_ptr<const DecodedImage> fixtureBitmap(const std::filesystem::path& root,const wchar_t* name,DWORD pixel) {
    const auto source=root/name;
    BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);file.bfSize=file.bfOffBits+4;
    BITMAPINFOHEADER info{};info.biSize=sizeof(info);info.biWidth=info.biHeight=1;info.biPlanes=1;info.biBitCount=32;
    std::ofstream output(profile_detail::ioPath(source),std::ios::binary);
    output.write(reinterpret_cast<const char*>(&file),sizeof(file));output.write(reinterpret_cast<const char*>(&info),sizeof(info));
    output.write(reinterpret_cast<const char*>(&pixel),sizeof(pixel));
    output.close();
    if (!output) throw std::runtime_error("write the isolated edit-mode bitmap");
    ImageCache images(root/L"images");
    const auto image=images.load(source.wstring());
    if (!image) throw std::runtime_error("prepare the isolated edit-mode bitmap");
    return image;
}

void marqueeBlockers() {
    TemporaryProfile profile;
    const auto image=fixtureBitmap(profile.root,L"marquee.bmp",0xff33aa77);
    const auto placed=[](ObjectId id,std::int64_t order,double x,double y,double size) {
        auto value=object(id,order);
        value.transform.x=x;value.transform.y=y;
        value.transform.position=ObjectPosition::Normal;
        value.transform.width=value.transform.height=size;value.transform.sizeExplicit=true;
        value.basic.rectangle->width=value.basic.rectangle->height=size;
        return value;
    };
    auto rotated=placed(10,4096,300,265,100);
    rotated.transform.rotation=45;rotated.transform.blockEditInput=true;
    const auto covered=placed(11,0,300,265,8),corner=placed(12,1024,240,325,8);
    auto previous=placed(13,2048,520,180,8);previous.transform.active=false;
    auto hidden=placed(14,5120,515,300,100);
    hidden.basic.rectangle.reset();hidden.basic.image=SavedImage{image->storagePath,100,100};
    hidden.transform.blockEditInput=true;
    const auto underHidden=placed(15,3072,515,300,8);

    auto source=placed(20,0,900,420,30),display=placed(21,6144,660,420,30);
    auto sourceSlot=placed(22,0,0,0,30),displaySlot=placed(23,7168,0,0,30);
    auto sourceItem=placed(24,1024,0,0,60);
    sourceSlot.custom.slot.emplace();displaySlot.custom.slot.emplace();sourceItem.custom.item.emplace();
    source.basic.rectangle.reset();display.basic.rectangle.reset();displaySlot.basic.rectangle.reset();
    source.custom.objectGroup.emplace();display.custom.objectGroup.emplace();
    source.custom.objectGroup->templateId=sourceSlot.id;source.custom.objectGroup->cells[{}]=sourceSlot.id;
    display.custom.objectGroup->templateId=displaySlot.id;display.custom.objectGroup->cells[{}]=displaySlot.id;
    display.custom.slotPresentation=SlotPresentationComponent{source.id,true,1.5};
    display.transform.rotation=45;displaySlot.transform.blockEditInput=true;
    const auto underAlias=placed(25,0,688,448,8),outsideAlias=placed(26,0,712,472,8);
    auto fixture=scene({rotated,covered,corner,previous,hidden,underHidden,source,display,sourceSlot,displaySlot,
        sourceItem,underAlias,outsideAlias});
    fixture.links={{source.id,sourceSlot.id},{sourceSlot.id,sourceItem.id},{display.id,displaySlot.id}};
    fixture.sceneId=newStateIdentity();
    fixture.settingsTab=2;
    fixture.imageVisuals[imageVisualIdentity(image->storagePath)]={0,0,0};
    const auto stateFile=profile.root/L"scene.bin";
    if (FAILED(prepareSceneCandidate(fixture)) || FAILED(saveProbeState(stateFile,fixture)))
        throw std::runtime_error("write the isolated marquee scene");
    probe_test::NativeProbeHost host;
    host.start(stateFile,SW_HIDE,true);
    host.checkEditMarqueeBlockers(rotated.id,covered.id,corner.id,previous.id,hidden.id,underHidden.id,
        displaySlot.id,sourceItem.id,underAlias.id,outsideAlias.id);
    check(host.close(),"close the hidden marquee fixture");
}

void publicBundlePointerSelection() {
    TemporaryProfile profile;
    constexpr ObjectId first=20,second=30,room=40,sibling=50;
    const auto root=[&](ObjectId id,double x,ObjectPosition position,SortingLayer layer) {
        auto value=object(id,0);
        value.basic.rectangle.reset();
        value.custom.objectGroup.emplace();
        value.transform.position=position;
        value.transform.sortingLayer=layer;
        value.transform.x=x;
        value.transform.y=340;
        return value;
    };
    auto peer=object(sibling,0);
    peer.basic.image=SavedImage{L"",peer.transform.width,peer.transform.height};
    peer.transform.x=340;
    peer.transform.y=500;
    peer.transform.position=ObjectPosition::Normal;
    auto detailBundle=root(room,480,ObjectPosition::Desktop,SortingLayer::Inventory);
    // Front Normal cells can cover Detail content in the native picker.
    detailBundle.transform.y=520;
    auto state=scene({root(first,340,ObjectPosition::Normal,SortingLayer::Desktop),
        root(second,650,ObjectPosition::Normal,SortingLayer::Desktop),std::move(detailBundle),std::move(peer)});
    state.sceneId=newStateIdentity();
    SceneEdits edits;
    for (const auto id:{first,second,room}) edits.objects.emplace(id,origin("object-group"));
    writeSceneEdits(state,edits);
    const auto size=[](SavedObject& value,double dimensions) {
        value.transform.width=value.transform.height=dimensions;
        value.transform.sizeExplicit=true;
        value.basic.rectangle->width=value.basic.rectangle->height=dimensions;
    };
    for (const auto id:{first,second,room}) {
        auto slot=object(0,0);
        slot.custom.slot.emplace();
        auto item=object(0,0);
        item.custom.item.emplace();
        item.basic.editExposure->selectInSlot=true;
        slot.transform.position=item.transform.position=find(state,id)->transform.position;
        slot.transform.sortingLayer=item.transform.sortingLayer=find(state,id)->transform.sortingLayer;
        size(slot,76);
        size(item,32);
        initializePublicObjectGroup(state,id,"bubble-slot",std::move(slot),{}, {},PreparedSlotItem{"slot-item",std::move(item)});
        resizePublicObjectGroup(state,id,2,1,64,0);
    }
    auto detail=detail_scene::create(state,L"묶음 선택 확인 🧪");
    if (!detail.candidate) throw std::runtime_error("create the isolated bundle selection detail scene");
    state=std::move(*detail.candidate);
    const auto content=detail_scene::readRegistry(state).contents.at(0);
    state.links.push_back({content,room});
    const auto file=profile.root/L"묶음 선택 🧪.bin";
    if (FAILED(prepareSceneCandidate(state)) || FAILED(saveProbeState(file,state)))
        throw std::runtime_error("write the isolated bundle selection scene");
    probe_test::NativeProbeHost host;
    host.start(file,SW_HIDE,true,{}, {},false);
    host.checkPublicBundleSelection(first,second,room,content,sibling);
    check(host.close(),"close the isolated bundle selection fixture");
}

void offscreenPlacementThroughNative() {
    TemporaryProfile profile;
    auto source=object(1,0);
    auto peer=object(2,1024,false);
    source.transform.x=source.transform.y=48;
    peer.transform.x=peer.transform.y=84;
    auto state=scene({std::move(source),std::move(peer)});
    state.sceneId=newStateIdentity();
    const auto file=profile.root/L"화면 밖 🧪.bin";
    if (FAILED(prepareSceneCandidate(state)) || FAILED(saveProbeState(file,state)))
        throw std::runtime_error("write the isolated offscreen confirmation scene");
    probe_test::NativeProbeHost host;
    host.start(file,SW_HIDE,true,{}, {},false);
    auto bindings=std::make_shared<UserEditBindingPlan>();
    bindings->sceneId=state.sceneId;
    bindings->editWorkspaceMembers={1,2};
    bindings->editModeOwners={{1,"offscreen-fixture"},{2,"offscreen-fixture"}};
    host.seedInteractiveBindings(std::move(bindings));
    host.checkOffscreenPlacement(1,2);
    check(host.close(),"close the isolated offscreen confirmation fixture");
}

void objectLibraryDeleteShortcutThroughNative() {
    TemporaryProfile profile;
    constexpr ObjectId retained=7;
    auto savedObject=object(1,0);
    savedObject.name=L"보관할 사각형 🧪";
    auto source=scene({savedObject});
    source.sceneId=newStateIdentity();
    const Json menus={{"version",1},{"emptyMenu",{"edit-mode"}},{"objectMenu",{"copy","edit-mode"}},
        {"anchors",Json::array()},{"prefabs",Json::array({{{"id","public-rectangle"},
            {"name",{{"en-US","Rectangle"},{"ko-KR","사각형"}}},{"components",{"rectangle","edit-exposure"}}}})}};
    const Json scripts=Json::array({{{"id","shortcut"},{"path","scripts/shortcut.ascrt"},{"order",0u},
        {"objectIds",{savedObject.id}},{"userControls",Json::array()},{"editMode",menus}}});
    std::string entry;
    {
        LibraryManager library(profile.root);
        const auto asset=library.execute({{"action","asset.saveSelection"},{"name","Shortcut fixture"},
            {"assetScripts",scripts}},source,{savedObject.id});
        if (FAILED(asset.code) || !asset.scene)
            throw std::runtime_error("register isolated shortcut asset: "+profile_detail::utf8(asset.message));
        const auto mapped=Json::parse(asset.scene->libraryMetadata).at("instances").at(0).at("elements");
        const auto runtime=stateUnsigned(mapped.at(std::to_string(savedObject.id)));
        const auto shelf=library.execute({{"action","objectLibrary.save"},{"name","Shortcut fixture shelf"}},*asset.scene,{runtime});
        if (FAILED(shelf.code)) throw std::runtime_error("save the isolated shelf entry: "+profile_detail::utf8(shelf.message));
        entry=library.model().at("objectLibrary").at("rows").at(0).at("id").get<std::string>();
    }

    auto target=scene({object(retained,0,false)});
    target.sceneId=newStateIdentity();
    const auto file=profile.root/L"보관함 삭제 🧪.bin";
    if (FAILED(prepareSceneCandidate(target)) || FAILED(saveProbeState(file,target)))
        throw std::runtime_error("save the isolated shortcut target scene");
    probe_test::NativeProbeHost host;
    host.start(file,SW_HIDE,true,{}, {},false);
    host.checkObjectLibraryDeleteShortcut(entry);
    check(host.close() && host.waitStopped(1),"close the hidden object library shortcut fixture");
    const auto cold=loadProbeState(file);
    check(SUCCEEDED(cold.code) && cold.found && find(cold.state,retained),"cold scene retains the non-editable object");
}

void permanentAssetDeleteHistoryThroughNative() {
    TemporaryProfile profile;
    auto state=scene({object(1,0)});
    state.sceneId=newStateIdentity();
    state.generation=3;
    std::string assetId;
    {
        LibraryManager library(profile.root);
        const auto saved=library.execute({{"action","asset.saveSelection"},{"name","History retirement fixture"}},state,{1});
        if (FAILED(saved.code) || !saved.scene)
            throw std::runtime_error("register the history retirement fixture: "+profile_detail::utf8(saved.message));
        assetId=library.model().at("assets").at(0).at("id").get<std::string>();
    }
    const auto file=profile.root/L"probe-state.bin";
    if (FAILED(prepareSceneCandidate(state)) || FAILED(saveProbeState(file,state)))
        throw std::runtime_error("write the independent history retirement scene");
    probe_test::NativeProbeHost host;
    host.start(file,SW_HIDE,true,{}, {},false);
    const auto generation=host.acceptedScene().generation;
    host.checkPermanentAssetDeleteHistory(assetId);
    check(host.close(),"close the isolated asset history verification host");
    const auto cold=loadProbeState(file);
    check(SUCCEEDED(cold.code) && cold.found && cold.state.sceneId==state.sceneId && cold.state.generation==generation &&
        cold.state.objects.size()==1,"catalog-only retirement leaves the saved scene at the same generation");
}

void editModeCutThroughNative() {
    TemporaryProfile profile;
    auto source=object(1,0);
    source.name=L"이동할 원본 😶";
    source.basic.rectangle->opacity=0.63;
    auto child=object(2,1024);
    child.name=L"원본의 하위 객체";
    auto replacement=object(3,2048);
    replacement.name=L"별도 복사 대상";
    // Keep the real right-side grip within the monitor work area.
    replacement.transform.x=160;
    replacement.transform.y=160;
    auto before=scene({source,child,replacement});
    before.sceneId=newStateIdentity();
    before.links={{source.id,child.id}};
    constexpr std::wstring_view detailName=L"잘라내기 검증 장면 🧪";
    const auto detail=detail_scene::create(before,detailName);
    if (!detail.candidate) throw std::runtime_error("prepare a fixture-owned detail scene");
    before=*detail.candidate;
    const auto detailId=detail_scene::readRegistry(before).contents.at(0);
    const Json menus={{"version",1},{"emptyMenu",{"paste","edit-mode"}},
        {"objectMenu",{"copy","paste","duplicate","delete","edit-mode"}},{"anchors",Json::array()},
        {"prefabs",Json::array({{{"id","public-rectangle"},{"name",{{"en-US","Rectangle"},{"ko-KR","사각형"}}},
            {"components",{"rectangle","edit-exposure"}}}})}};
    const Json scripts=Json::array({{{"id","cut-fixture"},{"path","scripts/cut-fixture.ascrt"},{"order",0u},
        {"objectIds",{source.id,child.id,replacement.id,detailId}},{"detailScenes",{detailId}},
        {"userControls",Json::array()},{"editMode",menus}}});
    ProbeState opened;
    {
        LibraryManager library(profile.root);
        const auto saved=library.execute({{"action","asset.saveSelection"},{"name","Native cut fixture"},
            {"assetScripts",scripts}},before,{source.id,replacement.id,detailId});
        if (FAILED(saved.code) || !saved.scene)
            throw std::runtime_error("register isolated cut asset: "+profile_detail::utf8(saved.message));
        const auto asset=library.model().at("assets").at(0).at("id");
        auto empty=scene({});
        empty.sceneId=newStateIdentity();
        auto applied=library.execute({{"action","asset.add"},{"id",asset}},empty,{});
        if (FAILED(applied.code) || !applied.scene)
            throw std::runtime_error("apply isolated cut asset: "+profile_detail::utf8(applied.message));
        opened=std::move(*applied.scene);
    }
    const auto elements=Json::parse(opened.libraryMetadata).at("instances").at(0).at("elements");
    const auto runtime=[&](ObjectId id) { return stateUnsigned(elements.at(std::to_string(id))); };
    const auto sourceId=runtime(source.id),childId=runtime(child.id),replacementId=runtime(replacement.id);
    const auto content=runtime(detailId);
    const auto file=profile.root/L"장면 🧪.bin";
    if (FAILED(saveProbeState(file,opened))) throw std::runtime_error("save the isolated cut fixture scene");
    std::atomic<bool> rejectWrite{};
    std::atomic<unsigned> rejectedWrites{};
    probe_test::NativeProbeHost host;
    host.start(file,SW_HIDE,true,{},[&](const ProbeState& state) {
        if (std::ranges::find(state.links,ObjectLink{content,sourceId})!=state.links.end() && rejectWrite.exchange(false)) {
            ++rejectedWrites;
            return HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }
        return S_OK;
    });
    host.checkEditModeCut(sourceId,childId,replacementId,content,detailName,[&] { rejectWrite=true; });
    check(rejectedWrites==1,"the cut failure comes from the candidate's own writer");
    check(host.close(),"close the isolated cut fixture after the approved placement");
    const auto cold=loadProbeState(file);
    check(SUCCEEDED(cold.code) && cold.found && find(cold.state,sourceId) && find(cold.state,childId) &&
        std::ranges::find(cold.state.links,ObjectLink{content,sourceId})!=cold.state.links.end() &&
        std::ranges::find(cold.state.links,ObjectLink{sourceId,childId})!=cold.state.links.end(),
        "cold storage retains one moved source with the same child and destination IDs");
}

void editModeCutLatency() {
    const auto run=[](TemporaryProfile& profile,ProbeState scene,ObjectId source,ObjectId detail,std::string_view workload) {
        const auto* room=find(scene,detail);
        if (!room || room->name.empty()) throw std::runtime_error("resolve the CUT timing destination");
        const auto file=profile.root/L"성능-CUT-🧪.bin";
        if (FAILED(saveProbeState(file,scene))) throw std::runtime_error("write the Unicode CUT timing scene");
        probe_test::NativeProbeHost host;
        host.start(file,SW_HIDE,true,{}, {},false);
        auto result=host.measureEditModeCutLatency(source,detail,room->name);
        if (!host.close()) throw std::runtime_error("close the CUT timing fixture after the final durable Undo");
        result["workload"]=workload;
        std::cout<<result.dump()<<'\n';
    };

    // Use the actual public menu and verified instance on the small scene too.
    {
        TemporaryProfile profile;
        auto source=object(1,0);
        source.name=L"작은 잘라내기 대상 🧪";
        auto before=scene({source});
        before.sceneId=newStateIdentity();
        auto room=detail_scene::create(before,L"성능 측정 하위 장면");
        if (!room.candidate) throw std::runtime_error("prepare the latency fixture scene");
        const auto content=detail_scene::readRegistry(*room.candidate).contents.at(0);
        const Json menus={{"version",1},{"emptyMenu",{"paste","edit-mode"}},{"objectMenu",{"copy","paste","edit-mode"}},
            {"anchors",Json::array()},{"prefabs",Json::array({{{"id","public-rectangle"},
                {"name",{{"en-US","Rectangle"},{"ko-KR","사각형"}}},{"components",{"rectangle","edit-exposure"}}}})}};
        const Json scripts=Json::array({{{"id","timing-fixture"},{"path","scripts/timing-fixture.ascrt"},{"order",0u},
            {"objectIds",{source.id,content}},{"detailScenes",{content}},{"userControls",Json::array()},{"editMode",menus}}});
        ProbeState opened;
        {
            LibraryManager library(profile.root);
            const auto saved=library.execute({{"action","asset.saveSelection"},{"name","CUT timing fixture"},
                {"assetScripts",scripts}},*room.candidate,{source.id,content});
            if (FAILED(saved.code) || !saved.scene) throw std::runtime_error("register the CUT timing fixture");
            auto empty=scene({});
            empty.sceneId=newStateIdentity();
            auto placed=library.execute({{"action","asset.add"},{"id",library.model().at("assets").at(0).at("id")}},empty,{});
            if (FAILED(placed.code) || !placed.scene) throw std::runtime_error("apply the CUT timing fixture");
            opened=std::move(*placed.scene);
        }
        const auto elements=Json::parse(opened.libraryMetadata).at("instances").at(0).at("elements");
        run(profile,std::move(opened),stateUnsigned(elements.at(std::to_string(source.id))),
            stateUnsigned(elements.at(std::to_string(content))),"single");
    }

    {
        TemporaryProfile profile;
        const auto project=std::filesystem::absolute(profile_detail::path(__FILE__)).parent_path().parent_path();
        const auto source=project/L"content/assets/sponge-hud/revisions/r1.dev.40";
        ProbeState measuredScene;
        ObjectId managedGroup{},content{};
        {
            LibraryManager library(profile.root);
            auto initial=scene({});
            initial.sceneId=newStateIdentity();
            const auto imported=library.execute({{"action","asset.importSource"},
                {"path",profile_detail::utf8(source.wstring())}},initial,{});
            if (FAILED(imported.code)) throw imported.code;
            const auto placed=library.execute({{"action","asset.add"},{"id",library.model().at("assets").at(0).at("id")}},
                initial,{});
            if (FAILED(placed.code) || !placed.scene) throw std::runtime_error("place the real Sponge asset for CUT timing");
            const auto bindings=library.compileUserEditBindings(*placed.scene);
            if (!bindings || bindings->editModePolicies.size()!=1) throw std::runtime_error("verify the Sponge edit policy");
            const auto& [instance,policy]=*bindings->editModePolicies.begin();
            const auto findPrefab=[&](std::string_view id) -> const PrefabDefinition& {
                const auto recipe=std::ranges::find(policy->declaration.prefabs,id,&PrefabDefinition::id);
                if (recipe==policy->declaration.prefabs.end()) throw std::runtime_error("find the verified Sponge prefab");
                return *recipe;
            };
            const auto& recipe=findPrefab("object-group");
            if (!recipe.objectGroup) throw std::runtime_error("verify the Sponge object group declaration");
            const auto& slotRecipe=findPrefab(recipe.objectGroup->defaultPrefab);
            const auto emit=[&](const PrefabDefinition& prefab) {
                return preparePrefabConversionContent(*policy,prefab,false).root;
            };
            auto slot=emit(slotRecipe);
            const auto hover=preparePrefabHoverTarget(slot,slotRecipe,policy->runtimeObjects);
            const SceneScope scope{bindings->sceneId,bindings->editModeOwners,
                bindings->editWorkspaceMembers,bindings->editWorkspaceMembers};
            const PreparedGroupMember member{slotRecipe.id,std::move(slot),hover,prepareDefaultSlotItem(*policy,slotRecipe,false)};
            const std::array nodes{PreparedNode{emit(recipe),{instance,{policy->assetId,policy->revision,recipe.id}},
                {},{},{},{},{},member}};
            const auto group=insertObjects(*placed.scene,scope,nodes,Placement{instance,{}, {30,40}});
            if (FAILED(group.code) || !group.candidate || !group.selected)
                throw std::runtime_error("create the movable public Sponge group");
            managedGroup=*group.selected;
            measuredScene=*group.candidate;
            const auto expanded=resizePublicObjectGroup(measuredScene,managedGroup,6,3,4,4);
            reconcilePublicObjectGroupStructure(*group.candidate,measuredScene,managedGroup,expanded);
            if (FAILED(prepareSceneCandidate(measuredScene))) throw std::runtime_error("prepare the expanded Sponge group");
            const auto* root=find(measuredScene,managedGroup);
            if (!root || !root->custom.objectGroup || root->custom.objectGroup->cells.size()!=18)
                throw std::runtime_error("verify the representative 18-cell managed group");
            content=detail_scene::readRegistry(measuredScene).contents.at(0);
        }
        run(profile,std::move(measuredScene),managedGroup,content,"sponge-managed-group");
    }
}

void openInventoryPlacement() {
    TemporaryProfile profile;
    using Json=nlohmann::json;
    auto container=object(1,0,false);
    container.name=L"Inventory container";
    container.basic.rectangle.reset();
    container.transform.leftClickAllowed=container.transform.rightClickAllowed=container.transform.dragAllowed=false;
    auto anchor=object(2,1024,false);
    anchor.name=L"Inventory backdrop";
    anchor.basic.rectangle->fillViewport=true;
    anchor.basic.rectangle->opacity=0.7;
    anchor.transform.blockEditInput=true;
    anchor.basic.clickAction=makeObjectAction({container.id,ObjectActionMode::Disable});
    auto source=object(3,2048);
    source.name=L"Public furniture";
    source.basic.rectangle->opacity=0.65;
    source.transform.dragAllowed=false;
    source.transform.x=160;
    source.transform.y=160;
    auto item=object(4,3072);
    item.transform.x=540;
    item.transform.y=150;
    auto display=object(5,4096,false);
    display.transform.active=false;
    auto text=object(6,5120,false);
    text.basic.rectangle.reset();
    text.basic.text.emplace();
    item.custom.item=ItemComponent{L"Public Fixture Item",ItemTooltipOptions{true,display.id,text.id}};
    auto bundle=object(7,6144);
    bundle.name=L"Public fixed grid";
    bundle.basic.rectangle.reset();
    bundle.transform.x=400;
    bundle.transform.y=325;
    auto prototype=object(8,7168,false);
    prototype.transform.active=false;
    auto cell=object(9,8192);
    cell.transform.dragAllowed=cell.transform.dragEnabled=cell.transform.rightClickAllowed=false;
    auto otherCell=cell;
    otherCell.id=10;
    otherCell.transform.x=60;
    otherCell.transform.loadOrder=9216;
    auto& grid=bundle.custom.objectGroup.emplace();
    grid.fixedCells=true;
    grid.countX=2;
    grid.templateId=prototype.id;
    grid.cells={{{0,0},cell.id},{{1,0},otherCell.id}};
    auto before=scene({container,anchor,source,item,display,text,bundle,prototype,cell,otherCell});
    before.sceneId=newStateIdentity();
    before.links={{container.id,anchor.id},{container.id,source.id},{container.id,item.id},
        {container.id,display.id},{display.id,text.id},{container.id,bundle.id},{bundle.id,prototype.id},
        {bundle.id,cell.id},{bundle.id,otherCell.id}};
    for (auto& value:before.objects) {
        value.transform.position=ObjectPosition::Normal;
        value.transform.sortingLayer=SortingLayer::Inventory;
    }
    if (FAILED(prepareSceneCandidate(before))) throw std::runtime_error("prepare fixture inventory scene");
    const Json menus={{"version",1},{"emptyMenu",{"add","paste","edit-mode"}},
        {"objectMenu",{"copy","duplicate","delete","edit-mode"}},{"anchors",{anchor.id}},
        {"prefabs",Json::array({{{"id","public-rectangle"},{"name",{{"en-US","Rectangle"},{"ko-KR","Rectangle"}}},
            {"components",{"rectangle","edit-exposure"}}}})}};
    const Json controls=Json::array({
        {{"id","source-opacity"},{"field","rectangle.opacity"},{"kind","number"},{"label","Opacity"},
            {"min",0},{"max",1},{"target",{{"objectId",source.id}}}},
        {{"id","item-name"},{"field","item.name"},{"kind","text"},{"label","Item name"},{"target",{{"objectId",item.id}}}},
        {{"id","item-tooltip"},{"field","item.tooltip.enabled"},{"kind","boolean"},{"label","Tooltip"},
            {"target",{{"objectId",item.id}}}}
    });
    const Json scripts=Json::array({{{"id","inventory"},{"path","scripts/inventory.ascrt"},{"order",0u},
        {"objectIds",{container.id,anchor.id,source.id,item.id,display.id,text.id,bundle.id,prototype.id,cell.id,otherCell.id}},
        {"userControls",controls},{"editMode",menus}}});
    const Json resetSection={{"id","furniture"},{"title",{{"en-US","Furniture"},{"ko-KR","가구"}}},
        {"items",Json::array({{{"field","rectangle.opacity"}},{{"field","object.rotation"}}})}};
    const Json editorLayouts={{"format","WallpaperHUD.ObjectEditorLayouts"},{"version",1},
        {"prefabs",{{"object-"+std::to_string(source.id),{{"editor",Json::array({resetSection})}}}}}};
    const auto stateFile=profile.root/L"scene.bin";
    ProbeState opened;
    {
        LibraryManager library(profile.root);
        const auto saved=library.execute({{"action","asset.saveSelection"},{"name","Native edit-mode fixture"},
            {"assetScripts",scripts},{"objectEditorLayouts",editorLayouts}},before,{container.id});
        if (FAILED(saved.code) || !saved.scene) throw std::runtime_error("register isolated inventory asset and public recipe");
        authoredItemPresetRoundTrip(library,*saved.scene,item.id,container.id,display.id,text.id);
        const auto id=library.model().at("assets").at(0).at("id");
        auto result=library.execute({{"action","asset.openForEditing"},{"id",id},{"decision","discard"}},*saved.scene,{});
        if (FAILED(result.code) || !result.scene) throw std::runtime_error("open isolated inventory asset workspace");
        opened=std::move(*result.scene);
    }
    const auto mapping=Json::parse(opened.libraryMetadata).at("instances").at(0).at("elements");
    const auto runtime=[&](ObjectId id){return stateUnsigned(mapping.at(std::to_string(id)));};
    opened.settingsTab=2;
    if (FAILED(saveProbeState(stateFile,opened))) throw std::runtime_error("write isolated registered inventory scene");
    struct GroupWriteGate {
        std::mutex mutex;
        std::condition_variable change;
        bool entered{},released{};
        void release() {
            std::lock_guard lock(mutex);
            released=true;change.notify_all();
        }
    } gate;
    probe_test::NativeProbeHost host;
    struct ReleaseGate {GroupWriteGate& gate;~ReleaseGate(){gate.release();}} release{gate};
    host.start(stateFile,SW_HIDE,true,{},[&](const ProbeState& state) {
        if (readSceneGroups(state.libraryMetadata).empty()) return S_OK;
        std::unique_lock lock(gate.mutex);
        if (gate.released || gate.entered) return S_OK;
        gate.entered=true;gate.change.notify_all();
        return gate.change.wait_for(lock,std::chrono::seconds(12),[&]{return gate.released;})?S_OK:E_ABORT;
    });
    const auto publicSource=runtime(source.id);
    host.checkObjectEditorSectionReset(publicSource);
    const auto coldImage=fixtureBitmap(profile.root,L"cold-menu-image.bmp",0xff669933);
    host.checkPublicEditMenuPreparation(publicSource,coldImage->storagePath);
    const auto copy=host.checkPublicEditPlacement(runtime(container.id),runtime(anchor.id),publicSource);
    host.checkPublicEditOrder(publicSource,copy);
    host.checkPublicEditGrouping(publicSource,copy,runtime(item.id));
    const auto grouping=readSceneGroups(host.acceptedScene().libraryMetadata);
    check(grouping.size()==1,"retain the original group ID after the pre-write Undo and Redo");
    host.flushInteractive();
    {
        std::unique_lock lock(gate.mutex);
        if (!gate.change.wait_for(lock,std::chrono::seconds(10),[&]{return gate.entered;}))
            throw std::runtime_error("the group save must reach the controlled background writer");
    }
    const auto groupWrite=host.acceptedScene().generation;
    check(SUCCEEDED(host.interactiveHistory(false).code) && readSceneGroups(host.liveScene().libraryMetadata).empty(),
        "Undo accepts a newer ungrouped scene while the old write is held");
    check(SUCCEEDED(host.interactiveHistory(true).code) && readSceneGroups(host.liveScene().libraryMetadata)==grouping,
        "Redo accepts the same group independently of the held writer");
    check(SUCCEEDED(host.interactiveHistory(false).code) && host.acceptedScene().generation==groupWrite+3,
        "another Undo supersedes both earlier accepted write generations");
    gate.release();
    check(host.waitScene([&](const ProbeState& state) {
        return state.generation==groupWrite+3 && readSceneGroups(state.libraryMetadata).empty();
    },15000),"the held older write cannot override the durable latest Undo");
    check(SUCCEEDED(host.interactiveHistory(true).code),"Redo remains available after the newest Undo is durable");
    check(host.close(),"close the hidden native edit-mode fixture after its save settles");
    const auto cold=loadProbeState(stateFile);
    check(SUCCEEDED(cold.code) && cold.found && readSceneGroups(cold.state.libraryMetadata)==grouping,
        "cold reload restores the same group after a close-time save barrier");
}
}

int main(int argc,char** argv) {
    const auto run=[](const char* name,void (*fixture)()) {
        try { fixture(); }
        catch (const std::exception& error) { std::cerr<<"FAIL: "<<name<<": "<<error.what()<<'\n'; ++failures; }
        catch (HRESULT code) { std::cerr<<"FAIL: "<<name<<" HRESULT "<<std::hex<<code<<'\n'; ++failures; }
    };
    if (argc==2 && std::string_view(argv[1])=="--permanent-asset-delete-history") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("permanentAssetDeleteHistoryThroughNative",permanentAssetDeleteHistoryThroughNative);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated asset history fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--object-library-delete-shortcut") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("objectLibraryDeleteShortcutThroughNative",objectLibraryDeleteShortcutThroughNative);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated object library shortcut fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--refreshed-image-defaults") {
        run("refreshedImageResetDefaults",refreshedImageResetDefaults);
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--sponge-slot-highlight-rasters") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("spongeSlotHighlightRasters",[]{spongePrefabDefaults(true);});
            CoUninitialize();
        } else check(false,"initialize COM for the isolated Sponge prefab fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--offscreen-placement") {
        run("offscreenPlacementPolicy",offscreenPlacementPolicy);
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("offscreenPlacementThroughNative",offscreenPlacementThroughNative);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated offscreen confirmation fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--public-group-grid") {
        run("publicObjectGroupGrid",publicObjectGroupGrid);
        run("publicObjectGroupSessionGrid",publicObjectGroupSessionGrid);
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--slot-item-order") {
        run("occupiedSlotStructuralEdits",occupiedSlotStructuralEdits);
        run("slotItemOrderInDetailScene",slotItemOrderInDetailScene);
        run("deleteCurrentSlotItem",deleteCurrentSlotItem);
        run("prefabConversionTransactions",prefabConversionTransactions);
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--mixed-source-grouping") {
        run("mixedSourceEditGrouping",mixedSourceEditGrouping);
        run("groupingNewRootsWithClosedDetailGroups",groupingNewRootsWithClosedDetailGroups);
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--edit-mode-cut-latency") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("editModeCutLatency",editModeCutLatency);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated CUT timing fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--public-bundle-selection") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("publicBundlePointerSelection",publicBundlePointerSelection);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated bundle selection fixture");
        return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--edit-mode-cut") {
        const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        if (SUCCEEDED(com)) {
            run("editModeCutThroughNative",editModeCutThroughNative);
            CoUninitialize();
        } else check(false,"initialize COM for the isolated cut fixture");
        return failures?1:0;
    }
    if (argc!=1) return 2;
    offscreenPlacementPolicy();
    placementAndIdentity();
    sharedImageValues();
    publicClockText();
    deletion();
    ordering();
    occupiedSlotStructuralEdits();
    slotItemOrderInDetailScene();
    sameSceneDuplicate();
    duplicateAuthoredImageSources();
    duplicateOccupiedSlotAdmission();
    run("groupingNewRootsWithClosedDetailGroups",groupingNewRootsWithClosedDetailGroups);
    run("mixedSourceEditGrouping",mixedSourceEditGrouping);
    run("managedCellObjectCommands",managedCellObjectCommands);
    if (const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);SUCCEEDED(com)) {
        run("offscreenPlacementThroughNative",offscreenPlacementThroughNative);
        run("objectLibraryDeleteShortcutThroughNative",objectLibraryDeleteShortcutThroughNative);
        run("deleteCurrentSlotItem",deleteCurrentSlotItem);
        run("slotPrefabUsesInstanceReceiver",slotPrefabUsesInstanceReceiver);
        run("detailSceneAssetAndPresetRoundTrip",detailSceneAssetAndPresetRoundTrip);
        run("spongePrefabDefaults",[]{spongePrefabDefaults();});
        run("publicObjectGroupGrid",publicObjectGroupGrid);
        run("publicObjectGroupSessionGrid",publicObjectGroupSessionGrid);
        run("prefabConversionTransactions",prefabConversionTransactions);
        run("groupsAndRemapping",groupsAndRemapping);
        run("nestedGroupsSplitByAnchor",nestedGroupsSplitByAnchor);
        run("bundleMembershipInEditGroups",bundleMembershipInEditGroups);
        run("groupedClipboard",groupedClipboard);
        run("marqueeBlockers",marqueeBlockers);
        run("publicBundlePointerSelection",publicBundlePointerSelection);
        run("openInventoryPlacement",openInventoryPlacement);
        run("permanentAssetDeleteHistoryThroughNative",permanentAssetDeleteHistoryThroughNative);
        run("editModeCutThroughNative",editModeCutThroughNative);
        CoUninitialize();
    } else check(false,"initialize COM for the isolated native host fixture");
    return failures?1:0;
}
