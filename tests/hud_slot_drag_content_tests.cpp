#include <windows.h>
#include <objbase.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/image_assets.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/item_manager.hpp"
#include "native/item_drop_fixture.hpp"
#include "native/domains/scene/input_system.hpp"
#include "native/domains/editor/user_edit_bindings.hpp"
#include "native/domains/editor/edit_mode_prefab.hpp"
#include "native/domains/editor/edit_mode_slot_item_eject.hpp"
#include "native/domains/scene/detail_scene.hpp"
#include "native/domains/scene/detail_scene_launch.hpp"
#include "native/domains/editor/scene_edit_system.hpp"
#include "native/domains/persistence/scene_snapshot.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace hud;
using Json=nlohmann::json;
using Path=std::filesystem::path;
Json report={{"scope","Actual fixed40 Git assets and an isolated saved preset through the native library, WIC decode, pure picking and transfer APIs; no window, renderer, input dispatch or normal profile"},
    {"checks",Json::array()},{"operations",Json::array()}};
Path reportRoot;
void check(bool value,const char* message) {
    report["checks"].push_back({{"passed",value},{"message",message}});
    if (!value) throw std::runtime_error(message);
}
void succeeded(HRESULT code,const char* message) {
    if (FAILED(code)) { report["failedHresult"]=static_cast<std::int32_t>(code);throw std::runtime_error(message); }
}
void writeReport() {
    if (reportRoot.empty()) return;
    std::ofstream out(profile_detail::ioPath(reportRoot/L"result.json"),std::ios::binary|std::ios::trunc);
    out<<report.dump(2)<<'\n';
}
Json readJson(const Path& path) {
    std::ifstream in(profile_detail::ioPath(path),std::ios::binary);
    if (!in) throw std::runtime_error("read actual source JSON");
    return Json::parse(in);
}
Json sourceFiles(const Path& repository) {
    Json result=Json::object();
    for (const auto name:{L"block-hud",L"sponge-hud",L"clock-text"}) {
        const auto root=repository/L"content"/L"assets"/name/L"revisions"/L"r1.dev.40";
        const auto manifest=readJson(root/L"manifest.json");
        result[profile_detail::utf8((root/L"manifest.json").wstring())]=profile_detail::hash(root/L"manifest.json");
        for (const auto* key:{"scripts","resources"}) for (const auto& entry:manifest.at(key)) {
            const auto file=root/profile_detail::path(entry.at("path").get<std::string>());
            result[profile_detail::utf8(file.wstring())]=profile_detail::hash(file);
        }
    }
    return result;
}
struct NativeScene {
    LibraryManager& library;
    ProbeState scene;
    explicit NativeScene(LibraryManager& value):library(value) { initializeSceneIdentity(scene); }
    void invoke(Json command) {
        command["sceneId"]=scene.sceneId;command["expectedGeneration"]=scene.generation;
        auto result=library.execute(command,scene,{});
        report["operations"].push_back({{"request",command},{"hresult",static_cast<std::int32_t>(result.code)},
            {"status",result.status},{"errorCode",result.errorCode},{"message",profile_detail::utf8(result.message)},
            {"diagnostics",result.diagnostics},{"conflicts",result.conflicts}});
        succeeded(result.code,"actual native source/control operation failed; see isolated operation report");
        if (result.scene) { scene=std::move(*result.scene);++scene.generation; }
    }
    void set(const std::string& instance,const char* control,bool value) {
        invoke({{"action","userEdit.set"},{"instanceId",instance},{"controlId",control},{"value",value}});
    }
    void allowLeftClickForDragControl(ObjectId runtimeId) {
        const auto object=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& value) {
            return value.id==runtimeId;
        });
        check(object!=scene.objects.end() && !object->transform.dragAllowed,
            "the isolated drag control starts with drag permission disabled");
        // The actual dragAllowed setter requires leftClickAllowed. Only the
        // working scene in this fixture gets the prerequisite.
        object->transform.leftClickAllowed=true;
    }
};
bool poseEqual(const Object& a,const Object& b) {
    return std::abs(a.x-b.x)<1e-7 && std::abs(a.y-b.y)<1e-7 && std::abs(a.scale-b.scale)<1e-7 &&
        std::abs(a.rotation-b.rotation)<1e-7;
}
bool flagsEqual(const Object& a,const Object& b) {
    return a.leftClickAllowed==b.leftClickAllowed && a.dragAllowed==b.dragAllowed &&
        a.rightClickAllowed==b.rightClickAllowed && a.hoverEnabled==b.hoverEnabled &&
        a.dragEnabled==b.dragEnabled && a.dragSnapAlways==b.dragSnapAlways;
}
struct LiveScene {
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    std::map<ObjectId,std::size_t> indices;
    Json elements;
    std::string instance;
    SceneCache cache;
    ScenePresentation presentation;
    Screen screen{{0,0,1920,1080},96};
    std::shared_ptr<const TransformMap> world;
    std::shared_ptr<const SlotPresentationView> slots;
    LiveScene(const ProbeState& scene,const std::string& asset,std::optional<ObjectId> activeDetail={}) {

        const auto metadata=Json::parse(scene.libraryMetadata);
        for (const auto& value:metadata.at("instances")) if (value.at("assetId")==asset) {
            elements=value.at("elements");instance=value.at("id").get<std::string>();break;
        }
        check(!elements.is_null(),"native source workspace exposes its stable/runtime mapping");
        const auto details=detail_scene::readRegistry(scene);
        const auto active=activeDetail?id(*activeDetail):ObjectId{};
        check(!active || details.isContent(active),"the test activates an existing native detail scene");
        cache.setDetailSceneDisplay({details.root,details.backdrop,active});
        std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
        for (const auto& value:scene.objects) {
            auto object=restoreObject(value);
            check(graph.add(object.id),"actual imported object IDs remain unique");
            indices.emplace(object.id,objects.size());
            if (object.basic.image && !object.basic.image->path.empty()) {
                auto& image=images[object.basic.image->path];
                if (!image) image=readImageAsset(Path(object.basic.image->path),{});
                check(bool(image),"WIC decodes actual source image without a renderer");
                object.basic.image->image=image;
            }
            if (object.basic.text) {
                std::wstring error;succeeded(prepareObjectText(object,error,false),"prepare source text on CPU");
            }
            objects.push_back(std::move(object));
        }
        for (const auto& edge:scene.links) check(graph.connect(edge.parent,edge.child),"actual native source graph restores");
        check(resolveChildSizes(objects,graph),"source text/ChildSize settles without rendering");
        const auto now=ScenePresentation::Clock::now();
        world=cache.displayedWorld(objects,graph,screen);check(bool(world),"actual source world is valid");
        cache.geometries(objects,graph,screen);cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},now);
        presentation.advance(now+std::chrono::seconds(30));
        presentation.synchronize(objects,graph,cache,*world,{},now+std::chrono::seconds(30));
        presentation.order(objects,*world,cache.orderRevision());
        slots=cache.slotPresentation(objects,graph);
    }
    ObjectId id(ObjectId stable) const { return elements.at(std::to_string(stable)).get<ObjectId>(); }
    SceneObject& at(ObjectId stable) { return objects.at(indices.at(id(stable))); }
    const SceneObject& at(ObjectId stable) const { return objects.at(indices.at(id(stable))); }
    Point point(ObjectId stable) const {
        const auto runtime=id(stable);const auto index=indices.at(runtime);
        const auto display=presentation.transform(index,world->at(runtime));
        return screen.toPixels({display.x,display.y},display.monitorId);
    }
    Point aliasPoint(ObjectId displayStable,ObjectId sourceSlotStable,ObjectId itemStable) const {
        const auto display=id(displayStable),sourceSlot=id(sourceSlotStable),item=id(itemStable);
        const auto surface=presentation.transform(indices.at(display),world->at(display));
        const auto source=presentation.transform(indices.at(sourceSlot),world->at(sourceSlot));
        const auto content=presentation.transform(indices.at(item),world->at(item));
        const auto pose=linkedItemSurfaceDisplay(surface,source,content,slots->itemScale(display));
        return screen.toPixels({pose.x,pose.y},pose.monitorId);
    }
    std::optional<InputSystem::PresentedHit> pick(Point where,InteractionMode mode=InteractionMode::Edit,
        const UserEditBindingPlan* bindings=nullptr) {
        const PointerSelectionContext selection{};
        const auto movable=[&](const InputSystem::PresentedHit& candidate) {
            const auto target=drag(candidate,mode);
            if (bindings && !userEditObjectExposed(*bindings,objects[candidate.target])) return false;
            if (bindings && target.kind==DragKind::ItemTransfer &&
                !slotItemEditExposure(objects[indices.at(target.object)])) return false;
            return target.kind!=DragKind::None;
        };
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),where,
            PointerTarget::Drag,nullptr,*slots,false,false,movable,std::nullopt,nullptr,&selection);
    }
    DragTarget drag(const InputSystem::PresentedHit& hit,InteractionMode mode=InteractionMode::Edit) const {
        const auto target=objects[hit.target].id;
        const auto display=objects[hit.owner].id;
        return resolveDragTarget(objects,graph,indices,target,DragContext{mode,false,false},display,slots->sourceSlot(target));
    }
    ItemDragState origin(ObjectId itemStable) const {
        ItemDragState result;result.item=id(itemStable);result.parent=graph.parent(result.item);
        result.slot=activeItemSlot(objects,graph,indices,result.item);result.inputSurface=result.slot;
        result.local=objects.at(indices.at(result.item)).object;result.world=world->at(result.item);
        result.members.insert(result.item);return result;
    }
    void checkDrop(ObjectId itemStable,ObjectId destinationStable,ObjectId expectedSlotStable) {
        const auto dragging=origin(itemStable);
        ItemManager manager;manager.beginDrag(dragging);
        const auto where=point(destinationStable);
        const auto foreground=InputSystem::hitItemDropForeground(objects,graph,cache,presentation,screen,world.get(),where,
            &dragging.members,*slots);
        check(foreground && objects[foreground->owner].id==id(destinationStable),
            "actual fixed Slot remains the foreground drop surface");
        const auto drop=test::itemDropAtBody(manager,where,where,objects,graph,cache,presentation,screen,*world,
            foreground?std::optional(foreground->owner):std::nullopt,*slots);
        check(drop && drop->surface==id(destinationStable) && drop->object==id(expectedSlotStable),
            "fixed Slot receives Item drop independently of its own movement permission");
    }
};
void checkEditorItemFields(const NativeScene& native,const UserEditBindingPlan& bindings,const LiveScene& live,
    ObjectId itemStable,ObjectId displaySlotStable,ObjectId sourceSlotStable) {
    const auto snapshot=SceneSnapshot::fromState(native.scene);
    const auto raw=objectEditorModel(bindings,*snapshot,{live.id(itemStable)});
    const auto proxy=objectEditorModel(bindings,*snapshot,{live.id(displaySlotStable)});
    const bool linked=displaySlotStable!=sourceSlotStable;
    const auto source=linked?objectEditorModel(bindings,*snapshot,{live.id(sourceSlotStable)}):proxy;
    check(proxy.contains("contentSlotId") && stateUnsigned(proxy.at("contentSlotId"))==live.id(sourceSlotStable) &&
        proxy.contains("itemId") && stateUnsigned(proxy.at("itemId"))==live.id(itemStable),
        "actual Slot editor proxy resolves the declared content Slot and actual Item");
    const auto scoped=proxy.value("slotEditor",false);
    const auto sourceScoped=source.value("slotEditor",false);
    if (sourceScoped) check(raw.at("emptyView")=="readOnly" && raw.at("rows").empty(),
        "the owning Slot determines whether the raw Item can open an editor");
    else check(!raw.at("rows").empty() && raw.at("rows")==source.at("rows"),
        "an unscoped Item and its owning Slot expose the same fields");
    for (const auto field:{"image.path","image.offsetX","image.offsetY","image.scale","item.name","click.target"}) {
        const auto& rows=proxy.at("rows");
        const auto found=std::ranges::find_if(rows,[&](const Json& row) {
            return row.at("field")==field && (!scoped || row.value("target",std::string{})=="item");
        });
        check(found!=rows.end(),"actual Item component control remains editable through its Slot");
        if (linked) {
            const auto& sourceRows=source.at("rows");
            const auto owner=std::ranges::find_if(sourceRows,[&](const Json& row) {
                return row.at("field")==field && (!sourceScoped || row.value("target",std::string{})=="item");
            });
            check(owner!=sourceRows.end() && owner->at("targets")==found->at("targets") &&
                owner->at("value")==found->at("value"),
                "the linked Slot and owning Slot use the same Item control and value");
        }
    }
}
void checkTransferPlans(LiveScene& live,ObjectId firstSlot,ObjectId firstItem,ObjectId nextSlot,ObjectId nextItem) {
    const auto originalGraph=live.graph.links();const auto originalItem=live.at(firstItem).object;
    const auto otherItem=live.at(nextItem).object;
    const auto origin=live.origin(firstItem);
    const auto swap=ItemManager::planItemTransfer(live.objects,live.graph,live.indices,*live.world,origin,live.id(nextSlot),origin.world);
    check(swap && swap->graph.parent(origin.item)==live.id(nextSlot) &&
        swap->graph.parent(live.id(nextItem))==live.id(firstSlot) && swap->displaced==live.id(nextItem),
        "actual source occupied-slot swap plans the original two Item identities");
    check(poseEqual(swap->incoming,originalItem) && flagsEqual(swap->incoming,originalItem) && swap->outgoing &&
        poseEqual(*swap->outgoing,otherItem) && flagsEqual(*swap->outgoing,otherItem),
        "actual Item swap preserves both local poses and input preferences");
    const auto detached=ItemManager::planItemTransfer(live.objects,live.graph,live.indices,*live.world,origin,std::nullopt,origin.world);
    check(detached && !detached->graph.parent(origin.item) && poseEqual(detached->incoming,origin.world),
        "actual slotted Item can detach to its current world pose");
    check(detached->incoming.leftClickAllowed && detached->incoming.dragAllowed &&
        detached->incoming.rightClickAllowed && detached->incoming.dragEnabled,
        "detachment retains the existing external-Item input transition policy");
    check(live.graph.links()==originalGraph && flagsEqual(live.at(firstItem).object,originalItem),
        "transfer planning does not mutate the imported source graph or Item preferences");
    auto freeObjects=live.objects;auto freeGraph=detached->graph;
    freeObjects[live.indices.at(origin.item)].object=detached->incoming;
    TransformMap local;
    for (const auto& object:freeObjects) local.emplace(object.id,sceneLocalTransform(object));
    const auto freeWorld=resolveTransforms(freeGraph,local);check(bool(freeWorld),"detached scene has valid transforms");
    check(!resolveDragTarget(freeObjects,freeGraph,live.indices,live.id(firstSlot),
        DragContext{InteractionMode::Edit,false,false}).object,
        "vacant managed Slot never becomes a movement handle");
    ItemDragState returning;returning.item=origin.item;returning.local=detached->incoming;
    returning.world=freeWorld->at(origin.item);
    returning.target=returning.targetSurface=live.id(firstSlot);
    returning.fit=ItemManager::fitSlotDrop(freeObjects.at(live.indices.at(returning.item)),*freeWorld,
        returning,*returning.targetSurface,live.slots->itemScale(*returning.targetSurface));
    const auto returned=ItemManager::planItemTransfer(freeObjects,freeGraph,live.indices,*freeWorld,returning,live.id(firstSlot),returning.world);
    check(returning.fit && returned && returned->graph.parent(origin.item)==live.id(firstSlot) &&
        poseEqual(returned->incoming,returning.fit->apply(returning.local)) && flagsEqual(returned->incoming,returning.local),
        "return to the vacant actual Slot preserves Item identity and flags and uses the fitted pose");
}
void testHotbar(NativeScene& native,const std::string& asset,bool block) {
    const ObjectId group=block?3:45,firstSlot=block?4:44,firstItem=block?5:46;
    const ObjectId nextSlot=block?10:47,nextItem=block?38:48;
    LiveScene live(native.scene,asset);
    check(live.at(group).object.dragAllowed && !live.at(firstItem).object.dragAllowed &&
        !live.at(firstItem).object.leftClickAllowed && !live.at(firstItem).object.rightClickAllowed &&
        live.at(firstItem).object.dragEnabled && live.at(firstSlot).object.leftClickAllowed &&
        live.at(firstSlot).object.dragAllowed && !live.at(firstSlot).object.dragEnabled,
        "actual Item permits movement through the Slot's pointer permissions");
    const auto point=live.point(firstItem);
    const auto receiver=InputSystem::hitPresentedTarget(live.objects,live.graph,live.cache,live.presentation,
        live.screen,live.world.get(),point,PointerTarget::Drag,nullptr,*live.slots);
    check(receiver && live.objects[receiver->target].id==live.id(firstSlot) &&
        live.objects[receiver->owner].id==live.id(firstSlot) &&
        live.objects[receiver->physical].id==live.id(firstItem),
        "the Slot owns input on the real Item's displayed surface");
    check(live.at(group).object.dragEnabled==block,"the stock hotbar retains its authored movement preference");
    live.at(group).object.dragEnabled=true;
    const auto movement=live.drag(*receiver);
    check(movement.kind==DragKind::Object && movement.object==live.id(group),
        "the real Slot receiver moves its grid when the grid is enabled");
    check(live.drag(*receiver,InteractionMode::Normal).kind==DragKind::None,
        "the enabled group does not add movement in normal mode");
    live.at(group).object.dragEnabled=false;
    const auto picked=live.pick(point);
    check(picked && live.objects[picked->target].id==live.id(firstSlot),
        "the transfer gesture starts at the occupied Slot receiver");
    const auto transfer=live.drag(*picked);
    check(transfer.kind==DragKind::ItemTransfer && transfer.object==live.id(firstItem),
        "one drag after actual default picking starts actual Item transfer");
    const auto bindings=native.library.compileUserEditBindings(native.scene);
    check(bool(bindings) && userEditObjectExposed(*bindings,live.at(firstItem)) &&
        userEditObjectExposed(*bindings,live.at(firstSlot)),
        "actual native edit bindings expose the source Item and its displayed Slot");
    const auto stockSnapshot=SceneSnapshot::fromState(native.scene);
    const auto root=objectEditorModel(*bindings,*stockSnapshot,{live.id(group)});
    const auto* stockGroup=live.at(group).slotGroup();
    if (block) {
        check(stockGroup && stockGroup->fixedCells && !stockGroup->publicPrefab && root.at("emptyView")!="readOnly" &&
            !root.contains("objectGroupPrefab") && root.at("rows").empty() && !root.at("canReorder").get<bool>(),
            "the Block hotbar is a selectable fixed group with a separate transform editor");
        check(objectEditorField(*bindings,*stockSnapshot,{live.id(group)},"objectGroup.countX",{}).is_null(),
            "the fixed Block group does not expose a count editor");
    } else {
        check(stockGroup && !stockGroup->fixedCells && stockGroup->publicPrefab && root.at("emptyView")!="readOnly" &&
            root.contains("objectGroupPrefab") && !root.at("canReorder").get<bool>() &&
            std::ranges::any_of(root.at("rows"),[](const auto& row){return row.at("field")=="objectGroup.countX";}),
            "the Sponge hotbar exposes the public Slot group and its count control");
    }
    check(objectEditorField(*bindings,*stockSnapshot,{live.id(group)},"click.target",{}).is_null(),
        "the group root does not directly expose an occupant's launch target");
    if (!block) {
        const auto& policy=*bindings->editModePolicies.at(live.instance);
        unsigned imageRecipes{};
        for (const auto& prefab:policy.declaration.prefabs) {
            if (!prefab.image) continue;
            ++imageRecipes;
            const auto* path=policy.managedImagePath(prefab);
            check(path && std::filesystem::is_regular_file(profile_detail::ioPath(Path(*path))),
                "the native menu resolves each Sponge prefab image to its installed resource");
            const auto prepared=edit_mode::instantiatePrefab(prefab,0,*path,true,policy.galleryDefaults.get());
            check(prepared.basic.image && prepared.basic.image->path==*path,
                "the installed Sponge image matches the approved prefab resource path");
        }
        check(imageRecipes>0,"the Sponge fixture exercises the declared image prefab recipes");
    }
    const auto editPicked=live.pick(live.point(firstItem),InteractionMode::Edit,bindings.get());
    check(editPicked && live.objects[editPicked->target].id==live.id(firstSlot) &&
        live.drag(*editPicked,InteractionMode::Edit).kind==DragKind::ItemTransfer &&
        live.drag(*editPicked,InteractionMode::Edit).object==live.id(firstItem),
        "one actual Edit-mode pick passes native exposure filtering and starts Item transfer");
    checkEditorItemFields(native,*bindings,live,firstItem,firstSlot,firstSlot);
    if (block) {
        check(live.at(13).basic.clickAction && live.at(13).basic.clickAction->type==LaunchType::DetailScene &&
            live.at(13).basic.clickAction->path==L"인벤토리" &&
            live.at(13).basic.editExposure && !slotItemEditExposure(live.at(13)) &&
            !userEditObjectExposed(*bindings,live.at(13)),
            "the migrated disabled marker denies direct and Slot-content editing of the excluded Item");
        const auto snapshot=SceneSnapshot::fromState(native.scene);
        check(objectEditorModel(*bindings,*snapshot,{live.id(13)}).at("rows").empty() &&
            !live.pick(live.point(13),InteractionMode::Edit,bindings.get()),
            "explicitly excluded actual Item cannot bypass Edit drag or expose a raw editor");
    }
    live.checkDrop(firstItem,nextSlot,nextSlot);
    checkTransferPlans(live,firstSlot,firstItem,nextSlot,nextItem);
    if (block) {
        native.set(live.instance,"element-hotbar-3-draggable",false);
        LiveScene locked(native.scene,asset);
        check(!locked.at(group).object.dragEnabled && locked.at(group).object.leftClickAllowed &&
            locked.at(group).object.dragAllowed,
            "the public control changes movement mode independently of group input permissions");
        const auto itemPick=locked.pick(locked.point(firstItem));
        check(itemPick && locked.drag(*itemPick).kind==DragKind::ItemTransfer &&
            locked.drag(*itemPick).object==locked.id(firstItem) &&
            flagsEqual(locked.at(firstItem).object,live.at(firstItem).object),
            "the real Slot offers the original Item when group movement is switched off");
        native.set(live.instance,"element-hotbar-3-draggable",true);
        LiveScene enabled(native.scene,asset);
        const auto groupPick=enabled.pick(enabled.point(firstItem));
        check(enabled.at(group).object.dragEnabled && groupPick &&
            enabled.objects[groupPick->target].id==enabled.id(firstSlot) &&
            enabled.drag(*groupPick).kind==DragKind::Object && enabled.drag(*groupPick).object==enabled.id(group),
            "the public control moves the actual group through its existing Slot input surface");
    }
}
void testBlockInventory(NativeScene& native,const std::string& asset) {
    LiveScene closed(native.scene,asset);
    const auto details=detail_scene::readRegistry(native.scene);
    const auto inventoryRoot=closed.id(77);
    check(details.contents==std::vector<ObjectId>{inventoryRoot} && closed.at(77).object.active &&
        closed.cache.detailSceneSuppressed(closed.indices.at(closed.id(81))),
        "the authored inventory stays active and its content is hidden by the closed detail scene");
    const auto& opener=closed.at(13).basic.clickAction;
    check(opener && opener->type==LaunchType::DetailScene && opener->path==L"인벤토리" && opener->shellId.empty(),
        "the original inventory opener launches the named detail scene");
    LiveScene inventory(native.scene,asset,77);
    check(!inventory.cache.detailSceneSuppressed(inventory.indices.at(inventory.id(81))),
        "opening the inventory exposes its native display Slots");
    check(!inventory.at(77).object.dragAllowed && inventory.at(77).object.dragEnabled &&
        !inventory.at(79).object.dragAllowed && !inventory.at(80).object.dragAllowed && !inventory.at(411).object.dragAllowed,
        "actual inventory ancestors are not locked drag blockers");
    check(inventory.slots->sourceSlot(inventory.id(81))==inventory.id(4),
        "actual enabled inventory presentation aliases the expected source Slot");
    const auto point=inventory.aliasPoint(81,4,5);
    const auto alias=InputSystem::hitPresentedTarget(inventory.objects,inventory.graph,inventory.cache,
        inventory.presentation,inventory.screen,inventory.world.get(),point,PointerTarget::Drag,nullptr,*inventory.slots);
    check(alias && inventory.objects[alias->target].id==inventory.id(81) &&
        inventory.objects[alias->owner].id==inventory.id(81) && inventory.objects[alias->physical].id==inventory.id(81),
        "the linked Item is hit on the real display Slot's surface and input receiver");
    const auto bindings=native.library.compileUserEditBindings(native.scene);
    check(bool(bindings) && userEditObjectExposed(*bindings,inventory.at(81)) &&
        userEditObjectExposed(*bindings,inventory.at(4)) && userEditObjectExposed(*bindings,inventory.at(5)),
        "native edit bindings expose alias display Slot, source Slot and actual source Item");
    // As in the hotbar case, the stock group opts into container movement.
    // Allow Item transfer only in the fixture's native working copy.
    inventory.at(3).object.dragEnabled=false;
    const auto editAlias=inventory.pick(point,InteractionMode::Edit,bindings.get());
    check(editAlias && inventory.objects[editAlias->target].id==inventory.id(81) &&
        inventory.objects[editAlias->owner].id==inventory.id(81) &&
        inventory.drag(*editAlias,InteractionMode::Edit).kind==DragKind::ItemTransfer &&
        inventory.drag(*editAlias,InteractionMode::Edit).object==inventory.id(5),
        "actual Edit alias passes native exposure filtering while retaining source Item identity");
    checkEditorItemFields(native,*bindings,inventory,5,81,4);
    check(!inventory.pick(inventory.point(412)),"empty fixed inventory Slot does not become a drag target");
    inventory.checkDrop(5,412,412);inventory.checkDrop(38,81,4);
    native.allowLeftClickForDragControl(inventory.id(77));
    native.set(inventory.instance,"element-inventory-77-draggable",true);
    LiveScene moving(native.scene,asset,77);
    check(moving.at(77).object.dragAllowed && moving.at(77).object.dragEnabled &&
        resolveDragTarget(moving.objects,moving.graph,moving.indices,moving.id(77),
            DragContext{InteractionMode::Edit,false,false}).kind==DragKind::Object,
        "existing inventory movement control enables its actual root through native userEdit");
    native.set(moving.instance,"element-inventory-77-draggable",false);
    native.set(moving.instance,"inventory-hotbar-link",false);
    LiveScene unlinked(native.scene,asset,77);
    check(!unlinked.at(77).object.dragAllowed && unlinked.at(77).object.dragEnabled &&
        !unlinked.slots->sourceSlot(unlinked.id(81)) && !unlinked.pick(unlinked.point(81)),
        "native link-off leaves an empty fixed display Slot with the root locked");
}
void testExposure(NativeScene& native,const std::string& asset,bool block) {
    const auto metadata=Json::parse(native.scene.libraryMetadata);
    const auto& instances=metadata.at("instances");
    const auto instance=std::find_if(instances.begin(),instances.end(),[&](const Json& current) {
        return current.at("assetId")==asset;
    });
    check(instance!=instances.end(),"verified workspace contains the intended asset instance");
    const auto runtime=[&](ObjectId stable) {
        return instance->at("elements").at(std::to_string(stable)).get<ObjectId>();
    };
    const auto plan=native.library.compileUserEditBindings(native.scene);
    const auto snapshot=SceneSnapshot::fromState(native.scene);
    const auto* slot=snapshot->object(runtime(block?4:44));
    const auto* item=snapshot->object(runtime(block?5:46));
    check(slot && item && userEditObjectExposed(*plan,*slot) && userEditObjectExposed(*plan,*item),
        "migrated Slot and Item are exposed by current workspace ownership and their markers");
    if (block) {
        const auto* display=snapshot->object(runtime(81));
        const auto* excluded=snapshot->object(runtime(13));
        check(display && userEditObjectExposed(*plan,*display),"linked display Slot retains its exposure");
        check(excluded && excluded->basic.editExposure && !slotItemEditExposure(*excluded) &&
            !userEditObjectExposed(*plan,*excluded),"disabled marker blocks raw and Slot-content editing");
        check(objectEditorModel(*plan,*snapshot,{excluded->id}).at("rows").empty(),
            "disabled Item cannot produce a raw Object Editor row");
    }
}

