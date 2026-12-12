#include "native/domains/scene/input_system.hpp"
#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <malloc.h>
#include <new>
#include <stdexcept>

namespace {
std::atomic<bool> countAllocations{};
std::atomic<std::uint64_t> allocations{};
void allocation() {
    if (countAllocations.load(std::memory_order_relaxed)) allocations.fetch_add(1,std::memory_order_relaxed);
}
}

// As in slot_hover_cost_tests, count only the warmed read-only query window.
void* operator new(std::size_t size) {
    allocation();if (auto* value=std::malloc(size?size:1)) return value;throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value,std::size_t) noexcept { std::free(value); }
void operator delete[](void* value,std::size_t) noexcept { std::free(value); }
void* operator new(std::size_t size,std::align_val_t align) {
    allocation();if (auto* value=_aligned_malloc(size?size:1,static_cast<std::size_t>(align))) return value;throw std::bad_alloc();
}
void* operator new[](std::size_t size,std::align_val_t align) { return ::operator new(size,align); }
void operator delete(void* value,std::align_val_t) noexcept { _aligned_free(value); }
void operator delete[](void* value,std::align_val_t) noexcept { _aligned_free(value); }
void operator delete(void* value,std::size_t,std::align_val_t) noexcept { _aligned_free(value); }
void operator delete[](void* value,std::size_t,std::align_val_t) noexcept { _aligned_free(value); }

namespace {
using namespace hud;
using Snapshot=std::shared_ptr<const SlotPresentationView>;
constexpr ObjectId sourceGroup=100,sourceFirst=101,sourceSecond=102;
constexpr ObjectId displayGroup=200,displayFirst=201,displaySecond=202;
constexpr ObjectId firstItem=301,secondItem=302,ordinary=900,ordinaryChild=901;
int checks{},failures{};
void check(bool value,const char* label) {
    ++checks;if (!value) { ++failures;std::cerr<<"FAIL: "<<label<<'\n'; }
}

struct Fixture {
    Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneLayoutSystem cache;

