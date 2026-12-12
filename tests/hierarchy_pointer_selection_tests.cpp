#include "native/domains/scene/input_system.hpp"
#include "native/item_drop_fixture.hpp"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace hud;
constexpr ObjectId outer=10,middle=20,leaf=30,foreign=90;
int checks{},failures{};
void check(bool value,const char* label) {
    ++checks;if (!value) { ++failures;std::cerr<<"FAIL: "<<label<<'\n'; }
}
ScenePresentation::Clock::time_point at(double milliseconds) {
    return ScenePresentation::Clock::time_point{}+
        std::chrono::duration_cast<ScenePresentation::Clock::duration>(std::chrono::duration<double,std::milli>(milliseconds));
}
void input(SceneObject& object) {
    object.object.leftClickAllowed=object.object.rightClickAllowed=object.object.dragAllowed=true;
    object.object.dragEnabled=object.object.hoverEnabled=true;
}
SceneObject rectangle(ObjectId id,double width,double x=0,double y=0) {
    auto object=SceneObject::create(id);object.basic.rectangle.emplace();setObjectSize(object,width,width);
    object.object.x=x;object.object.y=y;input(object);return object;
}
std::vector<SceneObject> chainObjects() {
    return {rectangle(outer,240,600,400),rectangle(middle,120),rectangle(leaf,40)};
}
struct Fixture {
    Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneLayoutSystem cache;
    ScenePresentation presentation;
    std::shared_ptr<const TransformMap> world;
    std::shared_ptr<const SlotPresentationView> slots;
    explicit Fixture(std::vector<SceneObject> values=chainObjects(),
        std::initializer_list<ObjectLink> links={{outer,middle},{middle,leaf}}):objects(std::move(values)) {
        for (const auto& object:objects) graph.add(object.id);
        for (const auto& edge:links) graph.connect(edge.parent,edge.child);
        refresh();
    }
    SceneObject& object(ObjectId id) {
        const auto found=std::find_if(objects.begin(),objects.end(),[id](const auto& object){return object.id==id;});
        if (found==objects.end()) throw std::runtime_error("missing fixture object");
        return *found;
    }
    std::size_t index(ObjectId id) { return cache.hierarchy(objects,graph).indices.at(id); }
    void refresh() {
        cache.invalidateStructure();world=cache.displayedWorld(objects,graph,screen);
        cache.renderOrder(objects,graph,screen);slots=cache.slotPresentation(objects,graph);
        presentation.synchronize(objects,graph,cache,*world,{},at(0));
        presentation.order(objects,*world,cache.orderRevision());
    }
    Point center(ObjectId id) {
        const auto pose=presentation.transform(index(id),world->at(id));
        return screen.toPixels({pose.x,pose.y});
    }
    std::optional<InputSystem::PresentedHit> hit(Point point,PointerTarget purpose,
        const PointerSelectionContext* selection=nullptr,const std::set<ObjectId>* preferred=nullptr,
        InputExclusionView excluded=nullptr) {
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,purpose,
            excluded,*slots,false,false,InputSystem::AcceptPresentedHit{},std::nullopt,preferred,selection);
    }
    std::optional<ObjectId> target(Point point,PointerTarget purpose,const PointerSelectionContext* selection=nullptr,
        const std::set<ObjectId>* preferred=nullptr) {
        const auto value=hit(point,purpose,selection,preferred);
        return value?std::optional(objects[value->target].id):std::nullopt;
    }
    std::optional<InputSystem::PresentedHit> movingHit(Point point,const PointerSelectionContext& selection) {
        const auto& indices=cache.hierarchy(objects,graph).indices;
        return InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,PointerTarget::Drag,
            nullptr,*slots,false,false,[&](const InputSystem::PresentedHit& candidate) {
                return resolveDragTarget(objects,graph,indices,objects[candidate.target].id,
                    DragContext{InteractionMode::Edit,false,false},objects[candidate.owner].id).kind!=DragKind::None;
            },std::nullopt,nullptr,&selection);
    }
};

void pureRoutingAndPressSession() {
    const auto parent=[](ObjectId id)->std::optional<ObjectId> {
        return id==leaf?std::optional(middle):id==middle?std::optional(outer):std::nullopt;
    };
    const auto covers=[](ObjectId){return true;};
    const auto accepts=[](ObjectId){return true;};
    PointerSelectionContext first{},a{outer},b{middle},c{leaf};
    const auto pick=[&](const PointerSelectionContext& context) {
        return resolveHierarchyPointerTarget(leaf,context,parent,covers,accepts);
    };
    check(pick(first)==leaf && pick(a)==leaf && pick(b)==leaf && pick(c)==leaf,
        "generic ID routing keeps the displayed leaf for every selection anchor");
    check(resolveHierarchyPointerTarget(leaf,a,parent,[](ObjectId id){return id!=middle;},accepts)==leaf,
        "an immediate parent geometry gap stops ascent even when the outer object covers the point");
    check(resolveHierarchyPointerTarget(leaf,a,parent,covers,[](ObjectId id){return id!=middle;})==leaf,
        "a covered permission-disabled level is skipped when entering the next allowed child");
    PointerSelectionSession press;
    check(!press.context(),"an idle pointer-selection session has no hierarchy context");
    press.begin(first);check(press.context() && !press.context()->selected,
        "an active first press is distinct from no hierarchy context");
    press.begin(a);a.selected=middle;
    check(press.context() && press.context()->selected==outer && pick(*press.context())==leaf,
        "press retains its independent anchor snapshot without using it to replace the displayed receiver");
    press.reset();check(!press.context(),"reset retires the press anchor");
    const InputSystem::PresentedHit legacy{2,1};
    check(legacy.physical==2,"existing two-field hit aggregates default physical identity to target");
}

