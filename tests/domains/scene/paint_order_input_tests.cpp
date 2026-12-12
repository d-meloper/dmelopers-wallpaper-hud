#include "native/domains/scene/input_system.hpp"
#include "native/domains/editor/object_menu.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
int checks{},failures{};
void check(bool value,const char* label) {
    ++checks;if (!value) {++failures;std::cerr<<"FAIL: "<<label<<'\n';}
}
ScenePresentation::Clock::time_point at(double ms) {
    return ScenePresentation::Clock::time_point{}+
        std::chrono::duration_cast<ScenePresentation::Clock::duration>(std::chrono::duration<double,std::milli>(ms));
}
SceneObject shape(ObjectId id,double width,double x=0,double y=0) {
    auto object=SceneObject::create(id);object.basic.rectangle.emplace();setObjectSize(object,width,width);
    object.object.x=x;object.object.y=y;object.object.loadOrder=static_cast<std::int64_t>(id);
    object.object.leftClickAllowed=object.object.rightClickAllowed=object.object.dragAllowed=true;
    object.object.dragEnabled=object.object.hoverEnabled=true;
    return object;
}
struct Fixture {
    Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneLayoutSystem cache;
    ScenePresentation presentation;
    std::shared_ptr<const TransformMap> world;
    explicit Fixture(std::vector<SceneObject> values={shape(10,240,600,400),shape(20,120),shape(30,80)},
        std::initializer_list<ObjectLink> links={{10,20},{20,30}}):objects(std::move(values)) {
        for (const auto& object:objects) graph.add(object.id);
        for (const auto& link:links) graph.connect(link.parent,link.child);
        refresh();
    }
    SceneObject& object(ObjectId id) {
        for (auto& object:objects) if (object.id==id) return object;
        throw std::runtime_error("missing fixture object");
    }
    std::size_t index(ObjectId id) {return cache.hierarchy(objects,graph).indices.at(id);}
    void refresh() {
        cache.invalidateStructure();world=cache.displayedWorld(objects,graph,screen);
        cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},at(0));
        presentation.order(objects,*world,cache.orderRevision());
    }
    Point point(double x=600,double y=400) {return screen.toPixels({x,y});}
    std::optional<InputSystem::PresentedHit> hit(Point point,PointerTarget purpose,
        const PointerSelectionContext* selection=nullptr,const std::set<ObjectId>* preferred=nullptr,
        const SlotPresentationView& slots=InputSystem::emptySlotPresentation()) {
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,purpose,
            nullptr,slots,false,false,InputSystem::AcceptPresentedHit{},std::nullopt,preferred,selection);
    }
    std::optional<ObjectId> target(PointerTarget purpose,const PointerSelectionContext* selection=nullptr,
        const std::set<ObjectId>* preferred=nullptr) {
        const auto result=hit(point(),purpose,selection,preferred);
        return result?std::optional(objects[result->target].id):std::nullopt;
    }
};
void paintOrderAndPermissions() {
    Fixture f;
    const PointerSelectionContext selectedParent{10};const std::set<ObjectId> preferred{10};
    check(f.target(PointerTarget::LeftClick)==30,"normal click chooses the frontmost child by OIL");
    check(f.target(PointerTarget::LeftClick,&selectedParent)==30,"selection anchor does not promote a parent");
    check(f.target(PointerTarget::RightClick,&selectedParent,&preferred)==30,"selected parent has no right-click priority");
    f.object(10).object.loadOrder=100;f.refresh();
    check(f.target(PointerTarget::LeftClick)==10,"a visibly front parent wins because of paint order");
    f.object(10).object.loadOrder=10;f.object(30).object.leftClickAllowed=false;f.object(30).object.dragAllowed=false;f.refresh();
    check(f.target(PointerTarget::LeftClick)==20,"disabled left-click passes through the front surface");
    check(f.target(PointerTarget::RightClick)==30,"right click uses its independent permission");
    f.object(30).object.leftClickAllowed=true;f.refresh();
    check(!f.target(PointerTarget::Drag),"drag-off front left-click receiver does not expose a draggable object behind it");
    f.object(30).object.dragAllowed=true;f.object(30).object.leftClickAllowed=false;f.refresh();
    check(!objectAcceptsPointer(f.object(30).object,PointerTarget::Drag),"drag permission requires left-click permission even before migration");
    check(f.target(PointerTarget::Drag)==20,"drag follows the same next eligible left-click receiver");
    f.object(30).object.rightClickAllowed=false;f.object(30).object.hoverEnabled=false;f.refresh();
    check(f.target(PointerTarget::Hover)==20,"a foreground with all pointer input off passes hover through");
    const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),PointerTarget::LeftClick,&f.cache);
    check(steady && f.objects[*steady].id==20,"steady and presented input use the same receiver policy");
}