    explicit Fixture(bool policy=true) {
        auto source=SceneObject::createGroup(sourceGroup);
        auto display=SceneObject::createGroup(displayGroup);
        source.object.x=1000;source.object.y=400;display.object.x=300;display.object.y=400;
        for (auto* group:{source.slotGroup(),display.slotGroup()}) {
            group->countX=2;group->cells={{{0,0},group==source.slotGroup()?sourceFirst:displayFirst},
                {{1,0},group==source.slotGroup()?sourceSecond:displaySecond}};
        }
        if (policy) display.custom.slotPresentation=SlotPresentationComponent{sourceGroup,true,1.5};
        auto a=SceneObject::createSlot(sourceFirst),b=SceneObject::createSlot(sourceSecond);
        auto c=SceneObject::createSlot(displayFirst),d=SceneObject::createSlot(displaySecond);
        for (auto* slot:{&a,&b,&c,&d}) {
            slot->object.leftClickAllowed=true;slot->object.hoverEnabled=true;
            slot->basic.rectangle.emplace();setObjectSize(*slot,60,60);
        }
        b.object.x=d.object.x=80;
        auto item=SceneObject::createItem(firstItem);item.basic.rectangle.emplace();setObjectSize(item,40,40);
        auto next=SceneObject::createItem(secondItem);next.basic.rectangle.emplace();setObjectSize(next,40,40);
        // Deliberately not ID or hierarchy order: the builder borrows the
        // hierarchy's current indices rather than building a second ID map.
        objects={item,c,source,SceneObject::create(ordinaryChild),d,b,display,a,next,SceneObject::create(ordinary)};
        for (auto& object:objects) { graph.add(object.id); }
        graph.connect(sourceGroup,sourceFirst);graph.connect(sourceGroup,sourceSecond);
        graph.connect(displayGroup,displayFirst);graph.connect(displayGroup,displaySecond);
        graph.connect(sourceFirst,firstItem);graph.connect(ordinary,ordinaryChild);
    }
    SceneObject& object(ObjectId id) {
        const auto found=std::find_if(objects.begin(),objects.end(),[id](const auto& object){return object.id==id;});
        if (found==objects.end()) throw std::runtime_error("missing fixture object");
        return *found;
    }
    Snapshot snapshot() { return cache.slotPresentation(objects,graph); }
    void append(SceneObject object) { graph.add(object.id);objects.push_back(std::move(object)); }
    void erase(ObjectId id) {
        graph.remove(id);std::erase_if(objects,[id](const auto& object){return object.id==id;});
    }
    void agreesWithBuilder(const Snapshot& snapshot) {
        const auto expected=SlotPresentationSystem::resolve(objects,graph);
        check(snapshot->linkedSlots==expected.linkedSlots && snapshot->itemScales==expected.itemScales,
            "cached policy preserves standalone resolver output");
        for (const auto& object:objects)
            check(snapshot->sourceSlot(object.id)==expected.sourceSlot(object.id) &&
                snapshot->itemScale(object.id)==expected.itemScale(object.id),
                "prepared index and per-Slot scales match the resolver");
    }
};

void initialPolicyAndSharedConsumers() {
    Fixture f;
    f.object(displayFirst).object.rotation=45;
    f.object(displayFirst).object.rightClickAllowed=true;
    f.object(displayFirst).object.dragAllowed=true;
    setObjectSize(f.object(displayFirst),30,30);
    setObjectSize(f.object(firstItem),60,60);
    check(f.cache.slotPresentationRevision()==0 && f.cache.slotPresentationRebuilds()==0,
        "policy construction is lazy");
    const auto initial=f.snapshot();
    check(initial && initial->sourceSlotIndexPrepared && initial->linkedSlots.size()==2 &&
        initial->sourceSlot(displayFirst)==sourceFirst && initial->sourceSlot(displaySecond)==sourceSecond &&
        initial->itemScale(displayFirst)==1.5 && initial->itemScale(displaySecond)==1.5,
        "initial snapshot independently resolves both linked surfaces and scales");
    check(f.cache.slotPresentationRevision()==1 && f.cache.slotPresentationRebuilds()==1 &&
        f.cache.slotPresentationProjectionChecks()==1,"initial lazy acquisition records one check and build");
    f.agreesWithBuilder(initial);

    const auto world=f.cache.displayedWorld(f.objects,f.graph,f.screen);
    ScenePresentation presentation;
    f.cache.renderOrder(f.objects,f.graph,f.screen);
    presentation.synchronize(f.objects,f.graph,f.cache,*world,{},{});
    const auto input=f.snapshot();
    const auto point=f.screen.toPixels({300,400});
    const auto hit=InputSystem::hitPresentedTarget(f.objects,f.graph,f.cache,presentation,f.screen,world.get(),
        point,PointerTarget::Hover,nullptr,*input);
    const auto capture=f.snapshot();
    check(hit && f.objects[hit->owner].id==displayFirst &&
        f.objects[hit->physical].id==displayFirst && f.objects[hit->bodySource].id==firstItem &&
        InputSystem::capturesPresentedPoint(f.objects,f.graph,f.cache,presentation,f.screen,world.get(),point,nullptr,*capture),
        "point queries keep the displayed Slot receiver and the actual linked Item body");
    const auto allowed=[&](const InputSystem::PresentedHit& candidate) {
        return !InputSystem::editInputBlocked(candidate,f.objects);
    };
    const auto editHit=[&](Point at,PointerTarget purpose) {
        return InputSystem::hitPresentedTarget(f.objects,f.graph,f.cache,presentation,f.screen,world.get(),at,
            purpose,nullptr,*input,false,true,allowed,std::nullopt,
            nullptr,nullptr,InputSystem::PointCoverage::EditorBounds);
    };
    const auto protrusion=f.screen.toPixels({328,428});
    const auto outsideRotation=f.screen.toPixels({352,452});
    const auto slotBody=objectGeometry(f.object(displayFirst),world->at(displayFirst),f.screen);
    check(slotBody && !containsGeometry(*slotBody,protrusion,f.screen),
        "the test point lies outside the rotated Slot");
    check(editHit(protrusion,PointerTarget::LeftClick).has_value(),"the protruding linked Item admits an edit click");
    check(editHit(protrusion,PointerTarget::Drag).has_value(),"the protruding linked Item admits an edit drag");
    for (const auto blocker:{firstItem,displayFirst}) {
        f.object(blocker).object.blockEditInput=true;
        check(!editHit(protrusion,PointerTarget::LeftClick) && !editHit(protrusion,PointerTarget::Drag),
            "either the linked body or its displaying Slot blocks edit clicks and drags");
        check(InputSystem::visitPresentedTargets(f.objects,f.graph,f.cache,presentation,f.screen,world.get(),nullptr,*input,
            false,true,[&](const auto& candidate,const Geometry& geometry) {
                return f.objects[candidate.physical].id==displayFirst && f.objects[candidate.bodySource].id==firstItem &&
                    !allowed(candidate) && geometry.rotation==45 && containsGeometry(geometry,protrusion,f.screen) &&
                    outsideRotation.x>=geometry.window.left && outsideRotation.x<geometry.window.right &&
                    outsideRotation.y>=geometry.window.top && outsideRotation.y<geometry.window.bottom &&
                    !containsGeometry(geometry,outsideRotation,f.screen);
            }),"the range selection walk sees the same rotated blocker at its projected geometry");
        for (const auto purpose:{PointerTarget::LeftClick,PointerTarget::RightClick}) {
            const auto unfiltered=InputSystem::hitPresentedTarget(f.objects,f.graph,f.cache,presentation,f.screen,world.get(),
                point,purpose,nullptr,*input);
            check(unfiltered && f.objects[unfiltered->physical].id==displayFirst,
                "pointer queries without edit filtering preserve their linked Slot receiver");
        }
        f.object(blocker).object.blockEditInput=false;
    }
    f.cache.animatedVisible(f.objects,f.graph,f.screen);
    const auto render=f.snapshot();
    check(initial==input && input==capture && capture==render && f.cache.slotPresentationRevision()==1 &&
        f.cache.slotPresentationProjectionChecks()==1 && f.cache.slotPresentationRebuilds()==1,
        "input, capture, render and animated lists share one snapshot identity and revision");
}

void directSlotClickOccludesRearDrag() {
    const Screen screen{{0,0,1920,1080},96};
    auto rear=SceneObject::create(1),slot=SceneObject::createSlot(2),item=SceneObject::createItem(3);
    rear.object.x=slot.object.x=300;rear.object.y=slot.object.y=400;
    rear.object.leftClickAllowed=rear.object.dragAllowed=rear.object.rightClickAllowed=true;
    rear.basic.rectangle.emplace();slot.basic.image.reset();slot.basic.inputGroup.reset();
    slot.object.leftClickAllowed=true;
    item.basic.rectangle.emplace();item.basic.editExposure=EditExposureComponent{true};
    item.object.blockEditInput=true;
    std::array objects{rear,slot,item};
    ObjectGraph graph;
    for (const auto& object:objects) graph.add(object.id);
    graph.connect(slot.id,item.id);
    SceneLayoutSystem cache;
    ScenePresentation presentation;
    const auto world=cache.displayedWorld(objects,graph,screen);
    cache.renderOrder(objects,graph,screen);
    presentation.synchronize(objects,graph,cache,*world,{},{});
    const PointerSelectionContext edit;
    const auto lookup=[&](PointerTarget purpose,const PointerSelectionContext* selection) -> std::optional<ObjectId> {
        const auto hit=InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),screen.toPixels({300,400}),
            purpose,nullptr,InputSystem::emptySlotPresentation(),false,true,InputSystem::AcceptPresentedHit{},
            std::nullopt,nullptr,selection,InputSystem::PointCoverage::EditorBounds);
        return hit?std::optional(objects[hit->physical].id):std::nullopt;
    };
    check(lookup(PointerTarget::LeftClick,&edit)==item.id,
        "the click-only direct Item owns the front edit hit by borrowing its Slot's permission");
    check(!lookup(PointerTarget::Drag,&edit),"the click-only direct Item occludes movement of the rear receiver");
    check(lookup(PointerTarget::LeftClick,nullptr)==rear.id && lookup(PointerTarget::RightClick,nullptr)==rear.id &&
        lookup(PointerTarget::RightClick,&edit)==rear.id,"normal clicks and edit right-click keep their original receiver");
}