void ordinaryHierarchyAndLegacy() {
    Fixture f;const auto point=f.center(leaf);
    const PointerSelectionContext first{},a{outer},b{middle},c{leaf},unrelated{foreign};
    const auto initial=f.hit(point,PointerTarget::LeftClick,&first);
    check(initial && f.objects[initial->target].id==leaf && f.objects[initial->owner].id==leaf && f.objects[initial->physical].id==leaf,
        "an ordinary hierarchy keeps the frontmost leaf as target owner and physical surface");
    for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Drag}) {
        check(f.target(point,purpose,&a)==leaf && f.target(point,purpose,&b)==leaf && f.target(point,purpose,&c)==leaf,
            "each physical gesture ignores selection ancestry and retains the frontmost leaf");
        check(f.target(point,purpose,&unrelated)==leaf && f.target(point,purpose)==leaf,
            "unrelated anchors and no-context queries use the same frontmost leaf");
    }
    for (const auto purpose:{PointerTarget::Any,PointerTarget::Hover})
        check(f.target(point,purpose,&a)==leaf && f.target(point,purpose)==leaf,
            "selection context never rebinds Any or Hover ownership");
    check(InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),point,nullptr,*f.slots),
        "native capture retains its physical surface policy");
    InputSystem hover;std::vector<ObjectEvent> events;
    for (const auto* selected:{&first,&a,&b,&c})
        hover.updateHover(f.target(point,PointerTarget::Hover,selected),[&](ObjectEvent event){events.push_back(event);});
    check(events.size()==1 && events.front().id==leaf && events.front().type==ObjectEventType::HoverEnter,
        "selection stage changes do not create hover leave or re-enter events");

    f.object(middle).object.width=f.object(middle).object.height=20;f.object(leaf).object.x=80;f.refresh();
    const auto outside=f.center(leaf);
    check(f.target(outside,PointerTarget::LeftClick,&first)==leaf && f.target(outside,PointerTarget::LeftClick,&a)==leaf &&
        f.target(outside,PointerTarget::Drag,&b)==leaf,"an outer covering object cannot bridge a noncovering immediate parent");
    check(f.target(outside,PointerTarget::LeftClick)==leaf,
        "no-context routing also keeps the leaf across noncovering ordinary ancestors");
}

void branchBlockersAndRightFamily() {
    Fixture f;auto cover=rectangle(foreign,40,600,400);cover.object.loadOrder=100;
    f.graph.add(foreign);f.objects.push_back(std::move(cover));f.refresh();
    const auto point=f.center(leaf);const PointerSelectionContext a{outer};const std::set<ObjectId> preferred{outer};
    check(f.target(point,PointerTarget::LeftClick,&a)==foreign && f.target(point,PointerTarget::RightClick,&a)==foreign,
        "a foreground different root blocks hierarchy picking behind it");
    const auto rejected=InputSystem::hitPresentedTarget(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),
        point,PointerTarget::LeftClick,nullptr,*f.slots,false,false,
        [&](const auto& hit){return f.objects[hit.target].id!=foreign;},std::nullopt,nullptr,&a);
    check(!rejected,"rejecting a foreground hierarchy target does not reveal another branch");
    check(f.target(point,PointerTarget::RightClick,&a,&preferred)==foreign,
        "a selected-family preference cannot bypass the foreground right-click receiver");
    check(f.target(point,PointerTarget::RightClick,nullptr,&preferred)==foreign,
        "no-context right-click uses the same foreground receiver despite a preferred family");
    f.graph.connect(outer,foreign);f.object(foreign).object.x=0;f.object(foreign).object.y=0;f.refresh();
    check(f.target(f.center(leaf),PointerTarget::LeftClick,&a)==foreign,
        "a foreground sibling branch selects that branch's next child rather than a lower sibling");
}

