#if defined(HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
#include HUD_SLOT_GROUP_HOVER_BASELINE_HEADER
#else
#include "native/domains/scene/input_system.hpp"
#endif
#include <array>
#include <chrono>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

namespace {
using namespace hud;
constexpr ObjectId groupId=9100,firstId=9101,secondId=9102,thirdId=9103,foreignId=9200;
int checks{},failures{};
void check(bool value,const char* message) {
    ++checks;
    if (!value) { ++failures;std::cerr<<"FAIL: "<<message<<'\n'; }
}
ScenePresentation::Clock::time_point at(double milliseconds) {
    return ScenePresentation::Clock::time_point{}+
        std::chrono::duration_cast<ScenePresentation::Clock::duration>(std::chrono::duration<double,std::milli>(milliseconds));
}

struct Fixture {
    Screen screen;
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneCache cache;
    ScenePresentation presentation;
    SlotPresentationView slotPresentation;
    std::shared_ptr<const TransformMap> world;
    double rotation{};
    std::wstring monitor;
    explicit Fixture(Screen viewport=Screen{{0,0,1920,1080},96},double angle=0,std::wstring monitorId={})
        :screen(std::move(viewport)),rotation(angle),monitor(std::move(monitorId)) {
        auto group=SceneObject::createGroup(groupId);
        group.object.x=500;group.object.y=400;group.object.rotation=rotation;group.object.monitorId=monitor;
        group.object.rightClickAllowed=true;setObjectSize(group,24,24);
        auto& cells=*group.slotGroup();cells.countX=3;cells.countY=1;
        cells.cellWidth=cells.cellHeight=80;cells.spaceX=20;cells.templateId=firstId;
        cells.hoverLayout.emplace();cells.hoverLayout->radius=2;
        std::array<SceneObject,3> slots;
        for (unsigned column=0;column<3;++column) {
            slots[column]=SceneObject::createSlot(firstId+column);
            auto& slot=slots[column];slot.object.x=column*100;slot.object.leftClickAllowed=true;
            slot.object.dragAllowed=true;slot.object.rightClickAllowed=true;
            slot.basic.rectangle.emplace();setObjectSize(slot,80,80);slot.slot()->cell=SlotGridCell{column,0};
            auto& feedback=slot.basic.hoverFeedback.emplace();
            feedback.scale=1.25;feedback.enter=feedback.exit=TransitionProfile{};
            feedback.outlineEnabled=feedback.pressEnabled=feedback.clickEnabled=false;
            cells.cells[{column,0}]=slot.id;
        }
        // Sponge's structural Group was created after its first Slot. It can
        // therefore occur before that Slot in reverse painter traversal.
        objects={slots[0],group,slots[1],slots[2]};
        for (auto& object:objects) { object.object.loadOrder=0;graph.add(object.id); }
        for (const auto id:{firstId,secondId,thirdId}) graph.connect(groupId,id);
        refresh();
    }
    std::size_t index(ObjectId id) { return cache.hierarchy(objects,graph).indices.at(id); }
    SceneObject& object(ObjectId id) { return objects[index(id)]; }
    void refresh(double milliseconds=0) {
        presentation.invalidate();
        cache.invalidateObjects();world=cache.activeWorld(objects,graph);
        cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},at(milliseconds));
        presentation.order(objects,*world,cache.orderRevision());
    }
    void append(SceneObject object) {
        graph.add(object.id);objects.push_back(std::move(object));
    }
    Point point(double x,double y=0) const {
        const auto offset=rotateScenePoint({x,y},rotation);
        return screen.toPixels({500+offset.x,400+offset.y},monitor);
    }
    std::optional<ObjectId> hit(Point point,std::optional<ObjectId> held={},PointerTarget purpose=PointerTarget::Hover) {
        const auto target=InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),
            point,purpose,nullptr,slotPresentation,false,false,InputSystem::AcceptPresentedHit{},held);
        return target?std::optional(objects[target->target].id):std::nullopt;
    }
    bool captures(Point point,std::optional<ObjectId> held={}) {
        return InputSystem::capturesPresentedPoint(objects,graph,cache,presentation,screen,world.get(),point,
            nullptr,slotPresentation,InputSystem::AcceptPresentedHit{},held);
    }
};