void hoverOcclusion() {
    auto back=shape(10,120,600,400);
    auto cover=shape(20,1920,960,540);setObjectSize(cover,1920,1080);
    cover.basic.rectangle->fillViewport=true;cover.basic.rectangle->opacity=.7;
    cover.object.sortingLayer=SortingLayer::Inventory;cover.object.loadOrder=-100;
    cover.object.hoverEnabled=false;cover.object.dragEnabled=false;
    Fixture f({back,cover},{});
    check(!f.target(PointerTarget::Hover),"hover-off foreground on a higher SL blocks rear hover");
    check(f.target(PointerTarget::LeftClick)==20 && f.target(PointerTarget::RightClick)==20,
        "hover-off foreground keeps its independent click permissions");
    check(f.target(PointerTarget::Any)==20,"hover-off foreground remains a physical input surface");
    check(!InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),PointerTarget::Hover,&f.cache),
        "steady hover also stops at the hover-off foreground");
    f.object(20).object.sortingLayer=SortingLayer::Desktop;f.object(20).object.loadOrder=100;f.refresh();
    check(!f.target(PointerTarget::Hover),"higher OIL is the same hover barrier as a higher SL");
    f.object(20).object.position=ObjectPosition::Topmost;f.object(20).object.loadOrder=-100;f.refresh();
    check(!f.target(PointerTarget::Hover),"a higher Position also blocks rear hover when its hover is off");
    f.object(20).object.position=ObjectPosition::Desktop;f.object(20).object.sortingLayer=SortingLayer::Inventory;
    f.object(20).object.active=false;f.refresh();
    check(f.target(PointerTarget::Hover)==10,"an inactive surface does not block rear hover");
    InputSystem input;std::vector<ObjectEvent> events;
    const auto move=[&] {input.updateHover(f.target(PointerTarget::Hover),[&](ObjectEvent event){events.push_back(event);});};
    move();f.object(20).object.active=true;f.refresh();move();
    check(!input.hoveredObject() && events.size()==2 && events[0].id==10 && events[0].type==ObjectEventType::HoverEnter &&
        events[1].id==10 && events[1].type==ObjectEventType::HoverLeave,
        "showing a hover-off cover ends existing rear hover without entering the cover");
    f.object(20).object.leftClickAllowed=false;f.refresh();
    check(!f.target(PointerTarget::Hover),"a right-click-only foreground still blocks rear hover");
    f.object(20).object.rightClickAllowed=false;f.object(20).object.dragAllowed=false;f.refresh();
    check(f.target(PointerTarget::Hover)==10,"a surface with all pointer input off still passes through");
    f.object(20).object.leftClickAllowed=true;f.object(20).object.hoverEnabled=true;f.refresh();
    check(f.target(PointerTarget::Hover)==20,"enabling foreground hover delivers only to the foreground");
}
void groupedAndProjectedHoverOcclusion() {
    auto back=shape(10,120,600,400),group=shape(20,120,600,400),leaf=shape(30,120);
    group.basic.rectangle.reset();group.basic.inputGroup.emplace();group.object.hoverEnabled=false;
    leaf.object.sortingLayer=SortingLayer::Inventory;
    Fixture f({back,group,leaf},{{20,30}});
    check(!f.target(PointerTarget::Hover),"an InputGroup receiver with hover off blocks through its visible leaf");
    check(!InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),PointerTarget::Hover,&f.cache),
        "steady group hover uses receiver blocking rather than leaf hover permission");
    f.object(20).object.hoverEnabled=true;f.object(30).object.hoverEnabled=false;f.refresh();
    check(f.target(PointerTarget::Hover)==20,"group receiver hover permission controls its leaf surface");
    f.object(20).object.leftClickAllowed=false;f.object(20).object.rightClickAllowed=false;f.object(20).object.dragAllowed=false;f.refresh();
    check(f.target(PointerTarget::Hover)==10,"an input-disabled group passes its leaf through to an unrelated rear object");
    auto rear=shape(5,120,600,400),source=shape(10,40,1000,400),destination=shape(20,40,600,400),item=shape(30,120);
    source.custom.slot.emplace();destination.custom.slot.emplace();item.custom.item.emplace();
    destination.object.sortingLayer=SortingLayer::Inventory;destination.object.hoverEnabled=false;
    Fixture projected({rear,source,destination,item},{{10,30}});SlotPresentationView alias;alias.linkedSlots={{20,10}};
    check(!projected.hit(projected.point(645,400),PointerTarget::Hover,nullptr,nullptr,alias),
        "hover-off destination blocks through projected Item pixels beyond its own slot bounds");
}
void hoverContinuationOcclusion() {
    auto group=SceneObject::createGroup(10);group.object.x=600;group.object.y=400;
    auto& grid=*group.slotGroup();grid.countX=2;grid.countY=1;grid.cellWidth=grid.cellHeight=80;grid.spaceX=40;
    grid.templateId=20;grid.cells={{{0,0},20},{{1,0},30}};grid.hoverLayout.emplace();
    auto first=shape(20,80,-60),second=shape(30,80,60),cover=shape(40,16,600,400);
    first.custom.slot.emplace();second.custom.slot.emplace();
    first.custom.slot->cell=SlotGridCell{0,0};second.custom.slot->cell=SlotGridCell{1,0};
    cover.object.sortingLayer=SortingLayer::Inventory;cover.object.hoverEnabled=false;
    Fixture f({group,first,second,cover},{{10,20},{10,30}});
    const auto held=[&] {
        return InputSystem::hitPresentedTarget(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),f.point(),
            PointerTarget::Hover,nullptr,InputSystem::emptySlotPresentation(),false,false,InputSystem::AcceptPresentedHit{},20);
    };
    check(!held(),"a hover-off physical cover blocks an already active Slot gap continuation");
    f.object(40).object.active=false;f.refresh();
    auto hit=held();check(hit && f.objects[hit->target].id==20,"an unobstructed gap retains its current Slot");
    f.object(40).object.active=true;f.object(40).object.leftClickAllowed=false;
    f.object(40).object.rightClickAllowed=false;f.object(40).object.dragAllowed=false;f.refresh();
    hit=held();check(hit && f.objects[hit->target].id==20,"an input-disabled cover preserves valid Slot gap continuation");
}