void slotItemTypesAndExactDrag() {
    auto values=chainObjects();
    values[1].custom.slot.emplace();values[2].custom.item.emplace();
    Fixture f(std::move(values));const auto point=f.center(leaf);
    const PointerSelectionContext first{},a{outer},b{middle},c{leaf};
    const auto item=f.hit(point,PointerTarget::LeftClick,&b);
    check(f.target(point,PointerTarget::LeftClick,&first)==leaf && f.target(point,PointerTarget::LeftClick,&a)==leaf && item && f.objects[item->target].id==leaf && f.objects[item->owner].id==leaf && f.objects[item->physical].id==leaf && f.target(point,PointerTarget::LeftClick,&c)==leaf,
        "a real owned Item keeps its own painted receiver for every selection anchor");
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    check(graphInputAllowed(f.objects,f.graph,indices,leaf,PointerTarget::LeftClick),
        "ordinary Slot parentage does not veto its owned Item click permission");
    check(f.target(point,PointerTarget::Any,&b)==leaf && f.target(point,PointerTarget::Hover,&b)==leaf,
        "Any and Hover keep the actual owned Item surface without implicit Slot remapping");
    const DragContext exact{InteractionMode::Edit,false,false};
    check(resolveDragTarget(f.objects,f.graph,indices,middle,exact).kind==DragKind::Object &&
        resolveDragTarget(f.objects,f.graph,indices,middle,exact).object==middle,
        "an unmanaged selected Slot does not promote its drag to its Item or an ancestor");
    f.object(leaf).disabledComponents.insert(ComponentType::Item);
    check(resolveDragTarget(f.objects,f.graph,indices,middle,exact).kind==DragKind::None,
        "a Slot with a disabled attached Item is not vacant");
    f.object(leaf).disabledComponents.erase(ComponentType::Item);
    f.object(outer).custom.objectGroup.emplace();f.object(outer).slotGroup()->cells={{{0,0},middle}};f.refresh();
    const auto& current=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto groupMove=resolveDragTarget(f.objects,f.graph,current,middle,exact);
    check(groupMove.kind==DragKind::Object && groupMove.object==outer &&
        !objectDragAllowed(f.objects,f.graph,current,middle),
        "a managed Slot is a drag handle for its group and cannot move independently");
    f.object(outer).object.dragEnabled=false;
    const auto transfer=resolveDragTarget(f.objects,f.graph,current,leaf,exact,middle);
    check(transfer.kind==DragKind::ItemTransfer && transfer.object==leaf,
        "an explicitly selected Item uses its own drag flags independently of parent movement policy");
    f.object(leaf).object.dragAllowed=false;
    // An ordinary owned Item uses its actual leaf receiver, not the legacy displayed-owner override.
    check(resolveDragTarget(f.objects,f.graph,current,leaf,exact).kind==DragKind::None,
        "an owned Item receiver cannot borrow an ordinary parent Slot drag permission");
    f.object(leaf).object.dragAllowed=true;f.object(leaf).object.dragEnabled=false;
    check(resolveDragTarget(f.objects,f.graph,current,leaf,exact,middle).kind==DragKind::None,
        "exact Item drag obeys its own movement lock");
    check(resolveDragTarget(f.objects,f.graph,current,outer,exact).kind==DragKind::None,
        "a selected locked ancestor cannot borrow an unlocked descendant's movement flag");
}

void vacantStandaloneSlotDrag() {
    auto slot=rectangle(middle,80,300,400);
    slot.custom.slot.emplace();
    slot.object.dragEnabled=false;
    Fixture f({std::move(slot)},{});
    const PointerSelectionContext selection{middle};
    const DragContext edit{InteractionMode::Edit,false,false};
    check(!f.movingHit(f.center(middle),selection),"a new vacant Slot starts movement-locked");

    f.object(middle).object.dragEnabled=true;
    const auto pick=f.movingHit(f.center(middle),selection);
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto unlocked=resolveDragTarget(f.objects,f.graph,indices,middle,edit,middle);
    check(pick && f.objects[pick->target].id==middle && f.objects[pick->owner].id==middle &&
        unlocked.kind==DragKind::Object && unlocked.object==middle,
        "unlocking a vacant standalone Slot admits its painted surface for object movement");
    check(resolveDragTarget(f.objects,f.graph,indices,middle,{InteractionMode::Normal}).kind==DragKind::None,
        "an unlocked vacant Slot still has no movement in normal mode");
    check(resolveDragTarget(f.objects,f.graph,indices,middle,edit,middle,foreign).kind==DragKind::None,
        "a vacant linked Slot does not move as a standalone Slot");
    f.object(middle).object.dragAllowed=false;
    check(!f.movingHit(f.center(middle),selection),"a vacant Slot still needs pointer drag permission");
    f.object(middle).object.dragAllowed=true;
    f.object(middle).object.dragEnabled=false;
    check(!f.movingHit(f.center(middle),selection),"relocking a vacant Slot stops object movement");
}