void irrelevantEditsAndInvalidation() {
    Fixture f;
    const auto initial=f.snapshot();
    const auto revision=f.cache.slotPresentationRevision();
    auto unchanged=[&](const char* label) {
        const auto beforeChecks=f.cache.slotPresentationProjectionChecks();
        check(f.snapshot()==initial && f.cache.slotPresentationRevision()==revision &&
            f.cache.slotPresentationRebuilds()==1 && f.cache.slotPresentationProjectionChecks()==beforeChecks+1,label);
    };
    f.cache.invalidateObject(displayFirst);unchanged("an object invalidation only schedules projection comparison");
    f.cache.invalidateObjects();unchanged("all-object invalidation retains an identical projection");
    f.cache.invalidateStructure();unchanged("structural invalidation retains an identical projection");

    for (const auto id:{sourceGroup,displayGroup,sourceFirst,displayFirst,firstItem}) {
        auto& object=f.object(id);
        object.object.x+=3;object.object.y-=4;object.object.scale=1.2;object.object.active=false;
        object.object.hoverEnabled=false;object.basic.hoverSend=HoverSendComponent{{ordinary}};
        object.basic.text.emplace();object.basic.text->content=L"projection-independent text";
        if (object.basic.image) object.basic.image->path=L"unchanged-policy-image.png";
        if (object.slot()) {
            object.basic.hoverFeedback.emplace();object.basic.hoverFeedback->scale=1.9;
            object.basic.hoverFeedback->outlineEnabled=false;
            object.basic.hoverFeedback->pressEnabled=object.basic.hoverFeedback->clickEnabled=false;
        }
        if (auto* group=object.slotGroup()) {
            group->hoverLayout=SlotHoverLayoutSettings{2,0};
            group->cellWidth+=4;group->spaceX+=2;group->countX+=1;
        }
        f.cache.invalidateObject(id);
    }
    unchanged("transforms, Active, hover, image, text, mouse emphasis and neighbor layout do not rebuild policy");

    f.graph.disconnect(sourceFirst,firstItem);f.graph.connect(displayFirst,firstItem);
    f.graph.connect(sourceFirst,secondItem);
    unchanged("Item exchange changes graph revision without replacing policy");
    f.graph.disconnect(ordinary,ordinaryChild);
    unchanged("unrelated graph edges do not replace policy");
    f.append(SceneObject::create(902));unchanged("an unrelated object-count increase only compares projection");
    f.erase(902);unchanged("an unrelated object-count decrease only compares projection");

    std::reverse(f.objects.begin(),f.objects.end());f.cache.invalidateStructure();
    unchanged("scene-vector reordering retains ID-only policy snapshots");
    const auto beforeGeometry=f.cache.slotPresentationProjectionChecks();
    f.cache.invalidateGeometry(displayFirst);
    check(f.snapshot()==initial && f.cache.slotPresentationProjectionChecks()==beforeGeometry,
        "geometry-only invalidation does not schedule policy work");
}