void explicitGroupsAndNonvisualParents() {
    Fixture f;f.object(20).basic.inputGroup.emplace();f.object(30).object.leftClickAllowed=false;f.object(30).object.dragAllowed=false;f.refresh();
    auto hit=f.hit(f.point(),PointerTarget::LeftClick);
    check(hit && f.objects[hit->target].id==20 && f.objects[hit->physical].id==30,"explicit InputGroup routes the displayed leaf to its owner");
    check(f.target(PointerTarget::Hover)==20,"hover and click share the group receiver");
    f.object(30).basic.inputGroup.emplace();f.object(30).object.leftClickAllowed=true;f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"nearest enabled nested group owns its leaf");
    f.object(30).disabledComponents.insert(ComponentType::InputGroup);f.refresh();
    check(f.target(PointerTarget::LeftClick)==20,"disabled nested group falls back to the enclosing explicit group");
    f.object(20).disabledComponents.insert(ComponentType::InputGroup);f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"disabling all groups restores ordinary leaf input");
    f.object(10).basic.rectangle.reset();f.object(10).object.loadOrder=1000;f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"a pure nonvisual container adds no invisible input rectangle");
}
void pointerHoverSyncGuards() {
    Fixture inert;
    inert.presentation.synchronizeObjectAnimations({},at(0));
    inert.presentation.clearChanges();
    check(!inert.presentation.pointerHoverNeedsSync(inert.objects,inert.graph,inert.cache,30),
        "settled inert hover has no pending presentation work");

    Fixture feedback;
    auto& outline=feedback.object(30).basic.hoverFeedback.emplace();
    outline.scaleEnabled=false;outline.outlineEnabled=true;
    feedback.refresh();
    feedback.presentation.synchronizeObjectAnimations({},at(0));
    feedback.presentation.clearChanges();
    check(feedback.presentation.pointerHoverNeedsSync(feedback.objects,feedback.graph,feedback.cache,30),
        "new hover outline still requires scene publication");
    feedback.presentation.synchronizeObjectAnimations(30,at(0));
    feedback.presentation.clearChanges();
    check(feedback.presentation.pointerHoverNeedsSync(feedback.objects,feedback.graph,feedback.cache,10),
        "an already displayed hover outline still requires publication on leave");

    auto row=shape(10,120,600,400);
    row.custom.objectGroup.emplace();
    auto& group=*row.custom.objectGroup;
    group.countX=2;group.countY=1;group.cellWidth=40;group.cellHeight=40;
    group.templateId=20;group.cells[SlotGridCell{0,0}]=20;group.cells[SlotGridCell{1,0}]=30;
    group.hoverLayout.emplace();
    auto first=shape(20,40);first.custom.slot.emplace();
    auto second=shape(30,40,50,0);second.custom.slot.emplace();
    Fixture slots{{row,first,second},{{10,20},{10,30}}};
    slots.presentation.synchronizeObjectAnimations({},at(0));
    slots.presentation.clearChanges();
    check(slots.presentation.pointerHoverNeedsSync(slots.objects,slots.graph,slots.cache,20),
        "entering a slot row still requires scene publication without local hover feedback");
}
void emphasisUsesResolvedReceiver() {
    Fixture f;auto& feedback=f.object(30).basic.hoverFeedback.emplace();
    feedback.scaleEnabled=false;feedback.outlineEnabled=false;feedback.pressScale=.7;feedback.press={Ease::Linear,0,100};
    feedback.clickScale=1.1;feedback.clickExpand={Ease::Linear,0,100};feedback.clickReturn={Ease::Linear,0,100};
    f.refresh();
    check(f.presentation.pointerDown(30,at(0)),"the frontmost image owns Down emphasis");
    f.presentation.advance(at(100));
    check(std::abs(f.presentation.transform(f.index(30),f.world->at(30)).scale-.7)<1e-8,"Down reaches its declared scale");
    check(std::abs(f.presentation.transform(f.index(20),f.world->at(20)).scale-1)<1e-8,"Down does not animate an ordinary parent");
    const auto edge=f.hit(f.point(638,400),PointerTarget::LeftClick);
    check(edge && f.objects[edge->target].id==30,"decorative Down scale does not shrink the click area");
    f.presentation.pointerUp(at(100),ScenePresentation::PointerRelease::Click);f.presentation.advance(at(200));
    check(std::abs(f.presentation.transform(f.index(30),f.world->at(30)).scale-1.1)<1e-8,"valid Up reaches the rebound peak");
    f.presentation.advance(at(300));
    check(std::abs(f.presentation.transform(f.index(30),f.world->at(30)).scale-1)<1e-8,"rebound settles to the original scale");
    Fixture parentOnly;parentOnly.object(10).basic.hoverFeedback.emplace();parentOnly.refresh();
    parentOnly.presentation.synchronizeObjectAnimations(30,at(0));parentOnly.presentation.advance(at(1000));
    check(std::abs(parentOnly.presentation.transform(parentOnly.index(10),parentOnly.world->at(10)).scale-1)<1e-8,
        "a child's hover does not implicitly start its parent's emphasis");
}
void projectedContentIdentity() {
    auto destination=shape(10,40,600,400);destination.custom.slot.emplace();
    auto source=shape(20,40,1000,400);source.custom.slot.emplace();
    auto content=shape(30,100);content.custom.item.emplace();
    Fixture f({destination,source,content},{{20,30}});
    const auto item=f.hit(f.point(1045,400),PointerTarget::LeftClick);
    check(item && f.objects[item->target].id==30,"owned content remains an independent receiver without an explicit group");
    f.object(20).basic.inputGroup.emplace();f.refresh();
    const auto grouped=f.hit(f.point(1045,400),PointerTarget::LeftClick);
    check(grouped && f.objects[grouped->target].id==20 && f.objects[grouped->physical].id==30,"explicit slot group owns its projected child geometry");
    SlotPresentationView alias;alias.linkedSlots={{10,20}};
    const auto shown=f.hit(f.point(645,400),PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(shown && f.objects[shown->target].id==10 && f.objects[shown->physical].id==10,
        "linked output is a destination surface part and never selects its remote source");
    auto hidden=shape(35,100);hidden.custom.item.emplace();hidden.object.loadOrder=100;
    f.objects.push_back(hidden);f.graph.add(35);f.graph.connect(10,35);f.refresh();
    const auto replaced=f.hit(f.point(645,400),PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(replaced && f.objects[replaced->target].id==10,
        "a destination's real owned Item is not emitted when linked content replaces it");
}
void ownedItemUsesSlotOrder() {
    auto slot=shape(10,80,600,400);slot.custom.slot.emplace();slot.object.loadOrder=20;
    auto item=shape(20,80);item.custom.item.emplace();item.object.loadOrder=40;
    auto other=shape(30,80,600,400);other.object.loadOrder=30;
    Fixture f({slot,item,other},{{10,20}});
    check(f.target(PointerTarget::LeftClick)==30,"another surface above a Slot also covers its owned Item");
    f.object(20).object.loadOrder=25;f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"changing the Item's saved OIL does not affect the Slot pair's paint order");
    f.object(30).object.leftClickAllowed=false;f.object(30).object.dragAllowed=false;f.refresh();
    check(f.target(PointerTarget::LeftClick)==20,"Item is not forced below its Slot after another foreground surface is skipped");
    f.object(20).object.loadOrder=15;f.refresh();
    check(f.target(PointerTarget::LeftClick)==20 && f.object(20).object.loadOrder==15,
        "an owned Item paints above its Slot while retaining its lower saved OIL");
    const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),PointerTarget::LeftClick,&f.cache);
    check(steady && f.objects[*steady].id==20,"steady and presented input both hit the Item above its Slot");
    f.object(10).basic.inputGroup.emplace();f.object(20).object.loadOrder=40;f.object(30).object.leftClickAllowed=true;f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"an input group does not lift a Slot pair above an unrelated surface");
    f.object(10).object.loadOrder=35;f.refresh();
    const auto grouped=f.hit(f.point(),PointerTarget::LeftClick);
    check(grouped && f.objects[grouped->target].id==10 && f.objects[grouped->physical].id==20 &&
        f.object(20).object.loadOrder==40,
        "moving the Slot moves both surfaces while InputGroup keeps the Item physical and its saved OIL intact");
}
void selectionUsesOnlyExplicitGroups() {
    auto grid=shape(1,300,600,400);grid.custom.objectGroup.emplace();
    auto first=shape(10,80);first.custom.slot.emplace();first.basic.inputGroup.emplace();
    auto second=shape(20,80,100,0);second.custom.slot.emplace();second.basic.inputGroup.emplace();
    auto item=shape(30,60);item.custom.item.emplace();
    std::vector<SceneObject> objects{grid,first,second,item};ObjectGraph graph;
    for (const auto& object:objects) graph.add(object.id);
    graph.connect(1,10);graph.connect(1,20);graph.connect(10,30);
    check(SelectionManager::normalizeSlotSelection(objects,graph,{10,20})==std::set<ObjectId>{10,20},
        "selecting sibling Slots does not promote the ObjectGroup or discard a sibling");
    check(SelectionManager::normalizeSlotSelection(objects,graph,{30})==std::set<ObjectId>{10},
        "selection normalization honors an explicit owner group");
    objects[1].disabledComponents.insert(ComponentType::InputGroup);
    check(SelectionManager::normalizeSlotSelection(objects,graph,{30})==std::set<ObjectId>{30},
        "owned Item remains independently selected when its group is disabled");
    objects[0].basic.inputGroup.emplace();
    check(SelectionManager::normalizeSlotSelection(objects,graph,{30})==std::set<ObjectId>{1},
        "disabled inner group falls back to the nearest enabled explicit outer group");
    objects[1].disabledComponents.erase(ComponentType::InputGroup);
    check(SelectionManager::normalizeSlotSelection(objects,graph,{30})==std::set<ObjectId>{10},
        "nearest enabled group wins over an outer group without Slot-specific branching");
}