void linkedDisplayAncestry() {
    constexpr ObjectId source=400,sourceSlot=401,item=402,display=500,surface=501;
    auto sourceObject=rectangle(source,180,1100,400);sourceObject.custom.objectGroup.emplace();
    sourceObject.slotGroup()->cells={{{0,0},sourceSlot}};
    auto displayObject=rectangle(display,180,300,400);displayObject.custom.objectGroup.emplace();
    displayObject.slotGroup()->cells={{{0,0},surface}};
    displayObject.custom.slotPresentation=SlotPresentationComponent{source,true,1.4};
    auto sourceCell=rectangle(sourceSlot,40);sourceCell.custom.slot.emplace();
    sourceCell.object.leftClickAllowed=sourceCell.object.dragAllowed=sourceCell.object.rightClickAllowed=false;
    auto content=rectangle(item,100);content.custom.item.emplace();
    auto displayCell=rectangle(surface,40);displayCell.custom.slot.emplace();
    Fixture f({sourceObject,sourceCell,content,displayObject,displayCell},{{source,sourceSlot},{sourceSlot,item},{display,surface}});
    const PointerSelectionContext first{},selectedDisplay{display},selectedSlot{surface},selectedItem{item},selectedSource{source};
    const auto point=f.screen.toPixels({300,400});
    check(f.target(point,PointerTarget::LeftClick,&first)==surface && f.target(point,PointerTarget::LeftClick,&selectedDisplay)==surface,
        "linked content uses its destination Slot receiver without selection ancestry stepping");
    const auto picked=f.hit(point,PointerTarget::LeftClick,&selectedSlot);
    check(picked && f.objects[picked->target].id==surface && f.objects[picked->physical].id==surface && f.objects[picked->owner].id==surface && f.target(point,PointerTarget::LeftClick,&selectedItem)==surface,
        "linked Item paint remains a derived destination Slot surface rather than a source Item receiver");
    check(f.target(point,PointerTarget::LeftClick,&selectedSource)==surface,
        "selecting a source Group cannot replace the linked destination Slot receiver");
    const auto rim=f.screen.toPixels({350,400});
    check(f.target(rim,PointerTarget::LeftClick,&selectedDisplay)==surface,
        "linked content outside the Slot handle still uses its destination Slot receiver");
    const std::set<ObjectId> excluded{item};
    const auto withoutItem=f.hit(point,PointerTarget::LeftClick,&selectedSlot,nullptr,&excluded);
    check(withoutItem && f.objects[withoutItem->physical].id==surface && f.objects[withoutItem->target].id==surface,
        "exclusions remove the original Item surface before hierarchy routing");

    f.object(source).slotGroup()->publicPrefab.emplace().prefabId="bubble-slot";
    f.object(display).slotGroup()->publicPrefab.emplace().prefabId="bubble-slot";
    f.refresh();
    auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto linked=f.hit(point,PointerTarget::LeftClick,&selectedSource);
    const auto member=publicObjectGroupClickSelection(f.objects,f.graph,indices,surface,surface);
    check(linked && f.objects[linked->physical].id==surface && member && member->group==display && member->target==surface,
        "linked input selects the displayed Slot even when the original Item's bundle is already selected");
}

void lockedAncestorsAndReceivingSlots() {
    constexpr ObjectId emptySlot=40;
    auto values=chainObjects();
    values[0].custom.objectGroup.emplace();values[0].slotGroup()->cells={{{0,0},middle},{{1,0},emptySlot}};
    values[0].object.leftClickAllowed=false;values[0].object.dragEnabled=false;
    values[1].custom.slot.emplace();values[1].object.dragEnabled=false;
    values[2].custom.item.emplace();values[2].object.leftClickAllowed=false;
    auto empty=rectangle(emptySlot,50,80);empty.custom.slot.emplace();empty.object.dragEnabled=false;
    values.push_back(std::move(empty));
    Fixture f(std::move(values),{{outer,middle},{middle,leaf},{outer,emptySlot}});
    const PointerSelectionContext selection{};const auto point=f.center(leaf);
    const auto left=f.hit(point,PointerTarget::LeftClick,&selection);
    const auto drag=f.movingHit(point,selection);
    check(left && drag && f.objects[left->target].id==middle && f.objects[drag->target].id==middle && left->physical==drag->physical && f.objects[drag->physical].id==middle && f.objects[left->owner].id==middle && f.objects[drag->owner].id==middle,
        "a left-disabled Item exposes the painted Slot behind it for both click and transfer admission");
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    check(f.object(outer).object.dragAllowed && !f.object(outer).object.dragEnabled && f.object(middle).object.dragAllowed && !f.object(middle).object.dragEnabled && drag && f.objects[drag->target].id==middle && resolveDragTarget(f.objects,f.graph,indices,middle,DragContext{InteractionMode::Edit,false,false},middle).kind==DragKind::ItemTransfer,
        "a fixed Slot can explicitly admit an Item transfer while its own container movement stays locked");
    check(graphInputAllowed(f.objects,f.graph,indices,emptySlot,PointerTarget::Drag) &&
        resolveDragTarget(f.objects,f.graph,indices,emptySlot,
            DragContext{InteractionMode::Edit,false,false},emptySlot).kind==DragKind::None,
        "a fixed Slot keeps Drag receiving permission while its own movement remains disabled");
    f.object(emptySlot).object.dragEnabled=true;
    check(resolveDragTarget(f.objects,f.graph,indices,emptySlot,{InteractionMode::Edit},emptySlot).kind==DragKind::None,
        "a vacant managed cell cannot move independently even when its saved flag allows movement");
    f.object(emptySlot).object.dragEnabled=false;
    ItemManager manager;ItemDragState state;state.item=leaf;state.slot=middle;state.members.insert(leaf);
    manager.beginDrag(std::move(state));
    const auto drop=test::itemDropAtBody(manager,f.center(emptySlot),f.center(emptySlot),f.objects,f.graph,f.cache,
        f.presentation,f.screen,*f.world,f.index(emptySlot),*f.slots);
    check(drop && drop->object==emptySlot && drop->surface==emptySlot,
        "an empty fixed Slot with Drag receiving permission remains an actual ItemManager drop target");

    auto blocker=rectangle(foreign,40,600,400);blocker.object.loadOrder=100;blocker.object.dragEnabled=false;
    blocker.object.leftClickAllowed=blocker.object.rightClickAllowed=false;
    f.graph.add(foreign);f.objects.push_back(std::move(blocker));f.refresh();
    // This manually injected drag-only raw fixture has no effective pointer admission; new persisted drag-only declarations remain invalid.
    check(f.movingHit(f.center(leaf),selection) && f.objects[f.movingHit(f.center(leaf),selection)->target].id==middle,
        "a left-and-right-click-disabled foreground has no admitted pointer surface and passes to the Slot receiver");
}