Path compileCurrentAssetSource(NativeScene& native,const Path& repository,const Path& isolated,
    std::wstring_view assetName) {
    const auto source=repository/L"content/assets"/assetName/L"revisions/r1.dev.40";
    const auto staged=isolated/(std::wstring(assetName)+L"-source");
    const auto compiled=isolated/(std::wstring(assetName)+L"-compiled");
    std::filesystem::copy(profile_detail::ioPath(source),profile_detail::ioPath(staged),
        std::filesystem::copy_options::recursive);
    const auto manifestPath=staged/L"manifest.json";
    auto manifest=readJson(manifestPath);
    if (auto layout=manifest.find("objectEditorLayouts");layout!=manifest.end()) {
        const auto layoutPath=staged/profile_detail::path(layout->at("path").get<std::string>());
        const auto canonical=readJson(layoutPath).dump();
        std::ofstream output(profile_detail::ioPath(layoutPath),std::ios::binary|std::ios::trunc);
        output.write(canonical.data(),static_cast<std::streamsize>(canonical.size()));
        output.close();
        check(bool(output),"materialize canonical editor layout in the isolated source");
        (*layout)["sha256"]=profile_detail::hash(layoutPath);
        std::ofstream outputManifest(profile_detail::ioPath(manifestPath),std::ios::binary|std::ios::trunc);
        outputManifest<<manifest.dump(2);
        outputManifest.close();
        check(bool(outputManifest),"write layout pin only in the isolated manifest");
    }
    Json scripts=Json::array();
    for (const auto& item:manifest.at("scripts")) {
        const auto path=item.at("path").get<std::string>();
        scripts.push_back({{"path",path},{"sha256",profile_detail::hash(staged/profile_detail::path(path))}});
    }
    native.invoke({{"action","asset.recompileSource"},{"path",profile_detail::utf8(staged.wstring())},
        {"output",profile_detail::utf8(compiled.wstring())},{"expectedScripts",std::move(scripts)},
        {"expectedManifestSha256",profile_detail::hash(manifestPath)}});
    return compiled;
}
void checkEjectedItemAttachmentAuthority(NativeScene& native,const std::string& asset,bool storedAuthoredOrigin=false,
    bool legacySiblingOrigin=false) {
    auto initial=native.scene;
    const LiveScene occupied(initial,asset);
    const auto slot=occupied.id(44),item=occupied.id(46);
    auto initialBindings=native.library.compileUserEditBindings(initial);
    auto origins=edit_mode::readSceneEdits(initial.libraryMetadata);
    const auto authored=initialBindings->editModeSources.at(item);
    if (storedAuthoredOrigin) origins.objects.insert_or_assign(item,authored);
    else origins.objects.erase(item);
    const auto sibling=occupied.id(48);
    if (legacySiblingOrigin) origins.objects.insert_or_assign(sibling,edit_mode::ObjectOrigin{
        authored.instanceId,{asset,authored.source.revision,"general-object-current"}});
    edit_mode::writeSceneEdits(initial,origins);
    initialBindings=native.library.compileUserEditBindings(initial);
    const auto& bindings=*initialBindings;
    if (legacySiblingOrigin)
        check(bindings.editModeOwners.at(sibling)==authored.instanceId && !bindings.editModeSources.contains(sibling),
            "an unchanged authored sibling can retain an old alias without an exact prefab definition");
    const auto before=SceneSnapshot::fromState(initial);
    edit_mode::SceneScope scope{native.scene.sceneId,bindings.editModeOwners,{},bindings.editWorkspaceMembers};
    for (const auto& object:initial.objects)
        if (scope.members.contains(object.id) && directEditExposure(object)) scope.exposed.insert(object.id);
    auto released=edit_mode::ejectSlotItem(initial,scope,bindings,slot,item,occupied.world->at(slot),
        occupied.world->at(item),occupied.slots->itemScale(slot),occupied.screen);
    check(SUCCEEDED(released.code) && released.candidate.has_value(),"eject the actual Sponge hotbar Item into the default scene");
    released.candidate->generation=initial.generation+1;
    const LiveScene outside(*released.candidate,asset);
    const auto outsideSnapshot=SceneSnapshot::fromState(*released.candidate);
    const auto outsideBindings=native.library.compileUserEditBindings(*released.candidate);
    const auto& source=outsideBindings->editModeSources.at(item);
    const auto& policy=*outsideBindings->editModePolicies.at(source.instanceId);
    const auto* launchRecipe=edit_mode::standaloneLaunchRecipe(policy.declaration);
    check(!outside.graph.parent(item) && directEditExposure(*outsideSnapshot->object(item)) &&
        launchRecipe && source.source.prefabId==launchRecipe->id &&
        !objectEditorModel(*outsideBindings,*outsideSnapshot,{item}).at("rows").empty(),
        "the ejected Item retains the verified standalone launch editor and its asset owner");
    const auto projected=projectPortableEditBindings(bindings,*before,*outsideSnapshot,*released.candidate);
    check(projected && projected->locallyProjected && projected->token!=bindings.token &&
        sameUserEditBindingAuthority(*projected,*outsideBindings) &&
        objectEditorModel(*projected,*outsideSnapshot,{item})==objectEditorModel(*outsideBindings,*outsideSnapshot,{item}),
        "ejection immediately projects the verified standalone editor and rotates its request token");

    auto undoState=initial;
    undoState.generation=outsideSnapshot->generation()+1;
    const auto undoSnapshot=SceneSnapshot::fromState(undoState);
    const auto undoBindings=native.library.compileUserEditBindings(undoState);
    const auto undoProjected=projectPortableEditBindings(*projected,*outsideSnapshot,*undoSnapshot,undoState);
    check(undoProjected && undoProjected->token!=projected->token && undoProjected->token!=bindings.token &&
        sameUserEditBindingAuthority(*undoProjected,*undoBindings) &&
        objectEditorModel(*undoProjected,*undoSnapshot,{slot})==objectEditorModel(*undoBindings,*undoSnapshot,{slot}),
        "undo immediately restores the verified stable Slot authority without reviving an old token");
    check(std::ranges::all_of(bindings.editorBindings,[&](const auto& row) {
        const auto& [key,binding]=row;
        return binding.portablePrefabRow || (projected->editorBindings.contains(key) && projected->editorBindings.at(key)==binding &&
            undoProjected->editorBindings.contains(key) && undoProjected->editorBindings.at(key)==binding);
    }),"stable controls and their resolved object targets survive the portable origin change");

    if (storedAuthoredOrigin) {
        auto altered=*released.candidate;
        auto alteredOrigins=edit_mode::readSceneEdits(altered.libraryMetadata);
        alteredOrigins.objects.at(item).instanceId="unverified-sponge-owner";
        edit_mode::writeSceneEdits(altered,alteredOrigins);
        check(!projectPortableEditBindings(bindings,*before,*SceneSnapshot::fromState(altered),altered),
            "changing the retained Item's owner cannot use the locally verified projection");
        altered=*released.candidate;
        auto metadata=Json::parse(altered.libraryMetadata);
        for (auto& instance:metadata.at("instances")) if (instance.at("id")==source.instanceId)
            instance["hash"]=std::string(64,'0');
        altered.libraryMetadata=metadata.dump();
        check(!projectPortableEditBindings(bindings,*before,*SceneSnapshot::fromState(altered),altered),
            "changing the exact source package pin cannot use the locally verified projection");
        const auto replaceContract=[&](ProbeState& state) {
            auto metadata=Json::parse(state.libraryMetadata);
            for (auto& instance:metadata.at("instances")) if (instance.at("id")==source.instanceId) {
                auto& capabilities=instance.at("contentContract").at("requirements").at("requiredCapabilities");
                capabilities.erase(capabilities.size()-1);
            }
            state.libraryMetadata=metadata.dump();
        };
        auto staleContract=initial;
        altered=*released.candidate;
        replaceContract(staleContract);
        replaceContract(altered);
        check(!projectPortableEditBindings(bindings,*SceneSnapshot::fromState(staleContract),
            *SceneSnapshot::fromState(altered),altered),"the same asset hash cannot reuse a different verified content contract");
        altered=*released.candidate;
        auto& other=*std::ranges::find(altered.objects,occupied.id(48),&SavedObject::id);
        if (other.basic.editExposure) other.basic.editExposure.reset();
        else other.basic.editExposure.emplace();
        check(!projectPortableEditBindings(bindings,*before,*SceneSnapshot::fromState(altered),altered),
            "an unrelated Item's exposure change cannot enter the one-Item projection");
    }

    auto returning=outside.origin(46);
    returning.target=returning.targetSurface=slot;
    returning.fit=ItemManager::fitSlotDrop(outside.at(46),*outside.world,returning,slot,outside.slots->itemScale(slot));
    const auto transfer=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,*outside.world,returning,slot,returning.world);
    check(returning.fit && transfer && !transfer->displaced && transfer->graph.parent(item)==slot,
        "reattach the same standalone Item through the normal empty-Slot transfer plan");
    auto attached=*released.candidate;
    attached.links.assign(transfer->graph.links().begin(),transfer->graph.links().end());
    auto& attachedItem=*std::ranges::find(attached.objects,item,&SavedObject::id);
    auto& attachedSlot=*std::ranges::find(attached.objects,slot,&SavedObject::id);
    attachedItem.transform=transfer->incoming;
    for (const auto& [id,display]:transfer->display)
        applyParentDisplay(std::ranges::find(attached.objects,id,&SavedObject::id)->transform,display);
    initializeSlotItemLink(attachedSlot,attachedItem);
    succeeded(validateSceneContent(attached),"validate the reattached Item pose and Slot link");

    const auto attachedSnapshot=SceneSnapshot::fromState(attached);
    const auto verified=native.library.compileUserEditBindings(attached);
    check(outsideBindings->token==verified->token && sameUserEditBindingAuthority(*outsideBindings,*verified),
        "reattachment preserves the exact verified launch Item binding authority");
    const auto immediate=objectEditorModel(*outsideBindings,*attachedSnapshot,{slot});
    const auto rebuilt=objectEditorModel(*verified,*attachedSnapshot,{slot});
    check(immediate==rebuilt && stateUnsigned(immediate.at("itemId"))==item && !immediate.at("rows").empty(),
        "the previously verified bindings immediately project the same Slot editor with the attached Item");
}