void gapAndPhysicalPriority(const Screen& screen,double rotation=0,std::wstring monitor={}) {
    Fixture f(screen,rotation,std::move(monitor));
    const auto gap=f.point(50);
    check(!f.hit(gap),"a gap alone never starts hover");
    check(f.hit(gap,firstId)==firstId && f.hit(gap,secondId)==secondId,
        "a gap retains the last physical Slot in either direction");
    check(!f.captures(gap) && f.captures(gap,firstId),"the active bridge supplies the native input region");
    check(f.hit(f.point(0),secondId)==firstId,
        "returning from second to first Slot centre beats a later-created structural Group bridge");
    check(f.hit(f.point(-30),secondId)==firstId,
        "first Slot rim outside the parent box beats the retained second Slot");
    check(f.hit(f.point(100),firstId)==secondId && f.hit(f.point(200),secondId)==thirdId,
        "next physical Slots replace the held Slot immediately");
    for (const auto purpose:{PointerTarget::Any,PointerTarget::LeftClick,PointerTarget::Drag})
        check(!f.hit(gap,firstId,purpose),"a hover bridge supplies no physical click or drag target");
    check(f.hit(gap,{},PointerTarget::RightClick)==groupId && f.hit(gap,firstId,PointerTarget::RightClick)==groupId,
        "the group's explicit right-click surface owns the gap independently of held hover");
    check(!f.hit(f.point(-41),firstId) && !f.hit(f.point(241),thirdId) && !f.hit(f.point(50,41),firstId),
        "leaving the displayed row bounds ends continuity without a delay");
    check(!f.captures(f.point(50,41),firstId),"native capture excludes space outside the displayed row");

    InputSystem input;
    std::vector<ObjectEvent> events;
    const auto move=[&](Point point) {
        input.updateHover(f.hit(point,input.hoveredObject()),[&](ObjectEvent event){ events.push_back(event); });
    };
    move(f.point(0));
    for (int sample=0;sample<120;++sample) move(gap);
    check(events.size()==1 && input.hoveredObject()==firstId,
        "arbitrarily slow gap traversal dispatches no intermediate exit or enter");
    move(f.point(100));move(f.point(150));move(f.point(200));move(f.point(241));
    const std::array<ObjectEvent,6> expected{{{firstId,ObjectEventType::HoverEnter},{firstId,ObjectEventType::HoverLeave},
        {secondId,ObjectEventType::HoverEnter},{secondId,ObjectEventType::HoverLeave},
        {thirdId,ObjectEventType::HoverEnter},{thirdId,ObjectEventType::HoverLeave}}};
    bool correct=events.size()==expected.size();
    for (std::size_t i=0;correct && i<expected.size();++i)
        correct=events[i].id==expected[i].id && events[i].type==expected[i].type;
    check(correct,"slow gap crossing emits only one Slot transfer per physical entry and the final exit");
}

SceneObject foreignSurface(Fixture& f,std::int64_t order=0) {
    auto surface=SceneObject::create(foreignId);surface.basic.rectangle.emplace();setObjectSize(surface,16,16);
    const auto offset=rotateScenePoint({50,0},f.rotation);
    surface.object.x=500+offset.x;surface.object.y=400+offset.y;surface.object.rotation=f.rotation;
    surface.object.monitorId=f.monitor;surface.object.leftClickAllowed=true;surface.object.loadOrder=order;
    return surface;
}