void ownInputCaptureAdmission() {
    const auto disable=[](SceneObject& object) {
        object.object.leftClickAllowed=object.object.rightClickAllowed=object.object.dragAllowed=false;
    };
    const auto verify=[&](Fixture& f,ObjectId raw,ObjectId owner,Point point) {
        const PointerSelectionContext selection{};
        const InputSystem::PresentedHit candidate{f.index(raw),f.index(owner)};
        check(!InputSystem::captureAllowed(candidate,f.objects,f.graph,f.cache,f.presentation),
            "null-context region admission retains the all-off Slot owner's legacy denial");
        check(!InputSystem::captureAllowed(candidate,f.objects,f.graph,f.cache,f.presentation,nullptr,InputSystem::AcceptPresentedHit{},&selection),
            "selection context cannot grant broad capture to an all-off displayed receiver");
        check(!InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),
            point,nullptr,*f.slots),"null-context point admission retains the all-off Slot owner's legacy denial");
        check(!InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),point,nullptr,*f.slots,InputSystem::AcceptPresentedHit{},std::nullopt,&selection),
            "selection context cannot turn drag-only flags into native point admission");
        const auto drag=f.movingHit(point,selection);
        check(!drag,
            "drag-only raw flags with left click disabled do not start a pointer gesture");
        check(!f.target(point,PointerTarget::Any,&selection) && !f.target(point,PointerTarget::Hover,&selection),
            "exact capture admission does not rebind the legacy Any or Hover target");
        const std::set<ObjectId> excluded{raw};
        check(!InputSystem::captureAllowed(candidate,f.objects,f.graph,f.cache,f.presentation,&excluded,
            InputSystem::AcceptPresentedHit{},&selection) &&
            !InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),
                point,&excluded,*f.slots,InputSystem::AcceptPresentedHit{},std::nullopt,&selection),
            "exact region and point admission both retain raw leaf exclusions");
    };
    for (const auto item:{false,true}) {
        auto values=chainObjects();
        values[1].custom.slot.emplace();if (item) values[2].custom.item.emplace();
        disable(values[0]);disable(values[1]);disable(values[2]);values[2].object.dragAllowed=true;
        Fixture f(std::move(values));verify(f,leaf,middle,f.center(leaf));
    }
    constexpr ObjectId source=400,sourceSlot=401,item=402,display=500,surface=501;
    auto sourceObject=rectangle(source,180,1100,400);sourceObject.custom.objectGroup.emplace();
    sourceObject.slotGroup()->cells={{{0,0},sourceSlot}};
    auto displayObject=rectangle(display,180,300,400);displayObject.custom.objectGroup.emplace();
    displayObject.slotGroup()->cells={{{0,0},surface}};
    displayObject.custom.slotPresentation=SlotPresentationComponent{source,true,1.4};
    auto sourceCell=rectangle(sourceSlot,40);sourceCell.custom.slot.emplace();
    auto content=rectangle(item,100);content.custom.item.emplace();
    auto displayCell=rectangle(surface,40);displayCell.custom.slot.emplace();
    for (auto* object:{&sourceObject,&sourceCell,&content,&displayObject,&displayCell}) disable(*object);
    content.object.dragAllowed=true;
    Fixture alias({sourceObject,sourceCell,content,displayObject,displayCell},
        {{source,sourceSlot},{sourceSlot,item},{display,surface}});
    verify(alias,item,surface,alias.screen.toPixels({300,400}));

    const PointerSelectionContext selection{};
    auto values=chainObjects();values[1].custom.slot.emplace();values[2].custom.item.emplace();
    disable(values[1]);disable(values[2]);values[2].object.x=200;
    Fixture gap(std::move(values));
    const InputSystem::PresentedHit candidate{gap.index(leaf),gap.index(middle)};
    check(!InputSystem::captureAllowed(candidate,gap.objects,gap.graph,gap.cache,gap.presentation,nullptr,InputSystem::AcceptPresentedHit{},&selection) && !InputSystem::capturesPresentedPoint(gap.objects,gap.graph,gap.cache,gap.presentation,gap.screen,gap.world.get(),gap.center(leaf),nullptr,*gap.slots,InputSystem::AcceptPresentedHit{},std::nullopt,&selection),
        "both conservative and point admission reject the all-off receiver without an ancestry bypass");

    auto blocker=rectangle(foreign,40,300,400);blocker.object.loadOrder=100;
    alias.graph.add(foreign);alias.objects.push_back(std::move(blocker));alias.refresh();
    check(!InputSystem::capturesPresentedPoint(alias.objects,alias.graph,alias.cache,alias.presentation,alias.screen,alias.world.get(),
        alias.screen.toPixels({300,400}),nullptr,*alias.slots,
        [&](const InputSystem::PresentedHit& proposed){return alias.objects[proposed.target].id==item;},
        std::nullopt,&selection),"exact point rejection preserves a different foreground branch as a blocker");
}