void unrelatedGroupsAndNoRuleScenes() {
    for (const auto policy:{false,true}) {
        Fixture f(policy);const auto initial=f.snapshot();
        const auto revision=f.cache.slotPresentationRevision();
        auto unchanged=[&](const char* label) {
            const auto before=f.cache.slotPresentationProjectionChecks();
            check(f.snapshot()==initial && f.cache.slotPresentationRevision()==revision &&
                f.cache.slotPresentationRebuilds()==1 && f.cache.slotPresentationProjectionChecks()==before+1,label);
        };
        auto unrelated=SceneObject::createGroup(990);
        unrelated.slotGroup()->cells={{{0,0},991}};
        f.append(std::move(unrelated));
        unchanged("adding an unreferenced group preserves existing and empty policy snapshots");
        f.object(990).slotGroup()->cells={{{2,0},sourceFirst},{{3,0},777}};f.cache.invalidateObject(990);
        unchanged("unreferenced group cell edits cannot rebuild policy");
        f.object(990).disabledComponents.insert(ComponentType::ObjectGroup);f.cache.invalidateObject(990);
        unchanged("unreferenced group enable changes cannot rebuild policy");
        f.object(990).custom.objectGroup.reset();f.cache.invalidateStructure();
        unchanged("unreferenced group component removal cannot rebuild policy");
        f.erase(990);unchanged("deleting an unreferenced group preserves policy identity and revision");
        if (!policy) {
            f.object(sourceGroup).slotGroup()->cells.clear();f.cache.invalidateObject(sourceGroup);
            unchanged("cell edits in a scene without declarations keep its empty policy snapshot");
            f.object(displayGroup).disabledComponents.insert(ComponentType::ObjectGroup);f.cache.invalidateObject(displayGroup);
            unchanged("group enable edits in a scene without declarations keep its empty policy snapshot");
            f.object(displayGroup).custom.objectGroup.reset();f.cache.invalidateStructure();
            unchanged("group removal in a scene without declarations keeps its empty policy snapshot");
        }
    }
}