void blockersAndEligibility() {
    for (const auto position:{ObjectPosition::Normal,ObjectPosition::Topmost}) {
        Fixture f;
        for (const auto id:{firstId,secondId,thirdId}) f.object(id).object.position=position;
        f.refresh();
        check(f.hit(f.point(50),firstId)==firstId,
            "one shared Slot Position retains hover independently of the structural Group Position");
        check(f.captures(f.point(50),firstId),
            "Normal and Topmost Slot rows supply bridge capture with a Desktop structural Group");
    }
    for (const auto order:{-10,0,10}) {
        Fixture f;f.append(foreignSurface(f,order));f.refresh();
        check(f.hit(f.point(50),firstId)==foreignId,"lower, same and higher paint foreign physical surfaces beat the gap fallback");
        f.object(foreignId).object.hoverEnabled=false;f.refresh();
        check(!f.hit(f.point(50),firstId),"hover-disabled foreground null is a blocker rather than an empty gap");
        f.object(foreignId).object.active=false;f.refresh();
        check(f.hit(f.point(50),firstId)==firstId,"an inactive foreign surface does not block a valid gap");
    }
    {
        Fixture f;for (auto& object:f.objects) object.object.sortingLayer=SortingLayer::Inventory;
        auto foreign=foreignSurface(f);foreign.object.sortingLayer=SortingLayer::Desktop;f.append(std::move(foreign));f.refresh();
        check(f.hit(f.point(50),firstId)==foreignId,"an actual foreign surface on a lower sorting layer remains a physical target in the gap");
    }
    {
        Fixture f;auto foreign=foreignSurface(f);foreign.object.position=ObjectPosition::Normal;f.append(std::move(foreign));f.refresh();
        check(f.hit(f.point(50),firstId)==foreignId,"an unrelated higher Position remains ahead of the bridge");
    }
    {
        Fixture f;auto foreign=SceneObject::createGroup(foreignId);foreign.object.x=550;foreign.object.y=400;
        foreign.object.rightClickAllowed=true;setObjectSize(foreign,16,16);f.append(std::move(foreign));f.refresh();
        check(f.hit(f.point(50),firstId)==firstId,"an empty structural Group does not create an invisible hover blocker");
        f.object(foreignId).basic.rectangle.emplace();f.refresh();
        check(f.hit(f.point(50),firstId)==foreignId,"an unrelated painted Group is not remapped to the held Slot");
    }
    {
        Fixture f;setObjectSize(f.object(groupId),140,80);f.refresh();
        check(f.hit(f.point(50),firstId)==firstId,"the held Group's own structural input box may yield to its continued Slot");
        f.object(groupId).basic.rectangle.emplace();f.refresh();
        check(f.hit(f.point(50),firstId)==groupId,"an intentional parent rectangle retains its physical input ownership");
        f.object(groupId).basic.rectangle.reset();f.object(groupId).object.hoverEnabled=false;f.refresh();
        check(f.hit(f.point(50),firstId)==firstId,"an unpainted hover-disabled structural Group does not hide the Slot gap");
        f.object(groupId).basic.rectangle.emplace();f.refresh();
        check(!f.hit(f.point(50),firstId),"the held Group's own painted hover-disabled box remains a blocker");
    }
    for (unsigned change=0;change<8;++change) {
        Fixture f;
        switch (change) {
        case 0:f.object(secondId).object.active=false;break;
        case 1:f.object(secondId).object.hoverEnabled=false;break;
        case 2:f.object(secondId).disabledComponents.insert(ComponentType::Slot);break;
        case 3:f.object(groupId).slotGroup()->cells.erase({1,0});break;
        case 4:f.graph.disconnect(groupId,secondId);break;
        case 5:f.object(secondId).object.position=ObjectPosition::Normal;break;
        case 6:f.object(groupId).slotGroup()->hoverLayout.reset();break;
        case 7:f.object(groupId).disabledComponents.insert(ComponentType::ObjectGroup);break;
        }
        f.refresh();
        check(!f.hit(f.point(50),firstId),"missing, disabled, detached or cross-surface cells and absent hover layout do not bridge a broken run");
    }
    {
        Fixture f;f.graph.remove(firstId);std::erase_if(f.objects,[](const auto& object){return object.id==firstId;});f.refresh();
        check(!f.hit(f.point(50),firstId) && !f.captures(f.point(50),firstId),"deletion retires a stale held Slot without stale indices");
    }
    {
        Fixture f;f.object(firstId).object.active=false;f.refresh();
        check(!f.hit(f.point(50),firstId),"inactive current Slot cannot retain a group hover");
        f.object(firstId).object.active=true;f.object(groupId).object.active=false;f.refresh();
        check(!f.hit(f.point(50),firstId),"inactive ancestor cannot retain group hover");
    }
    {
        Fixture f;const std::set<ObjectId> ignored{firstId};
        const auto held=InputSystem::slotGroupHoverOwner(f.objects,f.graph,f.cache,f.presentation,firstId,&ignored);
        check(!held,"input exclusion retires continuity for an ignored held Slot");
        check(!InputSystem::slotGroupHoverOwner(f.objects,f.graph,f.cache,f.presentation,std::nullopt),
            "mode or capture cancellation represented by no held Slot has no continuation owner");
    }
}

void continuationKeepsPhysicalFallbackBarriers() {
    {
        Fixture f;setObjectSize(f.object(groupId),140,80);f.object(groupId).object.loadOrder=4;
        f.object(groupId).basic.rectangle.emplace();f.object(secondId).object.loadOrder=5;f.refresh();
        check(f.hit(f.point(100))==secondId && f.hit(f.point(0))==groupId &&
            f.hit(f.point(0),{},PointerTarget::Any)==groupId,
            "higher-order Group independently owns the first point after a valid second Slot entry");
        check(f.hit(f.point(0),secondId)==groupId,
            "held Slot continuity cannot override an explicit configured-priority fallback barrier");
    }
    {
        Fixture f;setObjectSize(f.object(groupId),140,80);f.object(groupId).basic.rectangle.emplace();
        auto foreign=foreignSurface(f);
        f.graph.add(foreign.id);f.objects.insert(f.objects.begin()+1,std::move(foreign));f.refresh();
        check(f.hit(f.point(100))==secondId && f.hit(f.point(50))==groupId &&
            f.hit(f.point(50),{},PointerTarget::Any)==groupId,
            "covering [Group,foreign,descendant] stream independently retains the physical Group");
        check(f.hit(f.point(50),secondId)==groupId,
            "held Slot continuity cannot undo the physical unrelated-surface fallback barrier");
    }
}

