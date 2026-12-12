#include "native/domains/scene/item_surface_presentation.hpp"
#include "item_drop_fixture.hpp"
#include "native/domains/scene/input_system.hpp"
#include "native/domains/scene/scene_runtime.hpp"

#include <cmath>
#include <array>
#include <chrono>
#include <iostream>
#include <initializer_list>
#include <optional>
#include <utility>
#include <map>
#include <vector>

namespace {
int failures{};
void check(bool value,const char* name) {
    if (!value) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
bool approximately(double a,double b) { return std::abs(a-b)<1e-8; }
// Positive pointer fixtures opt in. A right-click-only receiver cannot drag.
void allowInput(hud::SceneObject& object,bool leftClick=true) {
    object.object.leftClickAllowed=leftClick;
    object.object.dragAllowed=leftClick;
    object.object.rightClickAllowed=true;
}

// The source arithmetic below chooses points; native hit results never choose an oracle.
using namespace hud;

std::vector<SceneObject> logicalParentMembers(ObjectId slotId,ObjectId groupId,ObjectId itemId) {
    auto group=SceneObject::createGroup(groupId);allowInput(group,false);
    group.object.x=300;group.object.y=300;setObjectSize(group,64,64);
    group.slotGroup()->countX=group.slotGroup()->countY=1;
    group.slotGroup()->templateId=slotId;group.slotGroup()->cells[{0,0}]=slotId;
    group.slotGroup()->cellWidth=group.slotGroup()->cellHeight=100;
    auto slot=SceneObject::createSlot(slotId);allowInput(slot);
    slot.basic.rectangle.emplace();setObjectSize(slot,100,100);
    auto item=SceneObject::createItem(itemId);item.basic.rectangle.emplace();setObjectSize(item,60,60);
    std::vector<SceneObject> result{slot,group,item}; // Relative painter order is intentional.
    for (auto& object:result) {object.object.loadOrder=0;}
    return result;
}

struct PointerBoundaryCase {
    Screen screen;
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneCache cache;
    ScenePresentation presentation;
    std::shared_ptr<const TransformMap> world;
    PointerBoundaryCase(const Screen& viewport,std::vector<SceneObject> members,
        std::initializer_list<std::pair<ObjectId,ObjectId>> links):screen(viewport),objects(std::move(members)) {
        for (const auto& object:objects) graph.add(object.id);
        for (const auto& [parent,child]:links) graph.connect(parent,child);
    }
    void refresh(ScenePresentation::Clock::time_point now={}) {
        cache.invalidateObjects();world=cache.activeWorld(objects,graph);
        cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},now);
        presentation.order(objects,*world,cache.orderRevision());
    }
    std::size_t index(ObjectId id) { return cache.hierarchy(objects,graph).indices.at(id); }
    std::optional<InputSystem::PresentedHit> hit(Point point,PointerTarget purpose) {
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,
            screen,world.get(),point,purpose);
    }
    std::optional<ObjectId> owner(Point point,PointerTarget purpose) {
        const auto result=hit(point,purpose);
        return result?std::optional(objects[result->owner].id):std::nullopt;
    }
    std::optional<ObjectId> plainOwner(Point point,PointerTarget purpose) {
        const auto hit=InputSystem::hitScene(objects,graph,screen,point,purpose,&cache);
        return hit?std::optional(objects[*hit].id):std::nullopt;
    }
    bool captures(Point point) {
        return InputSystem::capturesPresentedPoint(objects,graph,cache,presentation,
            screen,world.get(),point);
    }
    bool candidateCaptures(ObjectId physical,ObjectId owner) {
        const auto receiver=index(owner);
        return InputSystem::captureAllowed({receiver,receiver,index(physical)},objects,graph,cache,presentation);
    }
};