void hoverPermissionInputRevision() {
    Fixture f;const auto policy=f.snapshot();
    const auto& beforeOrder=f.cache.inputOrder(f.objects,f.graph,f.screen,PointerTarget::Hover);
    const auto displayIndex=f.cache.hierarchy(f.objects,f.graph).indices.at(displayFirst);
    check(std::find(beforeOrder.begin(),beforeOrder.end(),displayIndex)!=beforeOrder.end(),
        "hover-permitted displayed Slot starts in the hover input list");
    const auto input=f.cache.inputRevision(),layout=f.cache.layoutRevision(),lists=f.cache.listRevision();
    const auto policyRevision=f.cache.slotPresentationRevision();
    f.object(displayFirst).object.hoverEnabled=false;f.cache.invalidateObject(displayFirst);
    const auto& afterOrder=f.cache.inputOrder(f.objects,f.graph,f.screen,PointerTarget::Hover);
    check(f.cache.inputRevision()==input+1 && f.cache.layoutRevision()==layout && f.cache.listRevision()==lists &&
        std::find(afterOrder.begin(),afterOrder.end(),displayIndex)==afterOrder.end(),
        "hover-only permission changes advance input revision while layout and list revisions remain unchanged");
    check(f.snapshot()==policy && f.cache.slotPresentationRevision()==policyRevision,
        "hover-only permission edits retain the independent Slot policy snapshot and revision");
    f.cache.inputOrder(f.objects,f.graph,f.screen,PointerTarget::Hover);
    check(f.cache.inputRevision()==input+1,"warmed input-list queries do not advance input revision");
}

template<class Edit,class Verify> void changedProjection(Edit edit,Verify verify,const char* label) {
    Fixture f;
    const auto previous=f.snapshot();
    edit(f);
    const auto changed=f.snapshot();
    check(changed!=previous && f.cache.slotPresentationRevision()==2 && f.cache.slotPresentationRebuilds()==2 &&
        f.cache.slotPresentationProjectionChecks()==2,label);
    verify(*changed);
    check(previous->sourceSlot(displayFirst)==sourceFirst && previous->itemScale(displayFirst)==1.5,
        "a replaced snapshot remains immutable while consumers hold it");
    f.agreesWithBuilder(changed);
    check(f.snapshot()==changed && f.cache.slotPresentationProjectionChecks()==2,
        "a rebuilt snapshot is reused without another comparison");
}