void ownedAndLinkedItems() {
    Fixture owned;auto item=SceneObject::createItem(9300);item.basic.rectangle.emplace();setObjectSize(item,40,40);
    owned.append(std::move(item));owned.graph.connect(firstId,9300);owned.refresh();
    check(owned.hit(owned.point(0),secondId)==firstId && owned.hit(owned.point(-30),secondId)==firstId,
        "first Slot Item centre and rim retain the same physical Slot before any bridge fallback");

    Fixture linked;setObjectSize(linked.object(firstId),20,80);
    auto source=SceneObject::createSlot(9400);source.object.x=1000;source.object.y=400;
    source.object.leftClickAllowed=true;setObjectSize(source,80,80);linked.append(std::move(source));
    auto sourceItem=SceneObject::createItem(9401);sourceItem.basic.rectangle.emplace();setObjectSize(sourceItem,80,60);
    linked.append(std::move(sourceItem));linked.graph.connect(9400,9401);
    linked.slotPresentation.linkedSlots.emplace_back(firstId,9400);linked.slotPresentation.itemScales[firstId]=1.2;linked.refresh();
    check(linked.hit(linked.point(30),secondId)==firstId,
        "linked Item foreground outside a narrow first Slot beats the retained neighboring Slot");
}

void animatedCoverage() {
    Fixture f;
    for (const auto id:{firstId,secondId,thirdId})
        f.object(id).basic.hoverFeedback->enter=f.object(id).basic.hoverFeedback->exit={Ease::Out,0,120};
    f.refresh();
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(0));
    for (const auto time:{0.0,30.0,60.0,120.0}) {
        f.presentation.advance(at(time));f.presentation.order(f.objects,*f.world,f.cache.orderRevision());
        const auto left=f.presentation.transform(f.index(firstId),f.world->at(firstId));
        const auto right=f.presentation.transform(f.index(secondId),f.world->at(secondId));
        const auto leftEdge=left.x+40*left.scale,rightEdge=right.x-40*right.scale;
        check(leftEdge<rightEdge,"animation fixture preserves a positive physical inter-Slot gap");
        const auto point=f.screen.toPixels({(leftEdge+rightEdge)/2,400});
        check(f.hit(point,firstId)==firstId,"matrix animation samples retain the held Slot across their current gap");
        const auto owner=InputSystem::slotGroupHoverOwner(f.objects,f.graph,f.cache,f.presentation,firstId);
        check(owner.has_value(),"animated held Slot has an eligible continuation owner");
        if (owner) {
            const auto coverage=InputSystem::slotGroupHoverGeometry(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),*owner,true);
            check(coverage && containsGeometry(*coverage,point,f.screen),"admitted native proxy coverage contains each animation gap sample");
        }
    }
}
void perSlotSettingsAndContinuousLayout() {
    Fixture f;
    for (const auto id:{firstId,secondId,thirdId})
        f.object(id).basic.hoverFeedback->enter=f.object(id).basic.hoverFeedback->exit={Ease::Out,0,120};
    f.refresh();
    const auto focus=[&](std::optional<ObjectId> id,double time) {
        f.presentation.advance(at(time));
        f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,id,true,at(time));
    };
    const auto sample=[&](ObjectId id) { return f.presentation.transform(f.index(id),f.world->at(id)); };
    const auto centered=[&] {
        const auto first=sample(firstId),last=sample(thirdId);
        check(std::abs((first.x-40*first.scale+last.x+40*last.scale)/2-600)<1e-8,
            "row center remains fixed throughout common hover transitions");
        for (const auto id:{firstId,secondId,thirdId}) {
            const auto value=sample(id);
            check(std::abs(value.y-40*value.scale-360)<1e-8,"each Slot keeps its original bottom anchor");
        }
    };
    focus(firstId,0);
    for (const auto time:{0.0,20.0,45.0}) {
        f.presentation.advance(at(time));centered();
        const auto progress=AnimationSystem::eased(Ease::Out,time/120);
        check(std::abs(sample(firstId).scale-(1+0.25*progress))<1e-9,
            "uniform Sponge hover preserves the original 1.25/120ms trajectory");
        check(std::abs(sample(secondId).scale-(1+0.25*0.75*progress))<1e-9,
            "neighbor attenuation retains the existing cosine weight");
    }
    const auto before=sample(firstId);focus(thirdId,45);const auto after=sample(firstId);
    check(std::abs(before.x-after.x)<1e-9 && std::abs(before.y-after.y)<1e-9 && before.scale==after.scale,
        "a new focus reconnects at the exact visible row sample");
    for (const auto time:{45.0,60.0,90.0,165.0}) { f.presentation.advance(at(time));centered(); }
    focus({},165);
    for (const auto time:{180.0,220.0,285.0}) { f.presentation.advance(at(time));centered(); }
    check(!f.presentation.animating(),"completed hover exit leaves no frame reservation");

    Fixture own;
    own.object(firstId).basic.hoverFeedback->scaleEnabled=false;
    own.object(secondId).basic.hoverFeedback->scale=1.5;
    own.object(thirdId).disabledComponents.insert(ComponentType::HoverFeedback);own.refresh();
    own.presentation.synchronizeSlotHoverLayout(own.objects,own.graph,own.cache,*own.world,firstId,true,at(0));
    const auto value=[&](ObjectId id) { return own.presentation.transform(own.index(id),own.world->at(id)); };
    check(value(firstId).scale==1 && std::abs(value(secondId).scale-1.375)<1e-9 && value(thirdId).scale==1,
        "a disabled focus still activates neighbors, which use only their own enabled scale");

    Fixture detached;detached.graph.disconnect(groupId,firstId);detached.object(groupId).slotGroup()->cells.erase(SlotGridCell{0,0});detached.refresh();
    detached.presentation.synchronizeObjectAnimations(firstId,at(0));
    check(detached.presentation.transform(detached.index(firstId),detached.world->at(firstId)).scale==1.25,
        "a detached Slot uses ordinary mouse emphasis without a row override");
}