void logicalParentSurfaceRegression(const Screen& screen) {
    constexpr ObjectId slotId=7101,groupId=7207,itemId=7309,hotspotId=7411;
    const auto members=[&] { return logicalParentMembers(slotId,groupId,itemId); };
    // Slot scene box [250,350]^2; Group [268,332]^2; Item [270,330]^2.
    // Rim is in Slot only, centre is in all three. Group has no Rectangle/Image/Text.
    const auto rim=screen.toPixels({343,300}),centre=screen.toPixels({300,300});
    PointerBoundaryCase scene(screen,members(),{{groupId,slotId},{slotId,itemId}});scene.refresh();
    InputSystem hover;std::vector<ObjectEvent> events;
    for (const auto point:{rim,centre,rim}) {
        const auto hit=scene.owner(point,PointerTarget::Hover);
        check(hit==std::optional(slotId),"same-paint logical parent preserves Slot hover surface");
        check(scene.plainOwner(point,PointerTarget::Hover)==std::optional(slotId),
            "plain hit agrees on logical parent and Slot content crossing");
        hover.updateHover(hit,[&](ObjectEvent event){events.push_back(event);});
    }
    check(events.size()==1 && events[0].id==slotId && events[0].type==ObjectEventType::HoverEnter,
        "Slot rim-content-rim emits one enter and no leave");
    const auto paintedItem=scene.hit(centre,PointerTarget::Any);
    check(paintedItem && scene.objects[paintedItem->physical].id==itemId &&
        scene.objects[paintedItem->target].id==slotId && scene.objects[paintedItem->owner].id==slotId,
        "the painted Item keeps its physical identity and uses its Slot's InputGroup receiver");
    check(scene.owner(centre,PointerTarget::LeftClick)==slotId &&
        scene.owner(centre,PointerTarget::RightClick)==slotId && scene.owner(centre,PointerTarget::Drag)==slotId,
        "gestures at the front Item use the Slot receiver");
    check(scene.owner(rim,PointerTarget::RightClick)==groupId &&
        scene.owner(rim,PointerTarget::LeftClick)==slotId && scene.owner(rim,PointerTarget::Drag)==slotId,
        "the group grid has a right-click surface between the Slot and Item in paint order");

    auto covered=members();auto hotspot=SceneObject::create(hotspotId);allowInput(hotspot);
    hotspot.object.x=300;hotspot.object.y=300;hotspot.object.loadOrder=100;setObjectSize(hotspot,20,20);
    covered.push_back(std::move(hotspot));
    PointerBoundaryCase unrelated(screen,std::move(covered),{{groupId,slotId},{slotId,itemId}});unrelated.refresh();
    check(unrelated.owner(centre,PointerTarget::Any)==slotId &&
        unrelated.owner(centre,PointerTarget::Hover)==slotId,
        "an unrelated object without a body leaves the Slot hit available");
    unrelated.objects[unrelated.index(hotspotId)].basic.rectangle.emplace();unrelated.refresh();
    check(unrelated.owner(centre,PointerTarget::Any)==hotspotId &&
        unrelated.owner(centre,PointerTarget::Hover)==hotspotId && unrelated.captures(centre),
        "an unrelated front body receives its configured input");

    auto inactiveChildren=members();
    for (auto& object:inactiveChildren) if (object.id!=groupId)
        object.object.leftClickAllowed=object.object.rightClickAllowed=object.object.dragAllowed=false;
    PointerBoundaryCase disabledSlot(screen,std::move(inactiveChildren),{{groupId,slotId},{slotId,itemId}});disabledSlot.refresh();
    check(!disabledSlot.owner(centre,PointerTarget::Any) && !disabledSlot.owner(centre,PointerTarget::Hover),
        "an unpainted group has no fallback body when its Slot denies input");
    auto empty=SceneObject::createGroup(7513);allowInput(empty,false);empty.object.x=800;empty.object.y=300;
    PointerBoundaryCase emptyGroup(screen,{empty},{});emptyGroup.refresh();
    const auto emptyCentre=screen.toPixels({800,300});
    check(!emptyGroup.owner(emptyCentre,PointerTarget::Hover) && !emptyGroup.captures(emptyCentre),
        "an empty group has no body or configured cell area to capture");

    auto outlined=members();auto& visualParent=outlined[1];
    visualParent.object.loadOrder=10;visualParent.basic.outline.emplace();
    visualParent.basic.outline->enabled=true;visualParent.basic.outline->resolved.width=2;
    PointerBoundaryCase higherVisual(screen,std::move(outlined),{{groupId,slotId},{slotId,itemId}});higherVisual.refresh();
    check(higherVisual.owner(centre,PointerTarget::Hover)==slotId &&
        higherVisual.owner(centre,PointerTarget::LeftClick)==slotId,
        "a front Outline alone leaves the interior point available to the Slot body");
}

void captureAdmissionIdentityRegression(const Screen& screen) {
    constexpr ObjectId parentId=8101,childId=8207;
    auto parent=SceneObject::create(parentId);parent.basic.rectangle.emplace();setObjectSize(parent,20,20);
    parent.object.x=600;parent.object.y=500;parent.object.leftClickAllowed=true;parent.object.hoverEnabled=false;
    auto child=SceneObject::create(childId);child.basic.rectangle.emplace();setObjectSize(child,40,40);child.object.x=60;
    PointerBoundaryCase scene(screen,{parent,child},{{parentId,childId}});scene.refresh();
    // Child [640,680]x[480,520]; parent [590,610]x[490,510].
    const auto point=screen.toPixels({660,500});
    check(!scene.captures(point) && !scene.candidateCaptures(childId,childId) &&
        !scene.owner(point,PointerTarget::Any) && !scene.owner(point,PointerTarget::LeftClick),
        "a child with input off cannot use an ordinary parent's permission outside the parent's body");
    scene.objects[scene.index(childId)].object.rightClickAllowed=true;scene.refresh();
    check(scene.owner(point,PointerTarget::Any)==childId && scene.owner(point,PointerTarget::RightClick)==childId &&
        !scene.owner(point,PointerTarget::LeftClick) && !scene.owner(point,PointerTarget::Drag),
        "the child's right-click permission admits its body without borrowing other gestures");
    scene.objects[scene.index(parentId)].basic.inputGroup.emplace();scene.refresh();
    const auto grouped=scene.hit(point,PointerTarget::LeftClick);
    check(grouped && scene.objects[grouped->physical].id==childId &&
        scene.objects[grouped->target].id==parentId && scene.objects[grouped->owner].id==parentId &&
        scene.captures(point) && scene.candidateCaptures(childId,parentId),
        "an explicit InputGroup receives the child body outside its own bounds");
    check(!scene.owner(point,PointerTarget::RightClick) && !scene.owner(point,PointerTarget::Hover) &&
        !scene.owner(point,PointerTarget::Drag),
        "other gestures use the InputGroup receiver's permissions");
    scene.objects[scene.index(parentId)].object.leftClickAllowed=false;scene.refresh();
    check(!scene.captures(point) && !scene.candidateCaptures(childId,parentId),
        "an InputGroup with all pointer input off releases its child body");
}