void relevantProjectionChanges() {
    const auto empty=[](const auto& view){check(view.empty(),"disabled or absent target policy has no output");};
    const auto unlinked=[](const auto& view){check(!view.sourceSlot(displayFirst) && view.itemScale(displayFirst)==1.5,
        "invalid or disabled sources retire links while preserving target scaling");};
    changedProjection([](auto& f){f.object(displayGroup).custom.slotPresentation.reset();f.cache.invalidateObject(displayGroup);},
        empty,"SlotPresentation presence changes policy");
    changedProjection([](auto& f){f.object(displayGroup).disabledComponents.insert(ComponentType::SlotPresentation);f.cache.invalidateObject(displayGroup);},
        empty,"SlotPresentation enabled state changes policy");
    changedProjection([](auto& f){f.object(displayGroup).custom.slotPresentation->itemScale=1.8;f.cache.invalidateObjects();},
        [](const auto& view){check(view.itemScale(displayFirst)==1.8 && view.sourceSlot(displayFirst)==sourceFirst,
            "a scale edit preserves source identity and publishes its new scale");},"SlotPresentation scale changes policy");
    changedProjection([](auto& f){f.object(displayGroup).custom.slotPresentation->sourceEnabled=false;f.cache.invalidateObject(displayGroup);},
        unlinked,"SlotPresentation source enable changes policy");
    changedProjection([](auto& f){f.object(displayGroup).custom.slotPresentation->sourceGroupId=ordinary;f.cache.invalidateObject(displayGroup);},
        unlinked,"SlotPresentation source ID changes policy");
    changedProjection([](auto& f){f.object(displayGroup).disabledComponents.insert(ComponentType::ObjectGroup);f.cache.invalidateObject(displayGroup);},
        empty,"target ObjectGroup enabled state changes policy");
    changedProjection([](auto& f){f.object(sourceGroup).custom.objectGroup.reset();f.cache.invalidateStructure();},
        unlinked,"source ObjectGroup presence changes policy");
    changedProjection([](auto& f){f.object(sourceGroup).disabledComponents.insert(ComponentType::ObjectGroup);f.cache.invalidateObject(sourceGroup);},
        unlinked,"source ObjectGroup enabled state changes policy");
    changedProjection([](auto& f){f.object(sourceGroup).slotGroup()->cells.erase(SlotGridCell{0,0});f.cache.invalidateObject(sourceGroup);},
        unlinked,"source cell mapping changes policy");
    changedProjection([](auto& f){f.object(displayGroup).slotGroup()->cells.erase(SlotGridCell{0,0});f.cache.invalidateObject(displayGroup);},
        [](const auto& view){check(!view.sourceSlot(displayFirst) && view.itemScale(displayFirst)==1 &&
            view.sourceSlot(displaySecond)==sourceSecond,"target cell removal retains only the matching remaining cell");},
        "target cell mapping changes policy");
    changedProjection([](auto& f){f.object(sourceFirst).disabledComponents.insert(ComponentType::Slot);f.cache.invalidateObject(sourceFirst);},
        unlinked,"referenced source Slot enabled state changes policy");
    changedProjection([](auto& f){f.object(sourceFirst).custom.slot.reset();f.cache.invalidateObject(sourceFirst);},
        unlinked,"referenced Slot component presence changes policy");
    changedProjection([](auto& f){f.object(displayFirst).disabledComponents.insert(ComponentType::Slot);f.cache.invalidateObject(displayFirst);},
        [](const auto& view){check(!view.sourceSlot(displaySecond) && view.itemScale(displayFirst)==1 &&
            view.itemScale(displaySecond)==1.5,"a disabled target Slot breaks complete linking and loses its own scale");},
        "referenced target Slot enabled state changes policy");
    changedProjection([](auto& f){f.graph.disconnect(sourceGroup,sourceFirst);},
        unlinked,"referenced Slot parent changes are detected from graph revision");
    changedProjection([](auto& f){f.erase(sourceSecond);},
        unlinked,"referenced Slot deletion is detected without an explicit invalidation");
}

void missingReferencesAndRollback() {
    Fixture f;
    const auto original=f.snapshot();
    const auto oldObjects=f.objects;const auto oldGraph=f.graph;
    f.object(sourceGroup).slotGroup()->cells[{1,0}]=777;f.cache.invalidateObject(sourceGroup);
    const auto missing=f.snapshot();
    check(!missing->sourceSlot(displayFirst) && missing->itemScale(displayFirst)==1.5,
        "a newly referenced missing Slot prevents partial links");
    f.append(SceneObject::createSlot(777));f.graph.connect(sourceGroup,777);
    const auto appeared=f.snapshot();
    check(appeared!=missing && appeared->sourceSlot(displaySecond)==777 &&
        f.cache.slotPresentationRevision()==3,"appearance and parenting of a missing reference rebuild policy");
    f.object(sourceSecond).disabledComponents.insert(ComponentType::Slot);f.cache.invalidateObject(sourceSecond);
    check(f.snapshot()==appeared && f.cache.slotPresentationRevision()==3,
        "a former reference is dropped after the new projection commits");

    f.objects=oldObjects;f.graph=oldGraph;f.cache.invalidateStructure();
    const auto rollback=f.snapshot();
    check(rollback!=appeared && rollback->sourceSlot(displaySecond)==sourceSecond &&
        rollback->itemScale(displayFirst)==1.5 && f.cache.slotPresentationRevision()==4,
        "published policy and older graph revisions roll back to a fresh correct snapshot");
    check(original->sourceSlot(displaySecond)==sourceSecond && appeared->sourceSlot(displaySecond)==777,
        "rollback preserves both earlier consumer snapshots");
    const auto revision=f.cache.slotPresentationRevision();
    f.object(displayGroup).custom.slotPresentation->itemScale=2;
    f.object(displayGroup).custom.slotPresentation->itemScale=1.5;f.cache.invalidateObjects();
    check(f.snapshot()==rollback && f.cache.slotPresentationRevision()==revision,
        "an edit rolled back before acquisition does not publish a snapshot");
}