void componentDisableClearsHoverImmediately() {
    Fixture f;
    for (const auto id:{firstId,secondId,thirdId})
        f.object(id).basic.hoverFeedback->enter=f.object(id).basic.hoverFeedback->exit={Ease::Out,0,120};
    f.refresh();f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(0));
    f.presentation.advance(at(60));
    check(f.presentation.transform(f.index(firstId),f.world->at(firstId)).scale>1,
        "disable fixture has an active row hover contribution");
    for (const auto id:{firstId,secondId,thirdId}) f.object(id).disabledComponents.insert(ComponentType::HoverFeedback);
    f.refresh(60);f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(60));
    for (const auto id:{firstId,secondId,thirdId}) {
        const auto value=f.presentation.transform(f.index(id),f.world->at(id));const auto base=f.world->at(id);
        check(value.scale==base.scale && value.x==base.x && value.y==base.y,
            "disabling all mouse-emphasis components clears the old row immediately");
    }
    check(!f.presentation.animating(),"component disable leaves no row transition running");
}

void rowShowAndMouseComposition() {
    Fixture f;
    auto& groupAnimation=f.object(groupId).basic.animation.emplace();
    groupAnimation.show={Ease::Out,0,200};groupAnimation.showStartScale=0.85;
    for (const auto id:{firstId,secondId,thirdId})
        f.object(id).basic.hoverFeedback->enter=f.object(id).basic.hoverFeedback->exit={Ease::Out,0,120};
    auto& mouse=*f.object(firstId).basic.hoverFeedback;
    mouse.pressEnabled=mouse.clickEnabled=true;mouse.pressScale=0.85;mouse.press={};
    mouse.clickScale=1.2;mouse.clickExpand={Ease::Out,0,60};mouse.clickReturn={Ease::In,0,180};
    f.object(groupId).object.active=false;f.refresh();
    f.object(groupId).object.active=true;f.refresh(10);
    f.presentation.synchronizeObjectAnimations(firstId,at(10));
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(10));
    const auto sample=[&](double time,double expectedMouse) {
        f.presentation.advance(at(time));
        const auto input=f.presentation.inputTransform(f.index(firstId),f.world->at(firstId));
        const auto display=f.presentation.transform(f.index(firstId),f.world->at(firstId));
        const auto show=0.85+0.15*AnimationSystem::eased(Ease::Out,(time-10)/200);
        const auto row=1+0.25*AnimationSystem::eased(Ease::Out,(time-10)/120);
        check(std::abs(input.scale-show*row)<1e-8,"row hover and parent show compose exactly once");
        check(std::abs(display.scale-input.scale*expectedMouse)<1e-8,
            "press and click scale remain relative to the composed hover and show");
    };
    check(f.presentation.pointerDown(firstId,at(10)),"row Slot uses the common mouse-down owner");
    sample(70,0.85);
    check(f.presentation.pointerUp(at(70),ScenePresentation::PointerRelease::Click),"row Slot uses the common click-release owner");
    sample(130,1.2);sample(220,1.175);sample(310,1);
    f.presentation.synchronizeObjectAnimations({},at(310));
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,{},true,at(310));
    f.presentation.advance(at(430));
    check(std::abs(f.presentation.transform(f.index(firstId),f.world->at(firstId)).scale-1)<1e-9 && !f.presentation.animating(),
        "hover exit restores the row after show, press and click finish");
}