void testInstalledHotbarBindingAuthority(const Path& repository,const Path& isolated) {
    LibraryManager library(isolated/L"installed-hotbar");
    NativeScene installed(library);
    const auto root=repository/L"content/assets/sponge-hud/revisions/r1.dev.40";
    const auto asset=readJson(root/L"manifest.json").at("assetId").get<std::string>();
    installed.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(root.wstring())}});
    installed.invoke({{"action","asset.add"},{"id",asset}});
    checkEjectedItemAttachmentAuthority(installed,asset);
    checkEjectedItemAttachmentAuthority(installed,asset,true);
    installed.invoke({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
    check(!installed.library.compileUserEditBindings(installed.scene)->editorAuthoringInstance.empty(),
        "verify the exact Sponge definitions in its Studio authoring workspace");
    checkEjectedItemAttachmentAuthority(installed,asset,true);
    checkEjectedItemAttachmentAuthority(installed,asset,true,true);
}

void testForeignInertAliasAfterColdRead(const Path& repository,const Path& isolated) {
    const auto package=repository/L"content/assets/sponge-hud/revisions/r1.dev.40";
    const auto manifest=readJson(package/L"manifest.json");
    const auto asset=manifest.at("assetId").get<std::string>();
    const auto pin=manifest.at("hash").get<std::string>();
    const auto profile=isolated/L"profile";
    const auto stateFile=profile/L"probe-state.bin";
    ObjectId item{},sibling{},slot{};
    std::string firstOwner,secondOwner;
    edit_mode::ObjectOrigin inert;
    {
        LibraryManager library(profile);
        NativeScene native(library);
        native.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(package.wstring())}});
        native.invoke({{"action","asset.add"},{"id",asset}});
        native.invoke({{"action","asset.add"},{"id",asset}});
        const auto meta=Json::parse(native.scene.libraryMetadata);
        const auto& instances=meta.at("instances");
        check(instances.size()==2,"compose two actual installed instances");
        check(instances[0].at("hash")==pin && instances[1].at("hash")==pin,"both owners have the actual exact .40 pin");
        firstOwner=instances[0].at("id").get<std::string>();
        secondOwner=instances[1].at("id").get<std::string>();
        check(firstOwner!=secondOwner,"instance owners are distinct");
        item=stateUnsigned(instances[0].at("elements").at("46"));
        slot=stateUnsigned(instances[0].at("elements").at("44"));
        sibling=stateUnsigned(instances[1].at("elements").at("48"));
        inert={secondOwner,{asset,40,"general-object-current"}};
        auto origins=edit_mode::readSceneEdits(native.scene.libraryMetadata);
        origins.objects.insert_or_assign(item,library.compileUserEditBindings(native.scene)->editModeSources.at(item));
        origins.objects.insert_or_assign(sibling,inert);
        edit_mode::writeSceneEdits(native.scene,origins);
        succeeded(saveVerifiedProbeState(stateFile,native.scene),"native V62 save accepts and verifies the synthetic stored alias");
    }
    const auto reopened=loadProbeState(stateFile);
    succeeded(reopened.code,"cold native v62 reader reopens the two-instance scene");
    check(reopened.found && reopened.writable,"reopened scene is writable");
    const auto& initial=reopened.state;
    check(edit_mode::readSceneEdits(initial.libraryMetadata).objects.at(sibling)==inert,
        "the inert stored alias survives the verified writer and cold reader");
    const LiveScene live(initial,asset);
    check(live.instance==firstOwner && live.graph.parent(item)==slot,
        "the affected Slot and Item belong to the first exact instance");
    LibraryManager cold(profile);
    const auto bindings=cold.compileUserEditBindings(initial);
    check(bindings->editModeOwners.at(sibling)==secondOwner && !bindings->editModeSources.contains(sibling) &&
        !bindings->verifiedInstances.at(secondOwner)->definitions.contains({40,"general-object-current"}),
        "full compiler retains the second mapped owner and ignores the undefined prefab source");
    const auto& verifiedA=*bindings->verifiedInstances.at(firstOwner);
    const auto& verifiedB=*bindings->verifiedInstances.at(secondOwner);
    report["foreignAlias"]={{"assetId",asset},{"pin",pin},{"firstOwner",firstOwner},
        {"firstContract",verifiedA.packageContractHash},{"firstStableSlot",44},{"firstRuntimeSlot",slot},
        {"firstStableItem",46},{"firstRuntimeItem",item},{"secondOwner",secondOwner},
        {"secondContract",verifiedB.packageContractHash},{"secondStableItem",48},
        {"secondRuntimeItem",sibling},{"secondPrefabId",inert.source.prefabId},
        {"secondPrefabExactDefinition",false},{"serializedFormat","v62"}};
    const auto snapshot=SceneSnapshot::fromState(initial);
    edit_mode::SceneScope scope{initial.sceneId,bindings->editModeOwners,{},bindings->editWorkspaceMembers};
    for (const auto& object:initial.objects)
        if (scope.members.contains(object.id) && directEditExposure(object)) scope.exposed.insert(object.id);
    auto released=edit_mode::ejectSlotItem(initial,scope,*bindings,slot,item,live.world->at(slot),live.world->at(item),
        live.slots->itemScale(slot),live.screen);
    check(SUCCEEDED(released.code) && released.candidate,"actual first-instance ejection creates a native candidate");
    released.candidate->generation=initial.generation+1;
    check(edit_mode::readSceneEdits(released.candidate->libraryMetadata).objects.at(sibling)==inert,
        "ejecting the first Item preserves the second origin bytes");
    const auto after=SceneSnapshot::fromState(*released.candidate);
    const auto rebuilt=cold.compileUserEditBindings(*released.candidate);
    check(rebuilt->editModeOwners.at(item)==firstOwner && rebuilt->editModeOwners.at(sibling)==secondOwner &&
        !rebuilt->editModeSources.contains(sibling) &&
        !objectEditorModel(*rebuilt,*after,{item}).at("rows").empty(),
        "full compiler resolves the changed Item and keeps the second alias inert");
    const auto rejects=[&](ProbeState from,ProbeState to) {
        return !projectPortableEditBindings(*bindings,*SceneSnapshot::fromState(from),
            *SceneSnapshot::fromState(to),to);
    };
    const auto replaceBOrigin=[&](ProbeState& state,const edit_mode::ObjectOrigin& replacement) {
        auto edits=edit_mode::readSceneEdits(state.libraryMetadata);
        edits.objects.at(sibling)=replacement;
        edit_mode::writeSceneEdits(state,edits);
    };
    const auto requireRejectedOrigin=[&](const edit_mode::ObjectOrigin& origin,const char* message) {
        auto from=initial,to=*released.candidate;
        replaceBOrigin(from,origin);
        replaceBOrigin(to,origin);
        check(rejects(std::move(from),std::move(to)),message);
    };
    auto wrongOwner=inert;
    wrongOwner.instanceId=firstOwner;
    requireRejectedOrigin(wrongOwner,"B alias with the wrong owning instance cannot authorize projection");
    auto wrongAsset=inert;
    wrongAsset.source.assetId="different-asset";
    requireRejectedOrigin(wrongAsset,"B alias with the wrong owning asset cannot authorize projection");
    const auto& definitions=bindings->verifiedInstances.at(secondOwner)->definitions;
    const auto resolved=std::ranges::find_if(definitions,[](const auto& entry) {return entry.first.first==40;});
    check(resolved!=definitions.end(),"the B pin supplies a real resolvable definition for the negative control");
    auto known=inert;
    known.source.prefabId=resolved->first.second;
    requireRejectedOrigin(known,"a B origin with an exact definition cannot be treated as inert with a stale plan");
    auto changedB=*released.candidate;
    auto newB=inert;
    newB.source.prefabId="other-unresolved-alias";
    replaceBOrigin(changedB,newB);
    check(rejects(initial,changedB),"a B origin that actually changes is outside a single-Item projection");
    const auto requireRejectedClaim=[&](auto change,const char* message) {
        auto from=initial,to=*released.candidate;
        for (auto* state:{&from,&to}) {
            auto meta=Json::parse(state->libraryMetadata);
            for (auto& instance:meta.at("instances"))
                if (instance.at("id")==secondOwner) change(instance);
            state->libraryMetadata=meta.dump();
        }
        check(rejects(std::move(from),std::move(to)),message);
    };
    requireRejectedClaim([](Json& instance){instance["hash"]=std::string(64,'0');},
        "B package pin still must match the verified plan");
    requireRejectedClaim([](Json& instance){
        auto& capabilities=instance.at("contentContract").at("requirements").at("requiredCapabilities");
        capabilities.erase(capabilities.size()-1);
    },"B content contract still must match the verified plan");
    requireRejectedClaim([](Json& instance){
        auto& elements=instance.at("elements");
        std::swap(elements.at("48"),elements.at("46"));
    },"B stable-to-runtime mapping still must match the verified plan");
    requireRejectedClaim([](Json& instance){
        auto& elements=instance.at("elements");
        std::swap(elements.at("44"),elements.at("46"));
    },"B mappings for other live objects still must match the verified plan");
    const auto projected=projectPortableEditBindings(*bindings,*snapshot,*after,*released.candidate);
    check(projected && projected->locallyProjected && projected->token!=bindings->token,
        "first-instance ejection immediately replaces its token with the foreign alias present");
    check(sameUserEditBindingAuthority(*projected,*rebuilt) &&
        objectEditorModel(*projected,*after,{item})==objectEditorModel(*rebuilt,*after,{item}) &&
        !projected->editModeSources.contains(sibling),
        "local and full binding authority and Item rows agree with no new authority for the foreign alias");
    auto undo=initial;
    undo.generation=after->generation()+1;
    const auto undoSnapshot=SceneSnapshot::fromState(undo);
    const auto undoProjected=projectPortableEditBindings(*projected,*after,*undoSnapshot,undo);
    check(undoProjected && undoProjected->token!=projected->token && undoProjected->token!=bindings->token &&
        sameUserEditBindingAuthority(*undoProjected,*cold.compileUserEditBindings(undo)),
        "Undo restores authored bindings without reviving its token or resolving the foreign alias");
}