void offscreenSlotInputRegression(const Screen& screen) {
    constexpr ObjectId slotId=9101,itemId=9207,animationId=9311;
    for (const bool animated:{false,true}) {
        auto slot=SceneObject::createSlot(slotId);allowInput(slot);slot.basic.rectangle.emplace();
        slot.object.x=-200;slot.object.y=450;setObjectSize(slot,40,40);
        auto item=SceneObject::createItem(itemId);item.basic.rectangle.emplace();item.object.x=300;setObjectSize(item,80,40);
        auto unrelated=SceneObject::create(animationId);unrelated.basic.rectangle.emplace();
        unrelated.object.x=1500;unrelated.object.y=800;setObjectSize(unrelated,20,20);
        if (animated) {unrelated.basic.animation.emplace();unrelated.basic.animation->show={Ease::Linear,0,2000};}
        PointerBoundaryCase scene(screen,{slot,item,unrelated},{{slotId,itemId}});scene.refresh();
        const auto now=ScenePresentation::Clock::time_point{}+std::chrono::milliseconds(250);
        if (animated) scene.refresh(now);
        // Offscreen Slot [-220,-180]x[430,470]; visible Item [60,140]x[430,470].
        const auto point=screen.toPixels({100,450});
        const auto sg=objectGeometry(scene.objects[scene.index(slotId)],scene.world->at(slotId),screen);
        const auto ig=objectGeometry(scene.objects[scene.index(itemId)],scene.world->at(itemId),screen);
        check(!sg && ig && containsGeometry(*ig,point,screen) && scene.presentation.animating()==animated,
            "offscreen Slot and visible Item exercise the intended steady or animated branch");
        for (const auto purpose:{PointerTarget::Any,PointerTarget::Hover,PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Drag})
            check(scene.owner(point,purpose)==std::optional(slotId) &&
                scene.plainOwner(point,purpose)==std::optional(slotId),
                "visible Item retains offscreen Slot ownership in presented and plain hit paths");
        scene.objects[scene.index(slotId)].object.hoverEnabled=false;scene.refresh(now);
        check(scene.captures(point) && scene.candidateCaptures(itemId,slotId) &&
            scene.owner(point,PointerTarget::LeftClick)==std::optional(slotId) && !scene.owner(point,PointerTarget::Hover),
            "hover-off Item surface retains independent native gesture capture admission");
    }
}

void logicalParentEligibilityRegression(const Screen& screen) {
    constexpr ObjectId slotId=10101,groupId=10207,itemId=10309,unrelatedId=10411;
    const auto centre=screen.toPixels({300,300});
    auto parentHoverOff=logicalParentMembers(slotId,groupId,itemId);
    parentHoverOff[1].object.hoverEnabled=false;
    PointerBoundaryCase hoverOffParent(screen,std::move(parentHoverOff),{{groupId,slotId},{slotId,itemId}});hoverOffParent.refresh();
    check(hoverOffParent.owner(centre,PointerTarget::Any)==slotId && hoverOffParent.owner(centre,PointerTarget::Hover)==slotId &&
        hoverOffParent.plainOwner(centre,PointerTarget::Hover)==slotId,
        "hover off on an unpainted parent leaves the Slot hover available");

    auto slotHoverOff=logicalParentMembers(slotId,groupId,itemId);
    slotHoverOff[0].object.hoverEnabled=false;
    PointerBoundaryCase hoverOffSlot(screen,std::move(slotHoverOff),{{groupId,slotId},{slotId,itemId}});hoverOffSlot.refresh();
    check(hoverOffSlot.owner(centre,PointerTarget::Any)==slotId &&
        !hoverOffSlot.owner(centre,PointerTarget::Hover) && !hoverOffSlot.plainOwner(centre,PointerTarget::Hover),
        "the hover-off Slot receiver blocks hover while retaining its other input");

    // A painted unrelated object is deliberately in front of the Slot and Item.
    struct Barrier { double x;bool hover,input;ObjectId owner;std::optional<ObjectId> hoverOwner;const char* label; };
    const std::array<Barrier,4> barriers{{
        {300,true,true,unrelatedId,unrelatedId,"the front unrelated body takes input ahead of the Slot"},
        {300,false,true,unrelatedId,std::nullopt,"the front unrelated receiver with hover off blocks rear hover"},
        {900,true,true,slotId,slotId,"a nonoverlapping front body leaves the Slot available"},
        {300,true,false,slotId,slotId,"a front body with all input off passes through to the Slot"}
    }};
    for (const auto& test:barriers) {
        auto family=logicalParentMembers(slotId,groupId,itemId);
        auto unrelated=SceneObject::create(unrelatedId);unrelated.basic.rectangle.emplace();
        unrelated.object.loadOrder=10;setObjectSize(unrelated,20,20);
        if (test.input) allowInput(unrelated);
        unrelated.object.x=test.x;unrelated.object.y=300;unrelated.object.hoverEnabled=test.hover;
        std::vector<SceneObject> members{family[0],unrelated,family[1],family[2]};
        PointerBoundaryCase scene(screen,std::move(members),{{groupId,slotId},{slotId,itemId}});scene.refresh();
        check(scene.owner(centre,PointerTarget::Any)==test.owner &&
            scene.owner(centre,PointerTarget::Hover)==test.hoverOwner &&
            scene.plainOwner(centre,PointerTarget::Any)==test.owner &&
            scene.plainOwner(centre,PointerTarget::Hover)==test.hoverOwner,test.label);
    }

    auto higherOrder=logicalParentMembers(slotId,groupId,itemId);
    higherOrder[1].basic.rectangle.emplace();higherOrder[1].object.loadOrder=3;
    PointerBoundaryCase higher(screen,std::move(higherOrder),{{groupId,slotId},{slotId,itemId}});higher.refresh();
    check(higher.owner(centre,PointerTarget::Any)==std::optional(groupId) &&
        higher.owner(centre,PointerTarget::Hover)==std::optional(groupId),
        "the parent's painted body wins at a higher Order In Layer");
    auto higherLayer=logicalParentMembers(slotId,groupId,itemId);
    higherLayer[1].basic.rectangle.emplace();higherLayer[1].object.sortingLayer=SortingLayer::Inventory;
    PointerBoundaryCase layer(screen,std::move(higherLayer),{{groupId,slotId},{slotId,itemId}});layer.refresh();
    check(layer.owner(centre,PointerTarget::Any)==std::optional(groupId),
        "the parent's painted body wins on a higher Sorting Layer");
    auto higherPosition=logicalParentMembers(slotId,groupId,itemId);
    higherPosition[1].basic.rectangle.emplace();higherPosition[1].object.position=ObjectPosition::Normal;
    PointerBoundaryCase position(screen,std::move(higherPosition),{{groupId,slotId},{slotId,itemId}});position.refresh();
    check(position.owner(centre,PointerTarget::Any)==std::optional(groupId),
        "the parent's painted body wins on a higher Position");

    constexpr ObjectId nestedId=10513;
    auto nestedFamily=logicalParentMembers(slotId,nestedId,itemId);
    nestedFamily[1].object.x=nestedFamily[1].object.y=0;
    nestedFamily[0].object.leftClickAllowed=nestedFamily[0].object.rightClickAllowed=nestedFamily[0].object.dragAllowed=false;
    auto root=SceneObject::createGroup(groupId);allowInput(root,false);root.object.x=root.object.y=300;
    root.slotGroup()->countX=root.slotGroup()->countY=1;root.slotGroup()->templateId=nestedId;root.slotGroup()->cells[{0,0}]=nestedId;
    PointerBoundaryCase nested(screen,{nestedFamily[0],nestedFamily[1],root,nestedFamily[2]},
        {{groupId,nestedId},{nestedId,slotId},{slotId,itemId}});nested.refresh();
    check(!nested.owner(centre,PointerTarget::Any) && !nested.owner(centre,PointerTarget::Hover),
        "nested unpainted groups do not supply input when the Slot receiver denies it");
    allowInput(nested.objects[nested.index(slotId)]);nested.refresh();
    check(nested.owner(centre,PointerTarget::Any)==slotId && nested.owner(centre,PointerTarget::Hover)==slotId,
        "restoring Slot permissions restores hits through its InputGroup");
    nested.objects[nested.index(slotId)].basic.inputGroup.reset();
    nested.objects[nested.index(nestedId)].basic.inputGroup.emplace();
    nested.objects[nested.index(groupId)].basic.inputGroup.emplace();nested.refresh();
    check(nested.owner(centre,PointerTarget::Any)==nestedId && nested.owner(centre,PointerTarget::Hover)==nestedId,
        "the nearest explicit ancestor InputGroup receives the painted Slot when its own InputGroup is removed");
}