void standaloneToRowHandoff() {
    Fixture f;
    auto standalone=SceneObject::createSlot(foreignId);
    standalone.object.x=500;standalone.object.y=600;
    standalone.object.leftClickAllowed=true;
    standalone.basic.rectangle.emplace();setObjectSize(standalone,132,132);
    auto& feedback=standalone.basic.hoverFeedback.emplace();
    feedback.scaleEnabled=true;feedback.scale=1.25;
    feedback.enter=feedback.exit={Ease::Out,0,120};
    feedback.outlineEnabled=feedback.pressEnabled=feedback.clickEnabled=false;
    f.append(std::move(standalone));
    for (const auto id:{firstId,secondId,thirdId})
        f.object(id).basic.hoverFeedback->enter=f.object(id).basic.hoverFeedback->exit={Ease::Out,0,120};
    f.refresh();

    InputSystem input;
    std::vector<ObjectEvent> events;
    const auto move=[&](Point point,double time) {
        input.updateHover(f.hit(point,input.hoveredObject()),[&](ObjectEvent event){events.push_back(event);});
        f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,input.hoveredObject(),true,at(time));
        f.presentation.synchronizeObjectAnimations(input.hoveredObject(),at(time));
        f.presentation.order(f.objects,*f.world,f.cache.orderRevision());
    };
    const auto scale=[&](ObjectId id) {
        return f.presentation.transform(f.index(id),f.world->at(id)).scale;
    };
    move(f.screen.toPixels({500,600}),0);
    f.presentation.advance(at(32));
    check(input.hoveredObject()==foreignId,"the standalone Slot admits a real body hit");
    check(scale(foreignId)>1 && scale(foreignId)<1.25,
        "standalone Slot is still expanding when the pointer moves toward the row");
    move(f.point(100),32);
    check(input.hoveredObject()==secondId && events.size()==3 &&
        events[1].id==foreignId && events[1].type==ObjectEventType::HoverLeave &&
        events[2].id==secondId && events[2].type==ObjectEventType::HoverEnter,
        "the next physical row Slot replaces the standalone owner in one hover update");
    f.presentation.advance(at(48));
    check(scale(secondId)>1 && scale(foreignId)>1,
        "the row grows on its first sample while the standalone Slot is still returning");
    f.presentation.advance(at(152));
    check(scale(secondId)==1.25 && scale(foreignId)==1 && !f.presentation.animating(),
        "both tracks finish on their own elapsed-time deadline");
}

#if !defined(HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
void animatedGeometryRehitsStationaryPointer(bool slot) {
    Fixture f;
    auto object=slot?SceneObject::createSlot(foreignId):SceneObject::create(foreignId);
    object.object.x=500;object.object.y=600;object.object.leftClickAllowed=true;
    object.basic.rectangle.emplace();setObjectSize(object,40,40);
    auto& clips=object.basic.animation.emplace().clips;
    clips[AnimationTrigger::Show].effects={{AnimationEffectKind::Move,true,-120,120,0,0,{Ease::Linear,100,240}}};
    clips[AnimationTrigger::HoverEnter].effects={{AnimationEffectKind::Opacity,true,1,0.5,0,0,{Ease::Linear,0,100}}};
    auto& feedback=object.basic.hoverFeedback.emplace();
    feedback.scaleEnabled=feedback.outlineEnabled=feedback.clickEnabled=false;
    feedback.pressEnabled=true;feedback.pressScale=0.8;feedback.press={Ease::Linear,0,100};
    f.append(std::move(object));
    f.refresh();

    InputSystem input;
    input.setHoverPoint(f.screen.toPixels({500,600}));
    std::vector<ObjectEvent> events;
    const auto rehit=[&] {
        input.updateHover(f.hit(*input.hoverPoint(),input.hoveredObject()),[&](ObjectEvent event){events.push_back(event);});
    };
    const auto advance=[&](double time) {
        f.presentation.clearChanges();
        f.presentation.advance(at(time));
        const auto changes=f.presentation.changes();
        if (changes.inputGeometry) rehit();
        return changes;
    };

    rehit();
    check(events.empty(),"the initial physical pointer misses the moving object");
    check(!advance(50).inputGeometry && events.empty(),"the delayed animation target does not move current input");
    check(advance(220).inputGeometry && f.presentation.animating() && input.hoveredObject()==foreignId &&
        events.size()==1 && events.front().type==ObjectEventType::HoverEnter,
        "a moving body reaches a stationary pointer before the animation finishes");
    check(!advance(220).inputGeometry && advance(224).inputGeometry && events.size()==1,
        "repeated and changed geometry samples over the same body do not repeat HoverEnter");
    check(advance(270).inputGeometry && f.presentation.animating() && !input.hoveredObject() &&
        events.size()==2 && events.back().type==ObjectEventType::HoverLeave,
        "a moving body leaves the stationary pointer before the animation finishes");
    check(advance(340).inputGeometry && !f.presentation.animating() && events.size()==2,
        "the terminal transform is detected without repeating HoverLeave");

    f.presentation.synchronizeObjectAnimations(foreignId,at(340));
    const auto opacity=advance(390);
    check(opacity.opacity && !opacity.inputGeometry && events.size()==2,
        "opacity changes do not mark a new input pose");
    advance(440);
    check(f.presentation.pointerDown(foreignId,at(440)),"the animated body admits press feedback");
    const auto press=advance(490);
    check(press.transform && !press.inputGeometry && events.size()==2,
        "press-only geometry does not mark a new hover input pose");
}
#endif