void testSpecialActions(const Path& repository,const Path& isolated) {
    const auto originals=sourceFiles(repository);
    LibraryManager library(isolated/L"action-profile");
    NativeScene native(library);
    const auto sponge=compileCurrentAssetSource(native,repository,isolated,L"sponge-hud");
    native.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(sponge.wstring())}});
    const auto asset=readJson(sponge/L"manifest.json").at("assetId");
    native.invoke({{"action","asset.add"},{"id",asset}});
    native.invoke({{"action","asset.add"},{"id",asset}});
    native.invoke({{"action","preset.save"},{"name","Same-instance special action fixture"}});
    const auto presetId=library.model().at("presets").at(0).at("id");
    native.invoke({{"action","preset.apply"},{"id",presetId}});

    const auto bindings=library.compileUserEditBindings(native.scene);
    check(bindings->editModePolicies.size()==2,"two independently verified Sponge instance policies were installed");
    checkEjectedItemAttachmentAuthority(native,asset.get<std::string>());
    const auto snapshot=SceneSnapshot::fromState(native.scene);
    const auto details=detail_scene::readRegistry(*snapshot);
    const auto names=detail_scene::orderedNames(details,*snapshot);
    check(names==std::vector<std::wstring>{L"더보기",L"더보기 (2)"},
        "the two authored More scenes receive distinct names in input order");
    const auto readTarget=[](const SavedObject* object) -> std::optional<std::wstring> {
        if (!object || !object->basic.clickAction || object->basic.clickAction->type!=LaunchType::DetailScene ||
            !object->basic.clickAction->shellId.empty()) return {};
        return object->basic.clickAction->path;
    };
    SceneEditSystem history;
    history.acceptInteractive(snapshot,{},0,false);
    std::vector<std::pair<ObjectId,ObjectId>> changes;
    for (const auto& [_,policy]:bindings->editModePolicies) {
        const auto group=policy->runtimeObjects.at(3);
        const auto item=policy->runtimeObjects.at(52),slot=policy->runtimeObjects.at(61);
        const auto* content=snapshot->object(group);
        const auto* button=snapshot->object(item);
        const auto* buttonSlot=snapshot->object(slot);
        const auto normalOpen=readTarget(button);
        check(button && !selectsDirectSlotItem(*button) && buttonSlot &&
            userEditObjectExposed(*bindings,*buttonSlot) && bindings->usesSlotEditor(slot) &&
            std::ranges::find(snapshot->header().links,ObjectLink{slot,item})!=snapshot->header().links.end(),
            "the More button uses its original Slot's standard editor");
        check(content && content->transform.active && details.isContent(group) && snapshot->object(details.backdrop) &&
            !policy->runtimeObjects.contains(4) && policy->declaration.specialActions.size()==1,
            "the old backdrop is replaced by the shared detail scene backdrop and keeps one declared opener");
        check(normalOpen && *normalOpen==content->name && detail_scene::findContent(details,*snapshot,*normalOpen)==group,
            "the ordinary button uses the exact assigned name of its own More scene");
        const auto open=detail_scene::launchValue(content->name);
        const auto buttonRow=objectEditorField(*bindings,*snapshot,{slot},"click.target","item");
        const auto detailSceneChoices=Json::array({"더보기","더보기 (2)"});
        const auto& moreAction=policy->declaration.specialActions.at(0);
        check(buttonRow.at("value")==open && !buttonRow.contains("specialActions") &&
            buttonRow.at("detailSceneNames")==detailSceneChoices && moreAction.id=="more.open" &&
            specialActionMenuSource(*policy,moreAction,item) && specialActionMenuSource(*policy,moreAction,slot),
            "the Slot editor exposes standard named scenes and both More menu surfaces remain available");

        const auto existing=history.acceptedSnapshot();
        const auto ordinarySlot=policy->runtimeObjects.at(44),ordinaryItem=policy->runtimeObjects.at(46);
        const auto row=objectEditorField(*bindings,*existing,{ordinarySlot},"click.target","item");
        check(row.at("detailSceneNames")==detailSceneChoices && !row.contains("specialActions"),
            "the existing Slot Item launch field exposes the standard named scene choices");
        for (const auto& invalid:{
            Json{{"type","specialAction"},{"actionId","more.close"}},
            Json{{"type","specialAction"},{"actionId","more.open"}},
            Json{{"type","specialAction"},{"actionId","more.open"},{"instanceId","other"}},
            Json{{"type","specialAction"},{"actionId","more.open"},{"path","hud-object://on/3"}},
            Json{{"type","object"},{"path","hud-object://on/3"}}
        }) check(FAILED(evaluateObjectEditorField(*bindings,*existing,row,invalid).code),
            "native launch fields reject closed or arbitrary internal targets");
        const auto patch=evaluateObjectEditorField(*bindings,*existing,row,open);
        check(SUCCEEDED(patch.code) && patch.objects.size()==1 && patch.objects.front().id==ordinaryItem,
            "the normal ObjectEditor edit path changes the selected Slot Item");
        const auto selected=readTarget(&patch.objects.front());
        check(selected && detail_scene::findContent(details,*existing,*selected)==group,
            "the chosen name targets the intended scene in each verified instance");
        const auto generation=existing->generation()+1;
        auto updated=existing->patch(patch.objects,patch.libraryMetadata,generation);
        if (!patch.instances.empty()) for (const auto& [id,options]:patch.instances)
            updated=updated->patchObjectsAndOptions({},id,options,generation);
        else if (patch.changesInstance)
            updated=updated->patchObjectsAndOptions({},patch.instanceId,patch.instance,generation);
        history.acceptInteractive(updated,{},generation);
        changes.emplace_back(ordinaryItem,group);
    }
    check(history.undoCount()==2,"one history entry is recorded per accepted launch edit");
    const auto undo=history.prepareSnapshotHistory(false);
    const auto last=changes.back().first;
    check(undo && undo->object(last)->basic.clickAction==snapshot->object(last)->basic.clickAction,
        "Undo restores the previously accepted launch value");
    history.complete(false);
    history.acceptInteractive(undo,{},0,false);
    const auto redo=history.prepareSnapshotHistory(true);
    const auto replayed=redo?readTarget(redo->object(last)):std::nullopt;
    check(replayed && detail_scene::findContent(detail_scene::readRegistry(*redo),*redo,*replayed)==changes.back().second,
        "Redo restores the original instance's scene name");

    const auto stateFile=isolated/L"다중 인스턴스 😶.bin";
    succeeded(saveProbeState(stateFile,redo->materialize()),"durably save special action selections");
    const auto loaded=loadProbeState(stateFile);
    succeeded(loaded.code,"read saved selections through the native codec");
    check(loaded.found,"the isolated scene file was reopened");
    const auto restored=SceneSnapshot::fromState(loaded.state);
    const auto restoredBindings=library.compileUserEditBindings(loaded.state);
    for (const auto& [item,group]:changes) {
        const auto restoredAction=readTarget(restored->object(item));
        check(restoredAction && detail_scene::findContent(detail_scene::readRegistry(*restored),*restored,*restoredAction)==group,
            "reopened scene keeps each independently resolved launch action");
        const auto* entry=restored->object(item);
        const auto owner=restoredBindings->editModeOwners.at(item);
        const auto& policy=*restoredBindings->editModePolicies.at(owner);
        const auto row=objectEditorField(*restoredBindings,*restored,{policy.runtimeObjects.at(44)},"click.target","item");
        check(entry && row.at("value")==detail_scene::launchValue(*restoredAction),
            "the reopened launch field still projects the exact saved name");
    }
    native.scene=loaded.state;
    native.invoke({{"action","preset.save"},{"name","Saved stable action fixture"}});
    const auto savedLibrary=library.model();
    const auto& presets=savedLibrary.at("presets");
    const auto saved=std::ranges::find_if(presets,[](const Json& preset) {
        return preset.at("name")=="Saved stable action fixture";
    });
    check(saved!=presets.end(),"the edited two-instance preset was saved");
    native.invoke({{"action","preset.apply"},{"id",saved->at("id")}});
    const auto applied=SceneSnapshot::fromState(native.scene);
    const auto appliedBindings=library.compileUserEditBindings(native.scene);
    check(appliedBindings->editModePolicies.size()==2,"saved preset restores two independent instance policies");
    for (const auto& [_,policy]:appliedBindings->editModePolicies) {
        const auto action=readTarget(applied->object(policy->runtimeObjects.at(46)));
        check(action && detail_scene::findContent(detail_scene::readRegistry(*applied),*applied,*action)==policy->runtimeObjects.at(3),
            "the public preset restores each launch action to its own newly mapped target");
    }

    LibraryManager hotbarLibrary(isolated/L"hotbar-profile");
    NativeScene hotbarScene(hotbarLibrary);
    const auto block=compileCurrentAssetSource(hotbarScene,repository,isolated,L"block-hud");
    for (const auto& current:{sponge,block}) {
        hotbarScene.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(current.wstring())}});
        const auto hotbarAsset=readJson(current/L"manifest.json").at("assetId").get<std::string>();
        hotbarScene.invoke({{"action","asset.openForEditing"},{"id",hotbarAsset},{"decision","discard"}});
        testHotbar(hotbarScene,hotbarAsset,current==block);
    }
    check(sourceFiles(repository)==originals,"only the isolated profiles and generated packages were written");
}