void ownInputDropForeground() {
    constexpr ObjectId source=400,sourceSlot=401,item=402,display=500,surface=501,behind=700,behindItem=701,moving=800;
    const auto disable=[](SceneObject& object) {
        object.object.leftClickAllowed=object.object.rightClickAllowed=object.object.dragAllowed=false;
    };
    for (const auto linked:{false,true}) {
        const auto raw=linked?item:leaf,owner=linked?surface:middle;
        const auto x=linked?300.0:600.0;
        auto values=chainObjects();values[1].custom.slot.emplace();values[2].custom.item.emplace();
        for (auto& object:values) disable(object);
        values[2].object.dragAllowed=true;
        if (linked) {
            auto sourceObject=rectangle(source,180,1100,400);sourceObject.custom.objectGroup.emplace();
            sourceObject.slotGroup()->cells={{{0,0},sourceSlot}};
            auto displayObject=rectangle(display,180,x,400);displayObject.custom.objectGroup.emplace();
            displayObject.slotGroup()->cells={{{0,0},surface}};
            displayObject.custom.slotPresentation=SlotPresentationComponent{source,true,1.4};
            auto sourceCell=rectangle(sourceSlot,40);sourceCell.custom.slot.emplace();
            auto content=rectangle(item,100);content.custom.item.emplace();
            auto displayCell=rectangle(surface,40);displayCell.custom.slot.emplace();
            for (auto* object:{&sourceObject,&sourceCell,&content,&displayObject,&displayCell}) disable(*object);
            content.object.dragAllowed=true;
            values={sourceObject,sourceCell,content,displayObject,displayCell};
        }
        // The pointer misses the lower Slot by 15 px. The dragged body reaches it.
        auto lower=rectangle(behind,60,x+45,400);lower.custom.slot.emplace();lower.object.loadOrder=-50;
        auto dragged=rectangle(moving,40,1500,400);dragged.custom.item.emplace();
        values.push_back(std::move(lower));values.push_back(std::move(dragged));
        Fixture f(std::move(values),linked?std::initializer_list<ObjectLink>{{source,sourceSlot},{sourceSlot,item},{display,surface}}:
            std::initializer_list<ObjectLink>{{outer,middle},{middle,leaf}});
        ItemManager manager;ItemDragState state;state.item=moving;state.members.insert(moving);manager.beginDrag(std::move(state));
        const auto point=f.screen.toPixels({x,400});const PointerSelectionContext selection{};
        const auto& members=manager.drag()->members;
        const auto legacy=f.hit(point,PointerTarget::Any,nullptr,nullptr,&members);
        const auto foreground=InputSystem::hitHierarchyPresentedTarget(f.objects,f.graph,f.cache,f.presentation,f.screen,f.world.get(),
            point,PointerTarget::Any,&members,*f.slots,selection,nullptr,InputSystem::AcceptPresentedHit{});
        check(!legacy && !foreground,
            "all-off and drag-only generic or linked surfaces admit no internal foreground receiver");
        check(!test::itemDropAtBody(manager,point,point,f.objects,f.graph,f.cache,f.presentation,f.screen,*f.world,
            std::nullopt,*f.slots),"an empty Slot requires body overlap even without a foreground blocker");
        const auto empty=test::itemDropAtBody(manager,point,point,f.objects,f.graph,f.cache,f.presentation,f.screen,*f.world,
            std::nullopt,*f.slots,20);
        check(empty && empty->object==behind && empty->kind==ItemDropKind::EmptySlot,
            "an empty Slot receives the dragged body with the pointer outside");

        auto occupant=rectangle(behindItem,16);occupant.custom.item.emplace();
        f.graph.add(behindItem);
        f.objects.push_back(std::move(occupant));
        check(f.graph.connect(behind,behindItem),"the nearby Slot can become an occupied swap target");
        f.refresh();
        const auto unguarded=test::itemDropAtBody(manager,point,point,f.objects,f.graph,f.cache,f.presentation,f.screen,*f.world,
            std::nullopt,*f.slots,20);
        check(unguarded && unguarded->object==behind && unguarded->kind==ItemDropKind::Slot,
            "an occupied Slot stays eligible for a swap when the dragged body overlaps");
        const auto guarded=test::itemDropAtBody(manager,point,point,f.objects,f.graph,f.cache,f.presentation,f.screen,*f.world,
            foreground?std::optional(foreground->owner):std::nullopt,*f.slots,20);
        check(guarded && guarded->object==behind && !graphInputAllowed(f.objects,f.graph,f.cache.hierarchy(f.objects,f.graph).indices,owner,PointerTarget::Drag),
            "an input-transparent foreground keeps the independent nearby Slot drop target eligible");
    }
}