void missingSourceGroupDependencies() {
    Fixture f;
    f.object(displayGroup).custom.slotPresentation->sourceGroupId=778;
    const auto missing=f.snapshot();
    check(!missing->sourceSlot(displayFirst),"a missing source Group produces no links");
    f.append(SceneObject::create(778));const auto appeared=f.snapshot();
    check(appeared!=missing && !appeared->sourceSlot(displayFirst) && f.cache.slotPresentationRevision()==2,
        "a missing source Group ID remains an existence dependency");
    f.object(778).custom.objectGroup.emplace();
    f.object(778).slotGroup()->cells={{{0,0},sourceFirst},{{1,0},sourceSecond}};
    f.graph.disconnect(sourceGroup,sourceFirst);f.graph.disconnect(sourceGroup,sourceSecond);
    f.graph.connect(778,sourceFirst);f.graph.connect(778,sourceSecond);f.cache.invalidateObject(778);
    const auto linked=f.snapshot();
    check(linked!=appeared && linked->sourceSlot(displayFirst)==sourceFirst &&
        linked->sourceSlot(displaySecond)==sourceSecond && f.cache.slotPresentationRevision()==3,
        "adding the referenced Group and its actual Slot parents publishes complete links");
    f.erase(778);const auto removed=f.snapshot();
    check(removed!=linked && !removed->sourceSlot(displayFirst) && f.cache.slotPresentationRevision()==4,
        "deleting a referenced source Group invalidates its previous dependency");
}

void warmedAndNoPolicyQueries() {
    for (const auto policy:{false,true}) {
        Fixture f(policy);const auto initial=f.snapshot();
        check(policy?!initial->empty():initial->empty(),"no-policy scenes publish one indexed empty snapshot");
        const auto revision=f.cache.slotPresentationRevision(),compares=f.cache.slotPresentationProjectionChecks();
        const auto rebuilds=f.cache.slotPresentationRebuilds();
        allocations.store(0,std::memory_order_relaxed);countAllocations.store(true,std::memory_order_relaxed);
        bool same=true;
        for (unsigned query=0;query<512;++query) {
            const auto snapshot=f.snapshot();
            same=same && snapshot==initial;
            snapshot->sourceSlot(displaySecond);snapshot->itemScale(displayFirst);
        }
        countAllocations.store(false,std::memory_order_relaxed);
        check(same && f.cache.slotPresentationRevision()==revision && f.cache.slotPresentationProjectionChecks()==compares &&
            f.cache.slotPresentationRebuilds()==rebuilds,"warmed policy and no-policy queries do no projection or builder work");
        check(allocations.load(std::memory_order_relaxed)==0,"warmed snapshot acquisition and ID lookup allocate no C++ storage");

        f.object(displayFirst).object.active=false;f.cache.invalidateObject(displayFirst);
        allocations.store(0,std::memory_order_relaxed);countAllocations.store(true,std::memory_order_relaxed);
        const auto unchanged=f.snapshot();
        countAllocations.store(false,std::memory_order_relaxed);
        check(unchanged==initial && f.cache.slotPresentationProjectionChecks()==compares+1 &&
            f.cache.slotPresentationRebuilds()==rebuilds && allocations.load(std::memory_order_relaxed)==0,
            "unchanged dirty projection comparison allocates nothing and keeps policy or empty snapshot");
    }
    Fixture f(false);const auto empty=f.snapshot();
    f.object(displayGroup).custom.slotPresentation=SlotPresentationComponent{sourceGroup,true,1.5};f.cache.invalidateObject(displayGroup);
    const auto enabled=f.snapshot();
    f.object(displayGroup).custom.slotPresentation.reset();f.cache.invalidateObject(displayGroup);
    const auto removed=f.snapshot();
    check(empty!=enabled && enabled!=removed && removed->empty() && f.cache.slotPresentationRevision()==3,
        "adding and removing the first policy publishes the corresponding nonempty and empty snapshots");
}

