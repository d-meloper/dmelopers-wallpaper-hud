#include "native/domains/scene/item_manager.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>
#include <vector>

namespace {
using namespace hud;
int checks{},failures{};
void check(bool condition,const char* name) {
    ++checks;
    if (!condition) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; }
}
bool pose(const Object& value,double x,double y,double scale) {
    return std::abs(value.x-x)<1e-8 && std::abs(value.y-y)<1e-8 && std::abs(value.scale-scale)<1e-8;
}
struct Fixture {
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    std::map<ObjectId,std::size_t> indices;
    SceneObject& add(SceneObject object) {
        const auto id=object.id;
        if (!graph.add(id)) throw std::runtime_error("duplicate fixture ID");
        indices.emplace(id,objects.size()); objects.push_back(std::move(object));
        return objects.back();
    }
    SceneObject& at(ObjectId id) { return objects.at(indices.at(id)); }
    TransformMap world() const {
        TransformMap local;
        for (const auto& object:objects) local.emplace(object.id,sceneLocalTransform(object));
        const auto result=resolveTransforms(graph,local);
        if (!result) throw std::runtime_error("fixture transform failure");
        return *result;
    }
    ItemDragState origin(ObjectId id) {
        ItemDragState state;
        state.item=id;state.parent=graph.parent(id);state.slot=itemSlot(objects,graph,indices,id);
        state.local=at(id).object;state.world=world().at(id);
        return state;
    }
};
}