void transparentInputUsesPhysicalBody() {
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=4;image->stride=16;
    image->pixels.assign(64,255);image->pixels[43]=0;image->pixels[39]=1;
    auto back=shape(10,120,600,400);
    auto front=shape(30,80,600,400);
    front.basic.rectangle.reset();front.basic.image.emplace();front.basic.image->image=image;
    front.basic.image->filterMode=ImageFilterMode::Nearest;
    front.object.position=ObjectPosition::Topmost;
    Fixture f{{back,front},{}};
    for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Hover,PointerTarget::Drag}) {
        check(f.target(purpose)==10,"a transparent topmost physical pixel exposes the rear HUD receiver");
        const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),purpose,&f.cache);
        check(steady && f.objects[*steady].id==10,"steady hit uses the same body rule");
    }
    check(f.target(PointerTarget::Any)==30,"drop foreground retains rectangular coverage");
    f.object(30).object.transparentClickThrough=false;
    f.refresh();
    for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Hover,PointerTarget::Drag}) {
        check(f.target(purpose)==30,"disabling click-through admits the image box for point input");
        const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),purpose,&f.cache);
        check(steady && f.objects[*steady].id==30,"steady point input honors the same object setting");
    }
    f.object(30).object.rightClickAllowed=false;
    f.refresh();
    check(f.target(PointerTarget::RightClick)==10,"rectangular input still honors right-click permission");
    f.object(30).object.rightClickAllowed=true;
    f.object(30).object.transparentClickThrough=true;
    f.refresh();
    const auto partial=f.hit(f.point(590,400),PointerTarget::LeftClick);
    check(partial && f.objects[partial->target].id==30,"a partially transparent texel remains hittable");
    f.object(30).basic.image->flipX=true;f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"horizontal reflection samples the opposite texel");
    f.object(30).basic.image->flipX=false;
    f.object(30).basic.image->cropLeft=.6;f.refresh();
    check(f.target(PointerTarget::LeftClick)==10,"a cropped-out point exposes the rear HUD");
    f.object(30).basic.image->cropLeft=0;
    f.object(30).basic.rectangle.emplace();f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"a filled body covers a transparent image above it");
    f.object(30).basic.rectangle->opacity=0;
    f.object(30).basic.outline.emplace();f.refresh();
    check(f.target(PointerTarget::LeftClick)==10,"an unfilled body and its decoration expose the rear HUD");
    f.object(10).object.leftClickAllowed=false;f.object(10).object.rightClickAllowed=false;f.refresh();
    check(!f.target(PointerTarget::LeftClick),"a transparent pixel with no rear receiver is empty");
    check(!InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),f.point()),
        "empty input has no HUD capture target");
    check(InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),f.point(),
        nullptr,InputSystem::emptySlotPresentation(),InputSystem::AcceptPresentedHit{},std::nullopt,nullptr,
        InputSystem::PointCoverage::Bounds),"the HWND keeps its rectangular admission at the same point");
    f.object(30).custom.slot.emplace();f.refresh();
    check(f.target(PointerTarget::LeftClick)==30,"the explicit Slot handle covers even a transparent texel");

    auto group=shape(20,80,600,400);group.basic.rectangle.reset();group.basic.inputGroup.emplace();
    front.object.x=front.object.y=0;front.object.position=ObjectPosition::Normal;
    Fixture grouped{{back,group,front},{{20,30}}};
    check(grouped.target(PointerTarget::LeftClick)==10,"the image pixel is sampled before assigning the InputGroup receiver");
    const auto groupedBody=grouped.hit(grouped.point(590,400),PointerTarget::LeftClick);
    check(groupedBody && grouped.objects[groupedBody->target].id==20 && grouped.objects[groupedBody->physical].id==30,
        "a filled pixel dispatches to the explicit group and retains its physical image identity");

    group.object.position=ObjectPosition::Normal;
    auto desktopChild=shape(25,80);
    desktopChild.object.position=ObjectPosition::Desktop;
    front.object.x=600;front.object.y=400;
    Fixture crossBand{{group,desktopChild,front},{{20,25}}};
    for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::RightClick}) {
        const auto hit=crossBand.hit(crossBand.point(),purpose);
        check(hit && hit->throughTransparent && crossBand.objects[hit->target].id==20 &&
            crossBand.objects[hit->physical].id==25 &&
            crossBand.world->at(20).position==ObjectPosition::Normal &&
            crossBand.world->at(25).position==ObjectPosition::Desktop,
            "a Normal image hole exposes a Desktop physical surface with a Normal group receiver");
    }
    crossBand.object(30).object.transparentClickThrough=false;
    crossBand.cache.invalidateObject(30);
    crossBand.world=crossBand.cache.displayedWorld(crossBand.objects,crossBand.graph,crossBand.screen);
    const auto closedHole=crossBand.hit(crossBand.point(),PointerTarget::LeftClick);
    check(closedHole && !closedHole->throughTransparent && crossBand.objects[closedHole->physical].id==30 &&
        !crossBand.world->at(30).transparentClickThrough,
        "editing the physical image setting updates the hit and displayed policy without a hierarchy rebuild");

    front.object.x=600;front.object.y=400;front.object.rotation=90;
    Fixture rotated{{back,front},{}};
    const auto rotatedHole=rotated.hit(rotated.point(590,390),PointerTarget::LeftClick);
    check(rotatedHole && rotated.objects[rotatedHole->target].id==10,
        "the rotated image maps the visible hole back to its original texel");

    auto sliced=std::make_shared<DecodedImage>(*image);
    sliced->pixels[35]=0;
    front.object.rotation=0;
    front.basic.image->image=sliced;
    auto& slice=front.basic.image->nineSlice;
    slice.enabled=true;slice.left=slice.right=slice.top=slice.bottom=1;slice.borderDensity=1.0/30;
    Fixture nine{{back,front},{}};
    const auto slicedHole=nine.hit(nine.point(580,400),PointerTarget::LeftClick);
    check(slicedHole && nine.objects[slicedHole->target].id==10,
        "nine-slice input uses the quantized output border rather than stretching the whole source");
}