void heterogeneousTransitionsKeepCenter() {
    Fixture f;
    unsigned n=0;
    for (const auto id:{firstId,secondId,thirdId}) {
        auto& feedback=*f.object(id).basic.hoverFeedback;
        feedback.enter={Ease::Out,0,80.0+80*n};feedback.exit={Ease::Out,0,60.0+60*n};++n;
    }
    f.refresh();f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(0));
    const auto centered=[&] {
        const auto a=f.presentation.transform(f.index(firstId),f.world->at(firstId));
        const auto b=f.presentation.transform(f.index(thirdId),f.world->at(thirdId));
        check(std::abs((a.x-40*a.scale+b.x+40*b.scale)/2-600)<1e-8,
            "per-Slot timing differences do not move the row center");
    };
    for (const auto time:{20.0,60.0,100.0,240.0}) { f.presentation.advance(at(time));centered(); }
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,{},true,at(240));
    for (const auto time:{260.0,300.0,360.0,420.0}) { f.presentation.advance(at(time));centered(); }
}

#if !defined(HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
void edgeHighlightReservesTranslatedNeighbors() {
    Fixture f;
    auto& group=*f.object(groupId).slotGroup();
    group.publicPrefab=PublicObjectGroupSettings{"bubble-slot"};
    group.spaceX=0;
    f.object(secondId).object.x=80;
    f.object(thirdId).object.x=160;
    for (const auto id:{firstId,secondId}) f.object(id).basic.hoverFeedback->scaleEnabled=false;
    f.object(thirdId).basic.hoverFeedback->enter={Ease::Out,0,120};
    f.refresh();

    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,thirdId,true,at(0));
    check(f.presentation.animating(),"the edge cell starts an animated expansion");
    for (const auto id:{firstId,secondId}) {
        const auto index=f.index(id);
        const auto& resting=f.world->at(id);
        const auto target=f.presentation.targetTransform(index,resting);
        check(target.x<resting.x && target.scale==resting.scale && f.presentation.transform(index,resting).x==resting.x,
            "edge hover gives an unscaled neighbor a derived translation before the first animation tick");
        check(f.presentation.localTransformed(index),
            "native animation coverage admits a recentered neighbor before its retained visual moves");
    }
}

void publicPrefabGrid(std::string_view prefabId) {
    constexpr auto fourthId=thirdId+1,templateId=fourthId+1;
    Fixture f(Screen{{0,0,1920,1080},96},30);
    auto& group=*f.object(groupId).slotGroup();
    f.object(groupId).object.dragEnabled=true;
    group.countX=group.countY=2;
    group.spaceY=group.spaceX;
    group.templateId=templateId;
    group.cells={{{0,0},firstId},{{1,0},secondId},{{0,1},thirdId},{{1,1},fourthId}};
    group.hoverLayout=SlotHoverLayoutSettings{1,1};
    group.publicPrefab=PublicObjectGroupSettings{std::string(prefabId)};
    auto hidden=SceneObject::createImage(templateId);
    hidden.object.active=false;
    f.append(std::move(hidden));f.graph.connect(groupId,templateId);
    f.append(SceneObject::createImage(fourthId));f.graph.connect(groupId,fourthId);
    std::array<ObjectId,4> ids{firstId,secondId,thirdId,fourthId};
    for (unsigned i=0;i<ids.size();++i) {
        auto object=prefabId=="bubble-slot"?SceneObject::createSlot(ids[i]):SceneObject::createImage(ids[i]);
        if (prefabId=="general-object") object.custom.item.emplace();
        const SlotGridCell coordinate{i%2,i/2};
        if (object.slot()) object.slot()->cell=coordinate;
        object.object.leftClickAllowed=true;
        object.object.x=100*coordinate.x;object.object.y=100*coordinate.y;
        object.basic.rectangle.emplace();setObjectSize(object,80,60);
        if (prefabId!="image-object") {
            auto& feedback=object.basic.hoverFeedback.emplace();
            feedback.scale=1.25;
            feedback.enter={Ease::Out,0,60.0+30*i};
            feedback.exit={Ease::Out,0,70.0+40*i};
        }
        f.object(ids[i])=std::move(object);
    }
    f.refresh();
    const auto first=f.point(0),second=f.point(100),rowGap=f.point(0,50);
    check(f.hit(first)==firstId && f.hit(second,{},PointerTarget::LeftClick)==secondId,
        "public members keep their own hover and left-click identity");
    check(f.hit(second,{},PointerTarget::RightClick)==groupId,
        "public cell right-click uses its group despite disabled member right-click");
    const auto front=f.hit(second,{},PointerTarget::Drag);
    check(front==secondId,"the public cell is the left-button drag surface");
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto drag=resolveDragTarget(f.objects,f.graph,indices,secondId,DragContext{InteractionMode::Edit});
    check(drag.kind==DragKind::Object && drag.object==groupId,
        "a public cell with disabled drag input moves the group in edit mode");
    check(!f.hit(rowGap) && f.hit(rowGap,firstId)==firstId,
        "a public grid bridges successive rows only while a cell hover is already held");

    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(0));
    const auto localCenter=[&](const Object& pose) {
        return unrotateScenePoint({pose.x-500,pose.y-400},f.rotation);
    };
    const auto inspect=[&] {
        double left=1e9,right=-1e9,bottom=1e9,top=-1e9;
        std::array<Object,4> displayed;
        for (unsigned i=0;i<ids.size();++i) {
            const auto id=ids[i];
            displayed[i]=f.presentation.inputTransform(f.index(id),f.world->at(id));
            const auto center=localCenter(displayed[i]);
            const auto halfWidth=40*displayed[i].scale,halfHeight=30*displayed[i].scale;
            left=std::min(left,center.x-halfWidth);right=std::max(right,center.x+halfWidth);
            bottom=std::min(bottom,center.y-halfHeight);top=std::max(top,center.y+halfHeight);
        }
        check(std::abs((left+right)/2-50)<1e-8 && std::abs((bottom+top)/2-50)<1e-8,
            "a public group preserves the two-axis bounds center throughout the transition");
        return displayed;
    };
    for (const auto time:{25.0,65.0,135.0}) { f.presentation.advance(at(time));inspect(); }
    f.presentation.advance(at(250));
    const auto placed=inspect();
    const auto sameAxis=[&](double a,double b) { return std::abs(a-b)<1e-8; };
    check(placed[0].scale>placed[1].scale && sameAxis(placed[1].scale,placed[2].scale) &&
        placed[1].scale>placed[3].scale && placed[3].scale>1,
        "radius two applies cosine falloff to both axes and includes the diagonal");
    const auto origin=localCenter(placed[0]);
    const auto gapX=localCenter(placed[1]).x-origin.x-40*(placed[0].scale+placed[1].scale);
    const auto gapY=localCenter(placed[2]).y-origin.y-30*(placed[0].scale+placed[2].scale);
    check(sameAxis(gapX,0) && sameAxis(gapY,0),"fully highlighted edges use zero extra spacing");

    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,false,at(250));
    const auto restored=inspect();
    check(std::ranges::all_of(restored,[&](const auto& pose) { return sameAxis(pose.scale,1); }),
        "suspending runtime hover restores the ordinary public grid geometry");

    const auto enterEdit=[&](double time) {
        f.presentation.setAnimationAdmission(false,true,at(time));
        f.refresh(time);
        f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(time));
        f.presentation.advance(at(time+250));
    };
    enterEdit(260);
    check(sameAxis(inspect()[1].scale,1),"edit hover leaves adjacent public members at their saved size");
    f.object(groupId).slotGroup()->publicPrefab->hoverEnabled=false;
    f.refresh(520);
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(520));
    check(sameAxis(inspect()[1].scale,1),"the saved policy does not move edit geometry");

    f.presentation.setAnimationAdmission(true,true,at(530));
    f.refresh(530);
    f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,firstId,true,at(530));
    f.presentation.advance(at(780));
    check(inspect()[1].scale>1,"normal mode uses the fixed public group highlight with a saved off value");
    enterEdit(790);
    check(sameAxis(inspect()[1].scale,1) && !f.object(groupId).slotGroup()->publicPrefab->hoverEnabled,
        "reentering edit mode clears existing emphasis and preserves the saved option");
}
#endif

}