void publicObjectGroupClickSelectionKeepsRawReceiver() {
    constexpr ObjectId firstGroup=110,firstCell=111,slot=112,item=113,secondGroup=120,secondCell=121;
    auto first=SceneObject::createGroup(firstGroup);input(first);first.object.x=300;first.object.y=400;
    first.slotGroup()->publicPrefab.emplace().prefabId="image-object";
    first.slotGroup()->countX=2;first.slotGroup()->cells={{{0,0},firstCell},{{1,0},slot}};
    auto second=SceneObject::createGroup(secondGroup);input(second);second.object.x=900;second.object.y=400;
    second.slotGroup()->publicPrefab.emplace().prefabId="image-object";
    second.slotGroup()->cells={{{0,0},secondCell}};
    auto slotObject=rectangle(slot,60,175);slotObject.custom.slot.emplace().cell=SlotGridCell{1,0};
    auto itemObject=rectangle(item,30);itemObject.custom.item.emplace();itemObject.object.loadOrder=4;
    Fixture f({std::move(first),rectangle(firstCell,60),std::move(slotObject),std::move(itemObject),
        std::move(second),rectangle(secondCell,60)},{{firstGroup,firstCell},{firstGroup,slot},{slot,item},{secondGroup,secondCell}});
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto choose=[&](ObjectId surface,ObjectId admitted) {
        const auto result=publicObjectGroupClickSelection(f.objects,f.graph,indices,surface,admitted);
        return result?std::optional(result->target):std::nullopt;
    };
    check(choose(firstCell,firstCell)==firstCell,"a managed-cell click keeps the actual admitted cell");
    check(choose(item,item)==item,"an exposed Item keeps its literal input receiver");
    check(choose(item,slot)==slot,"an Item with only Slot admission uses the existing Slot editor");
    check(choose(secondCell,secondCell)==secondCell,"a click in another bundle keeps its own input receiver");
    check(!choose(firstCell,firstGroup),"a click without a distinct admitted member requires no member selection routing");
    check(!choose(item,secondCell),"a different paint-order input family cannot pick a public group member");

    const auto down=f.hit(f.center(firstCell),PointerTarget::LeftClick);
    const auto move=f.hit(f.center(item),PointerTarget::LeftClick);
    check(down && f.objects[down->owner].id==firstCell,"left press remains bound to the accepted cell before group selection");
    check(move && f.objects[move->owner].id==item,"left release reports the actual second receiver rather than the common group");
    if (down && move) {
        InputSystem gestures;
        gestures.beginClick(f.objects[down->owner].id);
        check(!gestures.releaseClick(f.objects[move->owner].id),"crossing cells cancels the click even inside one public group");
    }
    const DragContext edit{InteractionMode::Edit};
    const auto drag=[&](ObjectId surface,DragContext context) {
        return resolveDragTarget(f.objects,f.graph,indices,surface,context,surface);
    };
    const auto unlocked=drag(slot,edit);
    check(unlocked.kind==DragKind::Object && unlocked.object==firstGroup,"an unlocked public group moves as a whole");
    f.object(firstGroup).object.dragEnabled=false;
    const auto transfer=drag(slot,edit);
    check(transfer.kind==DragKind::ItemTransfer && transfer.object==item,"a locked public group keeps explicitly enabled Slot item transfer");
    check(drag(slot,{InteractionMode::Edit,true}).kind==DragKind::None &&
        drag(slot,{InteractionMode::Edit,false,true}).kind==DragKind::None &&
        drag(slot,{InteractionMode::Normal}).kind==DragKind::None,"selection, isolation and normal mode still suppress item transfer");
    f.object(slot).object.dragAllowed=false;
    f.object(firstCell).custom.item.emplace();
    check(drag(slot,edit).kind==DragKind::None && drag(firstCell,edit).kind==DragKind::None,
        "locked public groups respect Slot input permission and never move an individual managed cell");
    f.object(firstGroup).object.blockEditInput=true;
    f.object(secondGroup).slotGroup()->publicPrefab.reset();
    f.object(secondGroup).slotGroup()->fixedCells=true;
    check(!selectablePublicPrefabPointerGroup(f.object(firstGroup)) &&
        !selectablePublicPrefabPointerGroup(f.object(secondGroup)) &&
        choose(firstCell,firstCell)==firstCell && choose(secondCell,secondCell)==secondCell,
        "a blocked root and a fixed authored grid retain their existing admitted member selection");
}