void singleFrameAtlasAlpha() {
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=4;
    image->atlas.push_back({8,8,32,std::vector<std::uint8_t>(256,255)});
    image->atlas.push_back({8,8,36,std::vector<std::uint8_t>(288,255)});
    // Point (600,400) reaches source (2,2), at (5,3) in the second page.
    image->frames.push_back({1,3,1,100});
    image->atlas[1].pixels[3*36+5*4+3]=0;
    auto front=shape(30,80,600,400);
    front.basic.rectangle.reset();front.basic.image.emplace();front.basic.image->image=image;
    Fixture f{{shape(10,120,600,400),front},{}};
    const auto targetAt=[&](Point point) {
        const auto hit=f.hit(point,PointerTarget::LeftClick);
        return hit?f.objects[hit->target].id:ObjectId{};
    };
    check(targetAt(f.point())==10,"transparent single-frame atlas texel exposes the rear HUD");
    check(targetAt(f.point(590,400))==30,"filled single-frame atlas texel selects the front HUD");
    const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,f.point(),PointerTarget::LeftClick,&f.cache);
    check(steady && f.objects[*steady].id==10,"steady point input samples the same single-frame atlas");
    check(f.target(PointerTarget::Any)==30,"single-frame atlas keeps rectangular drop coverage");

    f.object(30).basic.image->pixelGrid=16;
    f.object(30).custom.clock.emplace();f.refresh();
    check(targetAt(f.point())==10,"a clock with a single-frame atlas still samples the original atlas pixel");
    f.object(30).custom.clock.reset();f.object(30).basic.image->pixelGrid=0;

    auto multi=std::make_shared<DecodedImage>(*image);
    multi->frames.push_back({0,0,0,100});multi->frameEndsMs={100,200};multi->durationMs=200;
    f.object(30).basic.image->image=multi;f.refresh();
    check(targetAt(f.point())==30,"multi-frame atlases retain rectangular input");

    auto incomplete=std::make_shared<DecodedImage>(*image);
    incomplete->atlas[1].pixels.resize(4*36);
    f.object(30).basic.image->image=incomplete;f.refresh();
    check(targetAt(f.point())==30,"a truncated atlas page retains rectangular input");

    auto missingPage=std::make_shared<DecodedImage>(*image);
    missingPage->frames.front().page=2;
    f.object(30).basic.image->image=missingPage;f.refresh();
    check(targetAt(f.point())==30,"a single frame with an unavailable page retains rectangular input");
}