void run(const Path& repository,const Path& isolated,bool exposureOnly) {
    const auto originals=sourceFiles(repository);report["sourceFiles"]=originals;
    LibraryManager library(isolated/L"profile");NativeScene native(library);
    Json assets=Json::object();
    for (const auto name:{"clock-text","block-hud","sponge-hud"}) {
        const auto root=repository/L"content"/L"assets"/profile_detail::path(name)/L"revisions"/L"r1.dev.40";
        assets[name]=readJson(root/L"manifest.json");
        check(assets[name].at("devRevision")=="r1.dev.40","actual source revision remains fixed40");
        native.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(root.wstring())}});
    }
    for (const auto name:{"sponge-hud","block-hud"}) {
        const auto asset=assets[name].at("assetId").get<std::string>();
        native.invoke({{"action","asset.openForEditing"},{"id",asset},{"decision","discard"}});
        const bool block=std::string_view(name)=="block-hud";
        if (exposureOnly) testExposure(native,asset,block);
        else {
            testHotbar(native,asset,block);
            if (block) testBlockInventory(native,asset);
        }
    }
    if (!exposureOnly) testInstalledHotbarBindingAuthority(repository,isolated);
    if (exposureOnly) {
        LibraryManager presetLibrary(isolated/L"preset-profile");
        NativeScene presetScene(presetLibrary);
        const auto root=repository/L"content/assets/block-hud/revisions/r1.dev.40";
        const auto asset=assets["block-hud"].at("assetId").get<std::string>();
        presetScene.invoke({{"action","asset.importSource"},{"path",profile_detail::utf8(root.wstring())}});
        presetScene.invoke({{"action","asset.add"},{"id",asset}});
        presetScene.invoke({{"action","preset.save"},{"name","Block exposure fixture"}});
        const auto id=presetLibrary.model().at("presets").at(0).at("id").get<std::string>();
        presetScene.invoke({{"action","preset.apply"},{"id",id}});
        testExposure(presetScene,asset,true);
        auto unverified=presetScene.scene;
        auto metadata=Json::parse(unverified.libraryMetadata);
        metadata.at("instances").at(0).at("hash")=std::string(64,'0');
        unverified.libraryMetadata=metadata.dump();
        check(presetLibrary.compileUserEditBindings(unverified)->editWorkspaceMembers.empty(),
            "unverified instance identity grants no editable object ownership");
    }
    check(sourceFiles(repository)==originals,"isolated native imports and userEdit never save or change actual Git sources");
    report["passed"]=true;
}
}
int wmain(int argc,wchar_t** argv) {
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(initialized)) return 2;
    struct Com {~Com(){CoUninitialize();}} com;
    try {
        const bool exposureOnly=argc==4 && std::wstring_view(argv[3])==L"--edit-exposure-only";
        const bool hotbarActions=argc==4 && std::wstring_view(argv[3])==L"--hotbar-actions";
        const bool originAuthority=argc==4 && std::wstring_view(argv[3])==L"--slot-origin-authority";
        const bool foreignAlias=argc==4 && std::wstring_view(argv[3])==L"--foreign-inert-alias";
        check(argc==3 || exposureOnly || hotbarActions || originAuthority || foreignAlias,"pass repository root and a fresh isolated output root");
        const auto repository=Path(std::filesystem::canonical(Path(argv[1])));
        const auto isolated=Path(std::filesystem::weakly_canonical(std::filesystem::absolute(Path(argv[2]))));
        check(std::filesystem::exists(repository/L"contracts"/L"content"/L"source.json"),"fixture uses the actual HUD repository");
        check((profile_detail::within(repository/L"out",isolated) || profile_detail::within(repository/L".cache",isolated)) &&
            isolated!=repository/L"out" && isolated!=repository/L".cache" && !std::filesystem::exists(isolated),
            "fixture only writes a fresh descendant of the original Unicode workspace out/cache");
        std::filesystem::create_directories(profile_detail::ioPath(isolated));reportRoot=isolated;
        if (foreignAlias) {
            testForeignInertAliasAfterColdRead(repository,isolated);report["passed"]=true;writeReport();
            std::cout<<"PASS: cross-instance inert origin stays inert and first-item local authority matches full compile\n";
            return 0;
        }
        if (originAuthority) {
            testInstalledHotbarBindingAuthority(repository,isolated);report["passed"]=true;writeReport();
            std::cout<<"PASS: verified Slot Item authority after ejection, Undo and reattachment\n";
        } else if (hotbarActions) {
            testSpecialActions(repository,isolated);report["passed"]=true;writeReport();
            std::cout<<"PASS: native hotbars, same-instance launch edits, history and saved presets\n";
        } else {
            run(repository,isolated,exposureOnly);writeReport();
            std::cout<<(exposureOnly?"PASS: current asset and saved HUD pack exposure\n":
                "PASS: actual fixed40 Block/Sponge source picking, controls, alias and Item transfer\n");
        }
        return 0;
    } catch (HRESULT code) { report["passed"]=false;report["hresult"]=static_cast<std::int32_t>(code); }
      catch (const std::exception& error) { report["passed"]=false;report["error"]=error.what(); }
      catch (const std::wstring& error) { report["passed"]=false;report["error"]=profile_detail::utf8(error); }
      catch (...) { report["passed"]=false;report["error"]="unexpected source drag fixture failure"; }
    writeReport();std::cerr<<"FAIL: "<<report.dump()<<'\n';return 1;
}