int main() {
    using namespace hud;
    Fixture fixture;
    fixture.add(SceneObject::createSlot(10)).object={100,100,2};
    fixture.add(SceneObject::createItem(11)).object={2,3,.6};
    fixture.add(SceneObject::createSlot(20)).object={600,400,.75};
    fixture.add(SceneObject::createItem(21)).object={-8,4,.9};
    fixture.at(11).name=L"First"; fixture.at(21).name=L"Second";
    fixture.at(11).basic.clickAction=LaunchAction{L"first.exe"};
    fixture.at(21).basic.clickAction=LaunchAction{L"second.exe"};
    fixture.at(11).basic.image->path=L"first.png";
    fixture.at(21).basic.image->path=L"second.png";
    fixture.graph.connect(10,11);fixture.graph.connect(20,21);
    const auto before=fixture.graph.links();
    const auto revision=fixture.graph.revision();
    const auto origin=fixture.origin(11);
    const auto plan=ItemManager::planItemTransfer(fixture.objects,fixture.graph,fixture.indices,fixture.world(),origin,20,origin.world);
    check(plan && fixture.graph.links()==before && fixture.graph.revision()==revision,
        "planning an occupied Slot exchange does not mutate the source graph");
    if (plan) {
        check(itemSlot(fixture.objects,plan->graph,fixture.indices,11)==20 &&
            itemSlot(fixture.objects,plan->graph,fixture.indices,21)==10 &&
            plan->displaced==21 && plan->selection==20,
            "exchange moves actual Item edges and selects destination Slot");
        check(pose(plan->incoming,2,3,.6) && plan->outgoing && pose(*plan->outgoing,-8,4,.9),
            "exchange retains each Item's local pose");
        check(fixture.at(11).name==L"First" && fixture.at(21).name==L"Second" &&
            fixture.at(11).basic.image->path==L"first.png" && fixture.at(21).basic.image->path==L"second.png" &&
            fixture.at(11).basic.clickAction->path==L"first.exe" && fixture.at(21).basic.clickAction->path==L"second.exe",
            "planning preserves Item identity and its own components");
    }
    Fixture empty;
    empty.add(SceneObject::createSlot(30)).object={10,20,1};
    empty.add(SceneObject::createItem(31)).object={4,-2,.8};
    empty.add(SceneObject::createSlot(32)).object={200,300,2};
    empty.graph.connect(30,31);
    const auto moved=empty.origin(31);
    const auto move=ItemManager::planItemTransfer(empty.objects,empty.graph,empty.indices,empty.world(),moved,32,moved.world);
    check(move && !move->displaced && !slotItem(empty.objects,move->graph,empty.indices,30) &&
        slotItem(empty.objects,move->graph,empty.indices,32)==31 && pose(move->incoming,0,0,.4),
        "empty Slot move centres a fitting Item and keeps its world size under the new parent");
    check(!ItemManager::planItemTransfer(empty.objects,empty.graph,empty.indices,empty.world(),moved,999,moved.world),
        "missing destination cannot produce a transfer plan");
    setObjectSize(empty.at(31),120,48);
    empty.at(31).object.scale=1.2;
    empty.at(31).object.rotation=180;
    empty.at(32).object.rotation=90;
    const auto large=empty.origin(31);
    const auto world=empty.world();
    ItemDropTarget emptySlot;
    emptySlot.object=emptySlot.surface=32;
    emptySlot.kind=ItemDropKind::EmptySlot;
    emptySlot.fit=ItemManager::fitSlotDrop(empty.at(31),world,large,emptySlot.surface,1.5);
    ItemManager drag;
    drag.beginDrag(large);
    drag.setPreview(emptySlot);
    const auto fitted=ItemManager::planItemTransfer(empty.objects,empty.graph,empty.indices,world,*drag.drag(),32,large.world);
    check(emptySlot.fit && fitted && fitted->incoming==emptySlot.fit->apply(large.local) &&
        pose(fitted->incoming,0,0,.32) && fitted->incoming.rotation==90 &&
        composeTransform(world.at(32),fitted->incoming).rotation==large.world.rotation &&
        fitted->incoming.width==120 && fitted->incoming.height==48,
        "the rotated Item shrinks by the same factor in the preview and accepted pose");
    check(drag.setPreview(std::nullopt) && !drag.drag()->fit && empty.at(31).object==large.local &&
        empty.graph.parent(31)==30,"leaving the Slot clears only the proposed pose");
    Fixture outside;
    outside.add(SceneObject::createItem(40)).object={300,200,1.2};
    outside.add(SceneObject::createSlot(41)).object={100,50,2};
    outside.add(SceneObject::createItem(42)).object={3,4,.7};
    outside.at(40).object.sortingLayer=SortingLayer::DesktopHighlight;
    outside.at(40).object.loadOrder=512;
    outside.at(41).object.sortingLayer=SortingLayer::Inventory;
    outside.at(42).object.sortingLayer=SortingLayer::Desktop;
    outside.at(42).object.loadOrder=768;
    setObjectSize(outside.at(42),90,45);
    outside.at(42).object.rotation=27;
    outside.graph.connect(41,42);
    const auto outsideOrigin=outside.origin(40);
    auto preview=outsideOrigin.world;preview.x=106;preview.y=58;
    const auto exchange=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,outside.world(),
        outsideOrigin,41,preview);
    check(exchange && itemSlot(outside.objects,exchange->graph,outside.indices,40)==41 &&
        !exchange->graph.parent(42) && exchange->displaced==42 && exchange->outgoing &&
        pose(exchange->incoming,0,0,.6) && pose(*exchange->outgoing,300,200,1.4),
        "outside Item that already fits centres in an occupied Slot and displaced Item takes its world origin");
    check(exchange && exchange->display.contains(40) &&
        exchange->display.at(40).layer==SortingLayer::DesktopHighlight && exchange->incoming.loadOrder==512 &&
        exchange->outgoing && exchange->outgoing->sortingLayer==SortingLayer::Desktop && exchange->outgoing->loadOrder==768,
        "attaching and displacing Items retains both standalone order keys");
    setObjectSize(outside.at(40),160,80);
    outside.at(40).object.rotation=90;
    const auto largeOutside=outside.origin(40);
    const auto largeWorld=outside.world();
    auto offCentre=largeOutside.world;offCentre.x=122;offCentre.y=39;
    const auto largeExchange=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,largeWorld,
        largeOutside,41,offCentre);
    check(largeExchange && pose(largeExchange->incoming,0,0,.36) &&
        largeExchange->incoming.rotation==90 && largeExchange->incoming.width==160 && largeExchange->incoming.height==80,
        "large outside Item retains its aspect and centres at 90 percent of the occupied Slot's limiting axis");

    outside.add(SceneObject::createSlot(43)).object={180,90,1.4};
    setObjectSize(outside.at(43),90,70);
    outside.at(43).object.rotation=180;
    const auto aliasWorld=outside.world();
    ItemDropTarget linkedSlot;
    linkedSlot.object=41;linkedSlot.surface=43;linkedSlot.kind=ItemDropKind::Slot;
    check(ItemManager::shouldFitSlotDrop(linkedSlot.kind,largeOutside) &&
        !ItemManager::shouldFitSlotDrop(linkedSlot.kind,origin),
        "only the outside Item is fitted when entering an occupied Slot");
    linkedSlot.fit=ItemManager::fitSlotDrop(outside.at(40),aliasWorld,largeOutside,linkedSlot.surface,1.5);
    drag.beginDrag(largeOutside);
    drag.setPreview(linkedSlot);
    const auto linkedExchange=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,aliasWorld,
        *drag.drag(),linkedSlot.object,offCentre);
    check(linkedSlot.fit && linkedExchange && linkedExchange->incoming==linkedSlot.fit->apply(largeOutside.local) &&
        pose(linkedExchange->incoming,0,0,.2625) && linkedExchange->selection==linkedSlot.surface &&
        linkedExchange->graph.parent(largeOutside.item)==linkedSlot.object && !linkedExchange->graph.parent(42) &&
        linkedExchange->outgoing && pose(*linkedExchange->outgoing,300,200,1.47) &&
        linkedExchange->outgoing->rotation==207 && linkedExchange->outgoing->width==90 && linkedExchange->outgoing->height==45,
        "displacement from a linked Slot keeps the displayed scale, rotation and the Item's own dimensions");

    auto fromSlot=outside.origin(42);
    fromSlot.displayScaleFactor=1.5;
    const auto ontoFree=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,aliasWorld,
        fromSlot,40,fromSlot.world);
    check(ontoFree && pose(ontoFree->incoming,300,200,2.1) && ontoFree->incoming.rotation==27 &&
        ontoFree->incoming.width==90 && ontoFree->incoming.height==45 && !ontoFree->graph.parent(42),
        "a Slot Item landing on a free Item takes its place without taking its dimensions");
    check(ontoFree && ontoFree->incoming.sortingLayer==SortingLayer::Desktop && ontoFree->incoming.loadOrder==768 &&
        ontoFree->display.contains(40) && ontoFree->display.at(40).layer==SortingLayer::DesktopHighlight,
        "the reverse transfer restores the departing Item's saved order and preserves the entering Item's order");

    // In an open detail scene even a standalone Item has a content parent.
    auto& content=outside.add(SceneObject::createImage(44));
    content.object.position=ObjectPosition::Normal;
    content.object.sortingLayer=SortingLayer::Inventory;
    outside.graph.connect(44,40);
    outside.graph.connect(44,41);
    const auto detailOrigin=outside.origin(40);
    const auto detailExchange=ItemManager::planItemTransfer(outside.objects,outside.graph,outside.indices,outside.world(),
        detailOrigin,41,detailOrigin.world);
    if (detailExchange && detailExchange->outgoing && detailExchange->graph.parent(40)==41 &&
        detailExchange->graph.parent(42)==44 && detailExchange->display.contains(40) && detailExchange->display.contains(42)) {
        auto incoming=detailExchange->incoming;
        auto outgoing=*detailExchange->outgoing;
        applyParentDisplay(incoming,detailExchange->display.at(40));
        applyParentDisplay(outgoing,detailExchange->display.at(42));
        check(incoming.position==outside.at(41).object.position && incoming.sortingLayer==SortingLayer::DesktopHighlight &&
            incoming.loadOrder==512 && outgoing.position==ObjectPosition::Normal &&
            outgoing.sortingLayer==SortingLayer::Desktop && outgoing.loadOrder==768,
            "after the display change both Items retain their own order keys and adopt their new parent's Position");
    } else check(false,"swap an outside Item with a Slot Item under a common detail-scene parent");

    const DecodedImage image{.width=200,.height=100};
    const auto fit=imageDrawSize({96,96},&image,objectImageFit(outside.at(42)));
    const auto stretch=imageDrawSize({96,96},&image,objectImageFit(outside.at(41)));
    check(fit.x==96 && fit.y==48 && stretch.x==96 && stretch.y==96,
        "Items preserve the source aspect inside their own frame; ordinary images retain their fit policy");

    Fixture imageFit;
    imageFit.add(SceneObject::createSlot(70));
    imageFit.add(SceneObject::createItem(71));
    setObjectSize(imageFit.at(70),220,150);
    auto& fittedItem=imageFit.at(71);
    setObjectSize(fittedItem,100,100);
    auto wideImage=std::make_shared<DecodedImage>();
    wideImage->width=400;wideImage->height=100;
    fittedItem.basic.image->image=wideImage;
    fittedItem.basic.image->scale=2;
    const auto imageWorld=imageFit.world();
    const auto imageOrigin=imageFit.origin(71);
    const auto contained=ItemManager::fitSlotDrop(fittedItem,imageWorld,imageOrigin,70,1);
    check(contained && pose(contained->apply(imageOrigin.local),0,0,1),
        "an enlarged contained image that fits the Slot does not shrink its Item");
    fittedItem.item()->stretchImage=true;
    const auto stretched=ItemManager::fitSlotDrop(fittedItem,imageWorld,imageOrigin,70,1);
    check(stretched && pose(stretched->apply(imageOrigin.local),0,0,.675),
        "an enlarged stretched image uses the saved fit and shrinks to the Slot interior");

    Fixture layering;
    layering.add(SceneObject::createSlot(60)).object.loadOrder=10;
    layering.add(SceneObject::createItem(61)).object.loadOrder=30;
    layering.add(SceneObject::createImage(62)).object.loadOrder=20;
    layering.at(61).object.sortingLayer=SortingLayer::DesktopHighlight;
    layering.graph.connect(60,61);
    const auto order=[&] {
        SceneHierarchy hierarchy;
        for (const auto& object:layering.objects) {
            const auto parent=layering.graph.parent(object.id);
            hierarchy.parents.push_back(parent?layering.indices.at(*parent):SceneHierarchy::none);
        }
        const auto world=layering.world();
        std::array<std::size_t,3> indices{0,1,2};
        std::ranges::sort(indices,[&](auto a,auto b) {
            return scenePaintOrderKey(layering.objects,hierarchy,world,a)<scenePaintOrderKey(layering.objects,hierarchy,world,b);
        });
        std::vector<ObjectId> ids;
        for (auto index:indices) ids.push_back(layering.objects[index].id);
        return ids;
    };
    check(order()==std::vector<ObjectId>{60,61,62},"an object above a Slot also covers its contained Item");
    layering.at(61).disabledComponents.insert(ComponentType::Item);
    check(order()==std::vector<ObjectId>{60,62,61},"disabling the Item component uses its standalone order even if the edge persists");
    layering.at(61).disabledComponents.clear();
    layering.at(60).object.loadOrder=40;
    check(order()==std::vector<ObjectId>{62,60,61},"moving the Slot forward moves its Item directly above it");
    layering.graph.disconnect(60,61);
    check(order()==std::vector<ObjectId>{62,60,61} && layering.at(61).object.loadOrder==30,
        "the detached Item uses its standalone layer and order");

    for (double dpi:{96.0,144.0,192.0}) {
        const Screen screen{{0,0,1920,1080},dpi};
        const auto slot=pixelGeometry(100,100,160,160,screen);
        const auto justOver=pixelGeometry(159.75,110,180,150,screen);
        const auto touching=pixelGeometry(160,110,180,150,screen);
        const auto overlap=overlapGeometry(*justOver,*slot,screen.renderFactor());
        check(overlap && std::abs(overlap->area-10)<1e-8 && containsGeometry(*slot,overlap->sample,screen) &&
            !overlapGeometry(*touching,*slot,screen.renderFactor()),
            "fractional body overlap qualifies while shared edges have no drop area");
        const auto rotated=rotatedPixelGeometry(100,120,160,140,screen,45,{130,130});
        const auto besideCorner=pixelGeometry(149,103,155,110,screen);
        check(!overlapGeometry(*besideCorner,*rotated,screen.renderFactor()),
            "rotated Slot drop geometry excludes its empty bounding-box corners");
    }
    Fixture cyclic;
    cyclic.add(SceneObject::createSlot(50)); cyclic.add(SceneObject::createItem(51));
    cyclic.add(SceneObject::createSlot(52)); cyclic.add(SceneObject::createItem(53));
    cyclic.graph.connect(50,51); cyclic.graph.connect(51,52); cyclic.graph.connect(52,53);
    const auto cycle=cyclic.origin(51);
    const auto cycleLinks=cyclic.graph.links();
    check(!ItemManager::planItemTransfer(cyclic.objects,cyclic.graph,cyclic.indices,cyclic.world(),cycle,52,cycle.world) &&
        cyclic.graph.links()==cycleLinks,"cyclic Slot transfer fails without source mutation");
    std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" item transfer checks\n";
    return failures?1:0;
}