void structuralDeclarationIntentRegression() {
    const auto group=SceneObject::createGroup(11001);
    check(structuralInputFallback(group),"enabled unpainted ObjectGroup has structural input intent");
    auto noInput=group;noInput.object.hoverEnabled=false;
    noInput.object.leftClickAllowed=noInput.object.rightClickAllowed=noInput.object.dragAllowed=false;
    check(structuralInputFallback(noInput),"structural intent is independent of hover or gesture permission");
    auto disabledGroup=group;disabledGroup.disabledComponents.insert(ComponentType::ObjectGroup);
    check(!structuralInputFallback(disabledGroup),"disabled ObjectGroup does not declare structural fallback");
    check(!structuralInputFallback(SceneObject::create(11003)),"ordinary invisible hotspot is not a structural Group");

    auto click=group;click.basic.clickAction.emplace();
    check(!structuralInputFallback(click),"enabled empty ClickAction retains own input intent");
    click.disabledComponents.insert(ComponentType::ClickAction);
    check(structuralInputFallback(click),"disabled ClickAction does not mask structural intent");
    auto send=group;send.basic.hoverSend.emplace();
    check(!structuralInputFallback(send),"enabled empty HoverSend retains own input intent");
    send.disabledComponents.insert(ComponentType::HoverSend);
    check(structuralInputFallback(send),"disabled HoverSend does not mask structural intent");
    auto image=group;image.basic.image.emplace();
    check(!structuralInputFallback(image),"enabled empty unloaded Image retains own paint intent");
    image.disabledComponents.insert(ComponentType::Image);
    check(structuralInputFallback(image),"disabled Image does not mask structural intent");
    auto text=group;text.basic.text.emplace();text.basic.text->content.clear();text.basic.text->opacity=0;
    check(!structuralInputFallback(text),"enabled empty unprepared transparent Text retains paint intent");
    text.disabledComponents.insert(ComponentType::Text);
    check(structuralInputFallback(text),"disabled Text does not mask structural intent");
    auto rectangle=group;rectangle.basic.rectangle.emplace();rectangle.basic.rectangle->opacity=0;
    check(!structuralInputFallback(rectangle),"enabled transparent Rectangle retains own paint intent");
    rectangle.disabledComponents.insert(ComponentType::Rectangle);
    check(structuralInputFallback(rectangle),"disabled Rectangle does not mask structural intent");
    auto outline=group;outline.basic.outline.emplace();outline.basic.outline->enabled=true;outline.basic.outline->resolved.width=0;
    check(!structuralInputFallback(outline),"logically enabled Outline retains intent even with zero style width");
    outline.basic.outline->enabled=false;
    check(structuralInputFallback(outline),"logically disabled Outline alone permits structural fallback");
    outline.basic.outline->enabled=true;outline.disabledComponents.insert(ComponentType::Outline);
    check(structuralInputFallback(outline),"disabled Outline component does not mask structural intent");

    auto slot=group;slot.custom.slot.emplace();
    check(!structuralInputFallback(slot),"enabled composite Slot remains ordinary");
    slot.disabledComponents.insert(ComponentType::Slot);
    check(structuralInputFallback(slot),"disabled composite Slot alone permits structural fallback");
    auto item=group;item.custom.item.emplace();
    check(!structuralInputFallback(item),"enabled composite Item remains ordinary");
    item.disabledComponents.insert(ComponentType::Item);
    check(structuralInputFallback(item),"disabled composite Item alone permits structural fallback");
    auto indicator=group;indicator.custom.indicatorBar.emplace();
    check(!structuralInputFallback(indicator),"enabled incomplete IndicatorBar remains ordinary");
    indicator.disabledComponents.insert(ComponentType::IndicatorBar);
    check(structuralInputFallback(indicator),"disabled IndicatorBar alone permits structural fallback");
    auto receive=group;receive.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::ReceiveOnly,HoverDisplayMode::Fixed};
    check(structuralInputFallback(receive),"passive ReceiveOnly does not imply own derived paint");
    receive.basic.hoverReceive->kind=HoverReceiveKind::HoverDisplay;
    check(!structuralInputFallback(receive),"enabled HoverDisplay retains derived own paint intent");
    receive.basic.hoverReceive->kind=HoverReceiveKind::SlotItemTextDisplay;
    check(!structuralInputFallback(receive),"enabled SlotItemTextDisplay retains derived own paint intent");
    receive.disabledComponents.insert(ComponentType::HoverReceive);
    check(structuralInputFallback(receive),"disabled display receiver alone permits structural fallback");
}

}