void lockedPublicSlotGroupGestures() {
    constexpr ObjectId groupId=110,templateId=111,source=112,incoming=113,destination=114,outgoing=115;
    auto group=SceneObject::createGroup(groupId);
    input(group);group.object.x=600;group.object.y=400;
    auto& grid=*group.slotGroup();
    grid.publicPrefab.emplace().prefabId="bubble-slot";
    grid.templateId=templateId;grid.countX=2;grid.cells={{{0,0},source},{{1,0},destination}};
    const auto member=[](SceneObject object) {
        object.object.dragAllowed=object.object.rightClickAllowed=object.object.dragEnabled=false;
        return object;
    };
    auto slotTemplate=member(rectangle(templateId,72));
    slotTemplate.custom.slot.emplace();slotTemplate.object.active=false;
    auto firstSlot=member(rectangle(source,72,-70));firstSlot.custom.slot.emplace().cell=SlotGridCell{0,0};
    auto lastSlot=member(rectangle(destination,72,70));lastSlot.custom.slot.emplace().cell=SlotGridCell{1,0};
    auto firstItem=member(rectangle(incoming,48));firstItem.custom.item.emplace();firstItem.object.loadOrder=4;
    auto lastItem=member(rectangle(outgoing,48));lastItem.custom.item.emplace();lastItem.object.loadOrder=5;
    Fixture f({group,slotTemplate,firstSlot,firstItem,lastSlot,lastItem},
        {{groupId,templateId},{groupId,source},{source,incoming},{groupId,destination},{destination,outgoing}});
    const auto from=f.center(incoming),to=f.center(outgoing);
    const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
    const auto resolve=[&](const InputSystem::PresentedHit& hit) {
        return resolveDragTarget(f.objects,f.graph,indices,f.objects[hit.target].id,
            DragContext{InteractionMode::Edit},f.objects[hit.owner].id);
    };
    const auto press=f.hit(from,PointerTarget::LeftClick);
    const auto handle=f.hit(from,PointerTarget::Drag);
    check(press && handle && f.objects[press->physical].id==incoming,
        "generated Item is the front surface over its public Slot");
    if (!press || !handle) return;
    const auto groupMove=resolve(*handle);
    check(groupMove.kind==DragKind::Object && groupMove.object==groupId,
        "pressing the Item in an unlocked public Slot moves the group");
    f.object(groupId).object.dragEnabled=false;
    const auto transfer=resolve(*handle);
    check(transfer.kind==DragKind::ItemTransfer && transfer.object==incoming,
        "locking the public Slot group admits its generated Item for transfer");
    if (transfer.kind!=DragKind::ItemTransfer) return;

    InputSystem inputSystem;
    const auto receiver=f.objects[press->owner].id;
    const auto& itemPose=f.world->at(transfer.object);
    inputSystem.beginClick(receiver);
    inputSystem.beginAuthorizedDrag(itemPose,from,f.screen,4,4,false);
    inputSystem.moveDrag(from);
    const auto clicked=inputSystem.releaseClick(receiver);
    const auto selection=publicObjectGroupClickSelection(f.objects,f.graph,indices,receiver,source);
    check(inputSystem.dragActive() && !inputSystem.actualDrag() && clicked==receiver &&
        selection && selection->target==source,
        "an admitted transfer below the drag threshold keeps the individual Slot click");
    inputSystem.cancelDrag();

    inputSystem.beginAuthorizedDrag(itemPose,from,f.screen,4,4,false);
    const auto preview=inputSystem.moveDrag(to);
    check(inputSystem.actualDrag(), "an admitted transfer moves even with the generated Item's saved movement disabled");
    if (!inputSystem.actualDrag()) return;
    check(!preview.dragEnabled && preview.x!=itemPose.x, "gesture preserves the Item setting while translating its pose");
    ItemDragState state;
    state.item=incoming;state.slot=state.parent=source;state.local=f.object(incoming).object;state.world=itemPose;
    state.members.insert(incoming);
    const auto foreground=InputSystem::hitItemDropForeground(f.objects,f.graph,f.cache,f.presentation,
        f.screen,f.world.get(),to,&state.members,*f.slots);
    check(foreground && f.objects[foreground->physical].id==outgoing,
        "the other public Slot's Item is the drop foreground");
    if (!foreground) return;
    const auto foregroundId=f.objects[foreground->target].id;
    const auto dropSlot=activeItemSlot(f.objects,f.graph,indices,foregroundId).value_or(foregroundId);
    ItemManager manager;
    manager.beginDrag(std::move(state));
    const auto drop=test::itemDropAtBody(manager,to,to,f.objects,f.graph,f.cache,f.presentation,f.screen,*f.world,
        indices.at(dropSlot),*f.slots);
    check(drop && drop->object==destination,"the locked public Slot accepts the drop");
    if (!drop) return;
    const auto plan=ItemManager::planItemTransfer(f.objects,f.graph,indices,*f.world,*manager.drag(),drop->object,preview);
    check(plan && plan->graph.parent(incoming)==destination && plan->graph.parent(outgoing)==source,
        "dragging to another occupied public Slot swaps both Item attachments");
}

void currentPresentedGeometry() {
    Fixture rotated;rotated.object(outer).object.rotation=35;rotated.refresh();
    const PointerSelectionContext a{outer};
    check(rotated.target(rotated.center(leaf),PointerTarget::LeftClick,&a)==leaf,
        "paint-order picking keeps the displayed rotated leaf geometry");
    Fixture animated;
    animated.object(outer).basic.animation.emplace();
    AnimationEffect move;move.kind=AnimationEffectKind::Move;move.from=0;move.to=300;
    move.transition=TransitionProfile{Ease::Linear,0,1000};
    animated.object(outer).basic.animation->clips[AnimationTrigger::HoverEnter].effects={move};
    animated.presentation.invalidate();animated.refresh();
    // Trigger the actual Move owner; the unchanged midpoint assertions verify inherited child geometry.
    animated.presentation.synchronizeObjectAnimations(outer,at(0));
    animated.presentation.advance(at(500));animated.presentation.order(animated.objects,*animated.world,animated.cache.orderRevision());
    const auto shown=animated.presentation.transform(animated.index(leaf),animated.world->at(leaf));
    check(std::abs(shown.x-animated.world->at(leaf).x-150)<1e-8,
        "the explicit Move clip reaches its independently expected 500ms midpoint");
    check(std::abs(shown.x-animated.world->at(leaf).x)>40,
        "animated fixture separates current displayed pose from stored target geometry");
    check(animated.target(animated.screen.toPixels({shown.x,shown.y}),PointerTarget::LeftClick,&a)==leaf,
        "paint-order picking uses the current displayed leaf geometry during movement");
}
}

int main() {
    pureRoutingAndPressSession();ordinaryHierarchyAndLegacy();branchBlockersAndRightFamily();
    slotItemTypesAndExactDrag();vacantStandaloneSlotDrag();linkedDisplayAncestry();lockedAncestorsAndReceivingSlots();ownInputCaptureAdmission();ownInputDropForeground();
    publicObjectGroupClickSelectionKeepsRawReceiver();lockedPublicSlotGroupGestures();currentPresentedGeometry();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