int main(int argc,char** argv) {
#if !defined(HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
    if (argc==2 && std::string_view(argv[1])=="--animated-hover-hit-only") {
        animatedGeometryRehitsStationaryPointer(false);animatedGeometryRehitsStationaryPointer(true);
        std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
    }
#endif
    if (argc==2 && std::string_view(argv[1])=="--standalone-handoff-only") {
        standaloneToRowHandoff();
        std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--slot-hover-layout-only") {
        perSlotSettingsAndContinuousLayout();heterogeneousTransitionsKeepCenter();
        componentDisableClearsHoverImmediately();rowShowAndMouseComposition();
        std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
    }
    for (const auto dpi:{96.0,144.0,192.0}) {
        const Screen screen{{0,0,1920,1080},dpi};
        gapAndPhysicalPriority(screen);gapAndPhysicalPriority(screen,30);
    }
    Screen multi{{0,0,1920,1080},96};
    multi.monitors={{L"primary",{0,0,1920,1080},{0,0,1920,1080},96,1,true},
        {L"negative",{-1920,0,0,1080},{-1920,0,0,1080},144,1,false}};
    gapAndPhysicalPriority(multi,0,L"negative");
    blockersAndEligibility();continuationKeepsPhysicalFallbackBarriers();ownedAndLinkedItems();animatedCoverage();
    perSlotSettingsAndContinuousLayout();heterogeneousTransitionsKeepCenter();
    componentDisableClearsHoverImmediately();rowShowAndMouseComposition();standaloneToRowHandoff();
#if !defined(HUD_SLOT_GROUP_HOVER_BASELINE_HEADER)
    animatedGeometryRehitsStationaryPointer(false);animatedGeometryRehitsStationaryPointer(true);
    edgeHighlightReservesTranslatedNeighbors();
    for (const auto prefab:{"image-object","general-object","bubble-slot"}) publicPrefabGrid(prefab);
#endif
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