int main() {
    using namespace hud;
    const Screen screen{{0,0,1920,1080},96};

    logicalParentSurfaceRegression(screen);
    logicalParentEligibilityRegression(screen);
    structuralDeclarationIntentRegression();
    captureAdmissionIdentityRegression(screen);
    offscreenSlotInputRegression(screen);

    // The source Item's own entry animation must carry to the linked surface,
    // while the source Slot's entry animation must not carry there twice.
    auto sourceSlot=SceneObject::createSlot(1);
    allowInput(sourceSlot);
    sourceSlot.object.x=400; sourceSlot.object.y=100;
    sourceSlot.basic.animation.emplace();
    sourceSlot.basic.animation->show={Ease::Linear,0,2000};
    auto sourceItem=SceneObject::createItem(2);
    sourceItem.object.x=60; sourceItem.object.y=0;
    sourceItem.basic.rectangle.emplace();
    setObjectSize(sourceItem,80,40);
    sourceItem.basic.animation.emplace();
    sourceItem.basic.animation->show={Ease::Linear,0,1000};
    auto aliasSlot=SceneObject::createSlot(3);
    allowInput(aliasSlot);
    aliasSlot.object.x=100; aliasSlot.object.y=100;
    std::vector<SceneObject> linked{sourceSlot,sourceItem,aliasSlot};
    ObjectGraph linkedGraph;
    for (const auto& object:linked) linkedGraph.add(object.id);
    linkedGraph.connect(1,2);
    SceneCache linkedCache;
    ScenePresentation linkedPresentation;
    const auto start=ScenePresentation::Clock::time_point{};
    const auto linkedWorld=linkedCache.activeWorld(linked,linkedGraph);
    linkedCache.renderOrder(linked,linkedGraph,screen);
    linkedPresentation.synchronize(linked,linkedGraph,linkedCache,*linkedWorld,{},start);
    linkedPresentation.synchronize(linked,linkedGraph,linkedCache,*linkedWorld,{},start+std::chrono::milliseconds(500));
    linkedPresentation.order(linked,*linkedWorld,linkedCache.orderRevision());
    const auto sourceSlotDisplay=linkedPresentation.transform(0,linkedWorld->at(1));
    const auto sourceItemDisplay=linkedPresentation.transform(1,linkedWorld->at(2));
    const auto aliasSlotDisplay=linkedPresentation.transform(2,linkedWorld->at(3));
    const auto aliasDisplay=linkedItemSurfaceDisplay(aliasSlotDisplay,sourceSlotDisplay,sourceItemDisplay,1.38);
    const auto ownAnimatedLocal=relativeTransform(sourceItemDisplay,sourceSlotDisplay);
    check(approximately(aliasDisplay.x,aliasSlotDisplay.x+ownAnimatedLocal.x*aliasSlotDisplay.scale) &&
        approximately(aliasDisplay.scale,ownAnimatedLocal.scale*aliasSlotDisplay.scale*1.38),
        "linked alias retains source Item animation and one surface scale");
    const SlotPresentationView linkedSurfaces{{{3,1}},{{3,1.38}}};
    const auto aliasBounds=objectGeometry(linked[1],aliasDisplay,screen);
    check(aliasBounds.has_value(),"linked alias geometry exists");
    if (aliasBounds) {
        const Point inside{double(aliasBounds->window.right-1),double(aliasBounds->window.bottom-1)};
        const auto hit=InputSystem::hitPresentedScene(linked,linkedGraph,linkedCache,linkedPresentation,
            screen,linkedWorld.get(),inside,PointerTarget::Any,nullptr,linkedSurfaces);
        check(hit && linked[*hit].id==3,"linked alias hit uses animated source geometry");
        auto oldDisplay=composeTransform(aliasSlotDisplay,sourceItem.object);
        oldDisplay.scale*=1.38;
        const auto oldBounds=objectGeometry(linked[1],oldDisplay,screen);
        if (oldBounds && oldBounds->window.right>aliasBounds->window.right+1) {
            const Point outside{double(oldBounds->window.right-1),double(aliasBounds->window.top+1)};
            const auto miss=InputSystem::hitPresentedScene(linked,linkedGraph,linkedCache,linkedPresentation,
                screen,linkedWorld.get(),outside,PointerTarget::Any,nullptr,linkedSurfaces);
            check(!miss,"linked alias hit excludes unanimated source extent");
        } else check(false,"fixture exposes source Item animation extent");
    }

    // A protruding Item can own pointer input outside the Slot body.
    auto slot=SceneObject::createSlot(10);
    allowInput(slot);
    slot.object.x=100;slot.object.y=100;
    auto occupant=SceneObject::createItem(11);
    occupant.object.x=60;occupant.object.y=0;
    occupant.basic.rectangle.emplace();
    setObjectSize(occupant,70,40);
    auto moving=SceneObject::createItem(12);
    allowInput(moving);
    moving.object.x=300;moving.object.y=100;
    moving.basic.rectangle.emplace();
    std::vector<SceneObject> objects{slot,occupant,moving};
    ObjectGraph graph;
    for (const auto& object:objects) graph.add(object.id);
    graph.connect(10,11);
    SceneCache cache;
    ScenePresentation presentation;
    const auto world=cache.activeWorld(objects,graph);
    cache.renderOrder(objects,graph,screen);
    presentation.synchronize(objects,graph,cache,*world,{},start);
    const Point protrusion=screen.toPixels({180,100});
    const auto foreground=InputSystem::hitPresentedScene(objects,graph,cache,presentation,
        screen,nullptr,protrusion,PointerTarget::Any);
    check(foreground && objects[*foreground].id==10,"protruding Item hit resolves to owning Slot");
    ItemManager manager;
    ItemDragState drag;drag.item=12;drag.members.insert(12);
    manager.beginDrag(std::move(drag));
    check(!test::itemDropAtBody(manager,protrusion,protrusion,objects,graph,cache,presentation,screen,*world,foreground),
        "protruding Item input does not expand the Slot drop body");
    const auto target=test::itemDropAtBody(manager,protrusion,screen.toPixels({100,100}),
        objects,graph,cache,presentation,screen,*world,foreground);
    check(target && target->object==10 && target->surface==10,
        "a dragged body can overlap the Slot while the pointer is on a protruding Item");

    // Declared inventory surfaces use 1.38 only for presentation. The test point
    // is inside the scaled Item and beyond the unscaled Item's 16 px drop margin.
    std::vector<SceneObject> inventory;
    ObjectGraph inventoryGraph;
    const auto add=[&](SceneObject object) {
        inventoryGraph.add(object.id);
        inventory.push_back(std::move(object));
    };
    auto inventoryBase=SceneObject::createImage(1000);allowInput(inventoryBase);
    add(std::move(inventoryBase));
    auto bottom=SceneObject::createGroup(1001);
    allowInput(bottom,false);
    bottom.slotGroup()->countX=9;bottom.slotGroup()->countY=1;
    bottom.custom.slotPresentation=SlotPresentationComponent{std::nullopt,false,1.38};
    add(std::move(bottom));
    auto regular=SceneObject::createGroup(1002);
    allowInput(regular,false);
    regular.slotGroup()->countX=9;regular.slotGroup()->countY=3;
    regular.custom.slotPresentation=SlotPresentationComponent{std::nullopt,false,1.38};
    add(std::move(regular));
    inventoryGraph.connect(1000,1001);inventoryGraph.connect(1000,1002);
    ObjectId firstInventorySlot{};
    for (unsigned groupIndex=0;groupIndex<2;++groupIndex) {
        const auto groupId=groupIndex?ObjectId{1002}:ObjectId{1001};
        const auto rows=groupIndex?3u:1u;
        for (unsigned y=0;y<rows;++y) for (unsigned x=0;x<9;++x) {
            const auto id=ObjectId{1010+groupIndex*9+y*9+x};
            auto cell=SceneObject::createSlot(id);
            allowInput(cell);
            cell.object.x=100+80*x;cell.object.y=100+80*(groupIndex?y+2:0);
            add(std::move(cell));
            inventoryGraph.connect(groupId,id);
            inventory[groupIndex?2:1].slotGroup()->cells[{x,y}]=id;
            if (!groupIndex && !x) firstInventorySlot=id;
        }
    }
    auto inventoryItem=SceneObject::createItem(1500);
    inventoryItem.basic.rectangle.emplace();
    setObjectSize(inventoryItem,100,40);
    add(std::move(inventoryItem));
    inventoryGraph.connect(firstInventorySlot,1500);
    auto incoming=SceneObject::createItem(1501);
    allowInput(incoming);
    incoming.object.x=900;incoming.object.y=100;
    incoming.basic.rectangle.emplace();
    add(std::move(incoming));
    const auto inventorySurfaces=SlotPresentationSystem::resolve(inventory,inventoryGraph);
    check(inventorySurfaces.itemScales.size()==36 &&
        approximately(inventorySurfaces.itemScale(firstInventorySlot),1.38),
        "declared inventory surfaces resolve one presentation scale per Slot");
    SceneCache inventoryCache;
    ScenePresentation inventoryPresentation;
    const auto inventoryWorld=inventoryCache.activeWorld(inventory,inventoryGraph);
    inventoryCache.renderOrder(inventory,inventoryGraph,screen);
    inventoryPresentation.synchronize(inventory,inventoryGraph,inventoryCache,*inventoryWorld,{},start);
    ItemManager inventoryManager;
    ItemDragState inventoryDrag;inventoryDrag.item=1501;inventoryDrag.members.insert(1501);
    inventoryManager.beginDrag(std::move(inventoryDrag));
    const Point scaledProtrusion=screen.toPixels({168,100});
    check(!test::itemDropAtBody(inventoryManager,scaledProtrusion,scaledProtrusion,inventory,inventoryGraph,
        inventoryCache,inventoryPresentation,screen,*inventoryWorld,std::size_t{3},inventorySurfaces),
        "inventory Item presentation scale leaves the receiving Slot body unchanged");
    const auto inventoryTarget=test::itemDropAtBody(inventoryManager,scaledProtrusion,screen.toPixels({100,100}),
        inventory,inventoryGraph,inventoryCache,inventoryPresentation,screen,*inventoryWorld,std::size_t{3},inventorySurfaces);
    check(inventoryTarget && inventoryTarget->object==firstInventorySlot &&
        inventoryTarget->surface==firstInventorySlot,
        "the inventory Slot receives the overlapping Item body");

    // The displayed Slot owns pointer input. An Item with its own input off
    // can opt in to direct selection through EditExposure.
    auto editSlot=SceneObject::createSlot(2001);
    allowInput(editSlot);
    editSlot.object.x=400;editSlot.object.y=300;editSlot.object.dragEnabled=false;
    auto editItem=SceneObject::createItem(2002);
    editItem.object.x=60;editItem.object.leftClickAllowed=editItem.object.dragAllowed=editItem.object.rightClickAllowed=false;
    editItem.basic.rectangle.emplace();setObjectSize(editItem,80,40);
    auto editSurface=SceneObject::createSlot(2003);
    allowInput(editSurface);
    editSurface.object.x=100;editSurface.object.y=300;editSurface.object.dragEnabled=false;
    auto editIncoming=SceneObject::createItem(2004);
    allowInput(editIncoming);
    editIncoming.object.x=700;editIncoming.object.y=300;editIncoming.basic.rectangle.emplace();
    std::vector<SceneObject> editObjects{editSlot,editItem,editSurface,editIncoming};
    ObjectGraph editGraph;
    for (const auto& object:editObjects) editGraph.add(object.id);
    editGraph.connect(2001,2002);
    SceneCache editCache;
    ScenePresentation editPresentation;
    auto editWorld=editCache.activeWorld(editObjects,editGraph);
    const auto refreshEdit=[&] {
        editCache.invalidateObjects();
        editWorld=editCache.activeWorld(editObjects,editGraph);
        editCache.renderOrder(editObjects,editGraph,screen);
        editPresentation.synchronize(editObjects,editGraph,editCache,*editWorld,{},start);
    };
    refreshEdit();
    const Point directItemPoint=screen.toPixels({460,300});
    const auto editHit=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),directItemPoint,PointerTarget::Any);
    const auto& editIndices=editCache.hierarchy(editObjects,editGraph).indices;
    check(editHit && editObjects[editHit->target].id==2001 && editObjects[editHit->owner].id==2001 &&
        editObjects[editHit->physical].id==2002 &&
        InputSystem::hitAllowed(*editHit,editObjects,editGraph,editIndices),
        "the foreground query retains the Item body and the owning Slot's input identity");
    const PointerSelectionContext editSelection{};
    const auto editLeftClick=[&] {
        return InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
            screen,editWorld.get(),directItemPoint,PointerTarget::LeftClick,nullptr,
            InputSystem::emptySlotPresentation(),false,false,InputSystem::AcceptPresentedHit{},std::nullopt,
            nullptr,&editSelection,InputSystem::PointCoverage::EditorBounds);
    };
    const auto defaultSelection=editLeftClick();
    check(defaultSelection && editObjects[defaultSelection->target].id==2001,
        "an attached Item selects its owning Slot by default");
    editObjects[1].basic.editExposure.emplace().selectInSlot=true;refreshEdit();
    const auto directSelection=editLeftClick();
    check(directSelection && editObjects[directSelection->target].id==2002 &&
        editObjects[directSelection->owner].id==2001 && editObjects[directSelection->physical].id==2002,
        "direct Item selection uses the explicit edit exposure and retains Slot permission");
    const auto ordinaryHit=InputSystem::hitPresentedScene(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),directItemPoint,PointerTarget::Any);
    check(ordinaryHit && editObjects[*ordinaryHit].id==2001,
        "normal hit keeps connected Item input on its Slot");
    const auto itemDrag=resolveDragTarget(editObjects,editGraph,editIndices,2002,{InteractionMode::Edit});
    const auto normalItemDrag=resolveDragTarget(editObjects,editGraph,editIndices,2002,{InteractionMode::Normal});
    const auto editSlotDrag=resolveDragTarget(editObjects,editGraph,editIndices,2001,{InteractionMode::Edit});
    check(itemDrag.kind==DragKind::ItemTransfer && itemDrag.object==2002,
        "edit selected Item resolves transfer through Slot input ownership");
    check(normalItemDrag.kind==DragKind::None && editSlotDrag.kind==DragKind::ItemTransfer &&
        editSlotDrag.object==2002,"normal Item and edit-mode Slot drag policies stay distinct");
    // Inject a legacy drag flag to check the left-click gate at runtime.
    editObjects[0].object.leftClickAllowed=false;refreshEdit();
    const auto leftDenied=editLeftClick();
    const auto rightAllowed=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),directItemPoint,PointerTarget::RightClick);
    const auto dragDenied=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),directItemPoint,PointerTarget::Drag);
    check(!leftDenied && !dragDenied && rightAllowed && editObjects[rightAllowed->owner].id==2001 &&
        resolveDragTarget(editObjects,editGraph,editCache.hierarchy(editObjects,editGraph).indices,
            2002,{InteractionMode::Edit}).kind==DragKind::None,
        "the displayed Slot retains right click and denies selection and transfer when left click is off");
    editObjects[0].object.leftClickAllowed=editObjects[0].object.dragAllowed=editObjects[0].object.rightClickAllowed=false;refreshEdit();
    const auto disabledSlotHit=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),directItemPoint,PointerTarget::Any,nullptr,{},true,true);
    check(!disabledSlotHit,"disabled owning Slot is rejected before a presented Item hit is selected");
    check(resolveDragTarget(editObjects,editGraph,editCache.hierarchy(editObjects,editGraph).indices,
        2002,{InteractionMode::Edit}).kind==DragKind::None,
        "edit selected Item transfer obeys the disabled source Slot input flag");

    // The linked surface's input flag and geometry govern a hit, independently
    // of the source Slot at another position and with input still disabled.
    const SlotPresentationView editSurfaces{{{2003,2001}},{{2003,1.5}}};
    const Point linkedItemPoint=screen.toPixels({210,300});
    const auto linkedEditHit=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),linkedItemPoint,PointerTarget::Any,nullptr,editSurfaces);
    check(linkedEditHit && editObjects[linkedEditHit->target].id==2003 &&
        editObjects[linkedEditHit->owner].id==2003 && editObjects[linkedEditHit->physical].id==2003 &&
        editObjects[linkedEditHit->bodySource].id==2002 && InputSystem::hitAllowed(*linkedEditHit,
            editObjects,editGraph,editCache.hierarchy(editObjects,editGraph).indices),
        "a linked hit uses the displayed Slot's input identity and the source Item's body");
    bool linkedSelectionGeometry{};
    InputSystem::visitPresentedTargets(editObjects,editGraph,editCache,editPresentation,screen,
        editWorld.get(),nullptr,editSurfaces,false,false,[&](InputSystem::PresentedHit candidate,const Geometry& geometry) {
            if (editObjects[candidate.target].id!=2003 || editObjects[candidate.owner].id!=2003 ||
                editObjects[candidate.bodySource].id!=2002) return false;
            // The display center is x=160 and the scaled half-width is 60.
            linkedSelectionGeometry=containsGeometry(geometry,linkedItemPoint,screen) &&
                !containsGeometry(geometry,screen.toPixels({221,300}),screen) &&
                !containsGeometry(geometry,directItemPoint,screen);
            return true;
        });
    check(linkedSelectionGeometry,"edit target traversal supplies scaled surface geometry for range selection");
    editObjects[2].object.dragAllowed=false;refreshEdit();
    const auto linkedRight=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),linkedItemPoint,PointerTarget::RightClick,nullptr,editSurfaces,true,true);
    const auto linkedDrag=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),linkedItemPoint,PointerTarget::Drag,nullptr,editSurfaces,true,true);
    check(linkedRight && !linkedDrag &&
        resolveDragTarget(editObjects,editGraph,editCache.hierarchy(editObjects,editGraph).indices,
            2001,{InteractionMode::Edit},2003).kind==DragKind::None,
        "linked Slot drag permission can block transfer while preserving right-click input");
    editObjects[2].object.leftClickAllowed=editObjects[2].object.dragAllowed=editObjects[2].object.rightClickAllowed=false;refreshEdit();
    const auto disabledSurfaceHit=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
        screen,editWorld.get(),linkedItemPoint,PointerTarget::Any,nullptr,editSurfaces,true,true);
    check(!disabledSurfaceHit,"disabled linked surface is rejected before selecting its source Item");
    editObjects[2].object.leftClickAllowed=editObjects[2].object.dragAllowed=editObjects[2].object.rightClickAllowed=true;refreshEdit();

    ItemManager editManager;
    ItemDragState editDrag;editDrag.item=2004;editDrag.members.insert(2004);
    editManager.beginDrag(std::move(editDrag));
    const auto rawForeground=[&](Point point) {
        const auto hit=InputSystem::hitPresentedTarget(editObjects,editGraph,editCache,editPresentation,
            screen,editWorld.get(),point,PointerTarget::Any,&editManager.drag()->members,editSurfaces,false,true);
        return hit?std::optional(hit->owner):std::nullopt;
    };
    const auto occupiedOwner=rawForeground(linkedItemPoint);
    const auto occupiedDrop=test::itemDropAtBody(editManager,linkedItemPoint,screen.toPixels({100,300}),
        editObjects,editGraph,editCache,editPresentation,screen,*editWorld,occupiedOwner,editSurfaces);
    check(occupiedOwner && editObjects[*occupiedOwner].id==2003 && occupiedDrop &&
        occupiedDrop->object==2001 && occupiedDrop->surface==2003,
        "raw foreground owner keeps occupied linked Slot available as an Item drop target");
    const Point nearSlotMiss=screen.toPixels({100,337});
    const auto nearOwner=rawForeground(nearSlotMiss);
    const auto nearbyDrop=test::itemDropAtBody(editManager,nearSlotMiss,nearSlotMiss,editObjects,editGraph,editCache,
        editPresentation,screen,*editWorld,nearOwner,editSurfaces);
    check(!nearOwner && !nearbyDrop,"a linked Slot only receives an overlapping body");
    auto cover=SceneObject::create(2005);
    allowInput(cover);
    cover.object.x=210;cover.object.y=300;cover.object.loadOrder=100;
    cover.basic.rectangle.emplace();setObjectSize(cover,20,20);
    editGraph.add(cover.id);editObjects.push_back(std::move(cover));
    editCache.invalidateStructure();refreshEdit();
    const auto coveringOwner=rawForeground(linkedItemPoint);
    check(coveringOwner && editObjects[*coveringOwner].id==2005 &&
        !test::itemDropAtBody(editManager,linkedItemPoint,screen.toPixels({100,300}),editObjects,editGraph,
            editCache,editPresentation,screen,*editWorld,coveringOwner,editSurfaces),
        "ordinary foreground coverage blocks a linked Slot even without a drop capability");

    // Action data stays on the source Item, but a linked display Slot owns
    // the pointer permission. Use real declarations rather than a forged view.
    auto clickObjects=editObjects;auto clickGraph=editGraph;
    auto clickSource=SceneObject::createGroup(2100);
    allowInput(clickSource,false);
    clickSource.slotGroup()->cells[{0,0}]=2001;clickSource.slotGroup()->templateId=2001;
    auto clickDisplay=SceneObject::createGroup(2200);
    allowInput(clickDisplay,false);
    clickDisplay.slotGroup()->cells[{0,0}]=2003;clickDisplay.slotGroup()->templateId=2003;
    clickDisplay.custom.slotPresentation=SlotPresentationComponent{2100,true,1.5};
    auto unrelatedSurface=SceneObject::createSlot(2300);
    allowInput(unrelatedSurface);
    for (auto* object:{&clickSource,&clickDisplay,&unrelatedSurface}) {
        clickGraph.add(object->id);clickObjects.push_back(std::move(*object));
    }
    clickGraph.connect(2100,2001);clickGraph.connect(2200,2003);
    clickObjects[0].object.leftClickAllowed=false;clickObjects[2].object.leftClickAllowed=true;
    clickObjects[1].basic.clickAction=LaunchAction{L"https://example.invalid/linked-slot-click-policy"};
    SceneCache clickCache;
    const auto actualMapping=SlotPresentationSystem::resolve(clickObjects,clickGraph);
    check(actualMapping.sourceSlot(2003)==2001,"click fixture declares the real display-to-source Slot mapping");
    const auto* expectedAction=&*clickObjects[1].basic.clickAction;
    check(sceneAction(clickObjects,clickGraph,2001,&clickCache,2003)==expectedAction &&
        sceneAction(clickObjects,clickGraph,2001,nullptr,2003)==expectedAction &&
        !sceneAction(clickObjects,clickGraph,2001,&clickCache),
        "allowed display Slot reads the source Item action even when the source Slot forbids left click");
    clickObjects[0].object.leftClickAllowed=true;clickObjects[2].object.leftClickAllowed=false;
    clickCache.invalidateObject(2001);clickCache.invalidateObject(2003);
    check(!sceneAction(clickObjects,clickGraph,2001,&clickCache,2003) &&
        !sceneAction(clickObjects,clickGraph,2001,nullptr,2003),
        "display Slot left-click denial blocks cached and uncached action lookup despite an allowed source");
    check(!sceneAction(clickObjects,clickGraph,2001,&clickCache,2300),
        "an unrelated permissive Slot cannot authorize another Slot's action data");
    return failures?1:0;
}