void projectedImageAlpha() {
    auto destination=shape(20,40,600,400);destination.custom.slot.emplace();
    auto source=shape(30,40,1000,400);source.custom.slot.emplace();
    auto content=shape(40,100);content.custom.item.emplace();content.basic.rectangle.reset();
    content.basic.image.emplace();
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=4;image->stride=16;image->pixels.assign(64,255);image->pixels[47]=0;
    content.basic.image->image=image;
    Fixture f{{shape(10,160,600,400),destination,source,content},{{30,40}}};
    SlotPresentationView alias;alias.linkedSlots={{20,30}};
    const auto hole=f.hit(f.point(645,400),PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(hole && f.objects[hole->target].id==10,"a projected Item's hole exposes the HUD below its display Slot");
    const auto filled=f.hit(f.point(645,420),PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(filled && f.objects[filled->target].id==20 && f.objects[filled->physical].id==20,
        "a filled projected pixel sends input to its display Slot instead of its source Item");

    auto wideImage=std::make_shared<DecodedImage>();
    wideImage->width=4;wideImage->height=1;wideImage->stride=16;wideImage->pixels.assign(16,255);
    f.object(40).basic.image->image=wideImage;f.refresh();
    const auto aliasLetterbox=f.point(645,425),sourceLetterbox=f.point(1045,425);
    const auto aliasContain=f.hit(aliasLetterbox,PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(aliasContain && f.objects[aliasContain->target].id==10 &&
        !f.hit(sourceLetterbox,PointerTarget::LeftClick,nullptr,nullptr,alias),
        "contained Item letterboxes pass input through on both linked and owning Slot displays");
    f.object(40).item()->stretchImage=true;f.refresh();
    const auto aliasStretch=f.hit(aliasLetterbox,PointerTarget::LeftClick,nullptr,nullptr,alias);
    const auto sourceStretch=f.hit(sourceLetterbox,PointerTarget::LeftClick,nullptr,nullptr,alias);
    check(aliasStretch && f.objects[aliasStretch->target].id==20 &&
        sourceStretch && f.objects[sourceStretch->target].id==40,
        "the saved stretch setting admits the opaque pixel on the owning Item and linked Slot");

    auto detached=f.object(40);
    detached.object.x=600;detached.object.y=400;
    Fixture free{{shape(10,160,600,400),std::move(detached)},{}};
    const auto freeStretch=free.hit(aliasLetterbox,PointerTarget::LeftClick);
    free.object(40).item()->stretchImage=false;free.refresh();
    const auto freeContain=free.hit(aliasLetterbox,PointerTarget::LeftClick);
    check(freeStretch && free.objects[freeStretch->target].id==40 &&
        freeContain && free.objects[freeContain->target].id==10,
        "a detached Item also uses the saved fit for transparent area input");
}
void dragModes() {
    auto slot=shape(30,40,1000,400);slot.custom.slot.emplace();
    auto content=shape(40,100);content.custom.item.emplace();
    Fixture f{{shape(10,160,600,400),slot,content},{{30,40}}};
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    for (const auto id:{10,30,40})
        check(resolveDragTarget(f.objects,f.graph,indices,id,{InteractionMode::Normal}).kind==DragKind::None,
            "normal mode prevents an object, Slot or owned Item from starting a drag");
    check(resolveDragTarget(f.objects,f.graph,indices,10,{InteractionMode::Edit}).kind==DragKind::Object &&
        f.object(10).object.dragEnabled,"edit mode still uses the saved movement setting");
    const auto& menu=objectMenuDefinitions[1];
    check(!bindObjectMenu(menu,f.objects,f.graph,indices,10,{10},10,false).visible &&
        bindObjectMenu(menu,f.objects,f.graph,indices,10,{10},10,true).visible &&
        !bindObjectMenu(menu,f.objects,f.graph,indices,30,{30},30,true).visible,
        "drag activation menu is exclusive to edit mode and retains its Slot exclusion");
}

void emptySlotDropForeground() {
    auto back=shape(10,180,600,400);
    auto slot=shape(20,64,600,400);
    slot.basic.rectangle.reset();
    slot.custom.slot.emplace();
    auto decoration=shape(30,180,600,400);
    decoration.basic.rectangle.reset();
    Fixture f({back,slot,decoration},{});
    const auto drop=[&](Point point,InputExclusionView ignored=nullptr) -> std::optional<ObjectId> {
        const auto hit=InputSystem::hitItemDropForeground(f.objects,f.graph,f.cache,f.presentation,
            f.screen,f.world.get(),point,ignored,InputSystem::emptySlotPresentation());
        return hit?std::optional(f.objects[hit->target].id):std::nullopt;
    };
    check(drop(f.point())==20,"an empty drop-allowed Slot uses geometry without paint and wins over rear paint");
    check(drop(f.point(645,400))==10,"a nonpainted Slot does not cover points outside its own geometry");
    check(f.target(PointerTarget::LeftClick)==10 && f.target(PointerTarget::Any)==10,
        "the new empty Slot geometry is only admitted for Item-drop foreground");
    const std::set<ObjectId> ignored{20};
    check(drop(f.point(),&ignored)==10,"drops still exclude the dragged subtree");

    f.object(10).object.loadOrder=40;f.refresh();
    check(drop(f.point())==10,"front paint blocks the empty Slot with the existing painter order");
    f.object(10).object.loadOrder=10;
    f.object(10).object.sortingLayer=SortingLayer::Inventory;f.refresh();
    check(drop(f.point())==10,"a higher sorting layer blocks the empty Slot");
    f.object(10).object.sortingLayer=SortingLayer::Desktop;
    f.object(20).object.dragAllowed=false;f.refresh();
    check(drop(f.point())==10,"a nonpainted Slot with drop permission off does not occlude");
    f.object(20).object.dragAllowed=true;
    f.object(20).object.active=false;f.refresh();
    check(drop(f.point())==10,"an inactive Slot does not occlude a drop");
    f.object(20).object.active=true;
    f.object(20).disabledComponents.insert(ComponentType::Slot);f.refresh();
    check(drop(f.point())==10,"a disabled Slot component does not create a drop surface");

    f.object(20).disabledComponents.erase(ComponentType::Slot);
    f.object(30).custom.item.emplace();
    f.object(30).object.active=false;
    f.graph.connect(20,30);f.refresh();
    check(drop(f.point())==10,"an unpainted Slot containing a hidden Item is not treated as empty");

    f.graph.disconnect(20,30);
    f.object(30).custom.item.reset();
    f.object(30).object.active=true;
    f.object(30).basic.inputGroup.emplace();
    f.object(20).object.x=0;f.object(20).object.y=0;
    f.graph.connect(30,20);f.refresh();
    check(drop(f.point())==10,"an unpainted Slot does not promote its structural InputGroup owner");
}

void managedSlotGroupRightClick() {
    auto group=shape(10,32,600,400);
    group.basic.rectangle.reset();
    group.basic.editExposure.emplace();
    group.object.leftClickAllowed=group.object.dragAllowed=false;
    auto& grid=group.custom.objectGroup.emplace();
    grid.countX=2;
    grid.spaceX=20;
    grid.templateId=20;
    grid.cells={{{0,0},20},{{1,0},30}};
    auto first=shape(20,40);
    first.custom.slot.emplace();
    first.basic.inputGroup.emplace();
    first.object.rightClickAllowed=false;
    auto last=first;
    last.id=30;
    last.object.x=80;
    last.object.loadOrder=30;
    auto item=shape(40,24);
    item.custom.item.emplace();
    auto overlay=shape(50,200,640,400);
    overlay.object.sortingLayer=SortingLayer::Inventory;
    overlay.object.active=false;
    Fixture f({group,first,last,item,overlay},{{10,20},{10,30},{20,40}});
    const auto gap=f.point(640,400);
    const auto targetAt=[&](Point point,PointerTarget purpose) -> std::optional<ObjectId> {
        const auto hit=f.hit(point,purpose);
        return hit?std::optional(f.objects[hit->target].id):std::nullopt;
    };
    check(targetAt(f.point(),PointerTarget::RightClick)==10 && targetAt(gap,PointerTarget::RightClick)==10 &&
        targetAt(f.point(680,400),PointerTarget::RightClick)==10,
        "the right-click-only Slot group receives the Item, gap and last cell points");
    const auto steady=InputSystem::hitScene(f.objects,f.graph,f.screen,gap,PointerTarget::RightClick,&f.cache);
    check(steady && f.objects[*steady].id==10,"the steady query uses the same grid surface");
    const auto captures=[&](InputSystem::PointCoverage coverage) {
        return InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),gap,
            nullptr,InputSystem::emptySlotPresentation(),InputSystem::AcceptPresentedHit{},std::nullopt,nullptr,coverage);
    };
    check(captures(InputSystem::PointCoverage::Bounds) && !captures(InputSystem::PointCoverage::Body),
        "the native input window covers the gap for right click while body queries keep it empty");
    for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::Drag,PointerTarget::Hover})
        check(targetAt(f.point(),purpose)==20 && !targetAt(gap,purpose),
            "slot ownership and gaps remain the same for left click, drag and hover");
    check(!targetAt(gap,PointerTarget::Any) && !targetAt(f.point(770,400),PointerTarget::RightClick),
        "drop foreground and points outside the grid retain their existing behavior");

    f.object(10).object.leftClickAllowed=f.object(10).object.dragAllowed=true;f.refresh();
    check(targetAt(f.point(),PointerTarget::RightClick)==10 && targetAt(gap,PointerTarget::RightClick)==10 &&
        targetAt(f.point(),PointerTarget::LeftClick)==20 && !targetAt(gap,PointerTarget::LeftClick) &&
        captures(InputSystem::PointCoverage::Bounds) && !captures(InputSystem::PointCoverage::Body),
        "group left-click and drag flags do not change its right-click coverage or the Slot receiver");
    f.object(50).object.active=true;f.refresh();
    check(targetAt(gap,PointerTarget::RightClick)==50,"higher paint layers retain right-click priority");
    f.object(50).object.active=false;
    f.object(20).object.rightClickAllowed=true;f.refresh();
    check(targetAt(f.point(),PointerTarget::RightClick)==20 && targetAt(gap,PointerTarget::RightClick)==10 &&
        targetAt(f.point(680,400),PointerTarget::RightClick)==10,
        "an individually enabled slot receives its own right click without removing the group's other points");
    f.object(20).object.rightClickAllowed=false;
    f.object(10).object.rightClickAllowed=false;f.refresh();
    check(!targetAt(gap,PointerTarget::RightClick),"turning off group right click removes its grid surface");
    f.object(10).object.rightClickAllowed=true;
    f.object(20).custom.slot.reset();f.refresh();
    check(!targetAt(gap,PointerTarget::RightClick),"non-slot grids do not receive a right-click-only slot surface");
}
}
int main() {
    paintOrderAndPermissions();hoverOcclusion();groupedAndProjectedHoverOcclusion();hoverContinuationOcclusion();explicitGroupsAndNonvisualParents();emphasisUsesResolvedReceiver();projectedContentIdentity();ownedItemUsesSlotOrder();selectionUsesOnlyExplicitGroups();
    dragModes();emptySlotDropForeground();managedSlotGroupRightClick();
    transparentInputUsesPhysicalBody();
    singleFrameAtlasAlpha();
    projectedImageAlpha();
    pointerHoverSyncGuards();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