void sharedImageAdjustmentsKeepLogicalGeometry() {
    const Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneLayoutSystem cache,fullGeometryControl;
    const auto image=std::make_shared<DecodedImage>();
    for (std::size_t index=0;index<384;++index) {
        auto object=SceneObject::createImage(1000+index);
        object.object.x=index==0?-30.0:100.0+index*3;
        object.object.y=200;
        setObjectSize(object,20,20);
        object.basic.image->image=image;
        graph.add(object.id);
        objects.push_back(std::move(object));
    }
    const auto hasFirstPaint=[&] {
        const auto& order=cache.renderOrder(objects,graph,screen);
        return std::ranges::find(order,std::size_t{0})!=order.end();
    };
    check(!hasFirstPaint(),"offscreen logical box begins without paint");
    fullGeometryControl.renderOrder(objects,graph,screen);
    const auto fullLayout=fullGeometryControl.layoutRevision();
    fullGeometryControl.takeActivityChecks();
    const auto selection=cache.selectionBounds(objects,graph,screen);
    const auto layout=cache.layoutRevision(),input=cache.inputRevision(),bounds=cache.aggregateUpdates();
    cache.takeActivityChecks();
    for (auto& object:objects) {
        object.basic.image->offsetX=45;
        cache.invalidateImageVisual(object.id);
        fullGeometryControl.invalidateGeometry(object.id);
    }
    check(hasFirstPaint() && !cache.geometries(objects,graph,screen)[0],
        "shared adjustment brings image paint onscreen without moving the object's logical box");
    check(cache.selectionBounds(objects,graph,screen)==selection && cache.layoutRevision()==layout &&
        cache.inputRevision()==input && cache.aggregateUpdates()==bounds && cache.takeActivityChecks().empty(),
        "shared adjustment skips logical input, layout, selection and activity invalidation");
    check(fullGeometryControl.renderOrder(objects,graph,screen)==cache.renderOrder(objects,graph,screen) &&
        fullGeometryControl.layoutRevision()==fullLayout+1 &&
        fullGeometryControl.takeActivityChecks().size()==objects.size(),
        "full geometry invalidation gives the same paint membership and needlessly rechecks all shared consumers");
    for (auto& object:objects) {
        object.basic.image->scale=0;
        cache.invalidateImageVisual(object.id);
    }
    check(!hasFirstPaint() && cache.layoutRevision()==layout && cache.inputRevision()==input,
        "zero visual scale removes offscreen-anchored paint without relayout");
}

void linkedGifAdjustmentRefreshesPaintMembership() {
    Fixture f;
    f.object(sourceGroup).object.x=-500;
    f.object(displayGroup).object.x=12;
    const auto animation=std::make_shared<DecodedImage>();
    animation->frames.resize(2);
    animation->durationMs=100;
    auto& item=f.object(firstItem);
    item.basic.image->image=animation;
    item.basic.image->animation.emplace();
    const auto itemIndex=f.cache.hierarchy(f.objects,f.graph).indices.at(firstItem);
    const auto plays=[&] {
        const auto& visible=f.cache.animatedVisible(f.objects,f.graph,f.screen);
        return std::ranges::find(visible,itemIndex)!=visible.end();
    };
    check(plays() && !f.cache.geometries(f.objects,f.graph,f.screen)[itemIndex],
        "a linked Slot presents the source GIF while its direct logical box is offscreen");
    const auto layout=f.cache.layoutRevision();
    item.basic.image->offsetX=-80;
    f.cache.invalidateImageVisual(firstItem);
    check(!plays() && f.cache.layoutRevision()==layout,
        "adjustment removes a hidden linked GIF even when its source stays offscreen");
    item.basic.image->offsetX=0;
    f.cache.invalidateImageVisual(firstItem);
    check(plays() && f.cache.layoutRevision()==layout,
        "restoring a shared adjustment restores linked GIF paint membership");
}

void mutableViewCompatibility() {
    SlotPresentationView direct{{{20,10}},{{20,1.3}}};
    direct.linkedSlots.emplace_back(30,11);
    check(direct.sourceSlot(30)==11 && direct.itemScale(20)==1.3,
        "existing aggregate and direct mutable fixtures retain their lookup semantics");
    direct.linkedSlots={{30,11},{20,10},{30,12}};direct.prepareSourceIndex();
    check(direct.sourceSlot(20)==10 && direct.sourceSlot(30)==11 && !direct.sourceSlot(40),
        "prepared ID index preserves the first link while ordering lookup by surface ID");
}
}

int main() {
    initialPolicyAndSharedConsumers();directSlotClickOccludesRearDrag();
    irrelevantEditsAndInvalidation();unrelatedGroupsAndNoRuleScenes();hoverPermissionInputRevision();relevantProjectionChanges();
    missingReferencesAndRollback();missingSourceGroupDependencies();warmedAndNoPolicyQueries();mutableViewCompatibility();
    sharedImageAdjustmentsKeepLogicalGeometry();linkedGifAdjustmentRefreshesPaintMembership();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
