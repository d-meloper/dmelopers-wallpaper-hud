#include "native/domains/scene/input_system.hpp"
#include "third_party/nlohmann/json.hpp"
#include <array>
#include <atomic>
#include <chrono>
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

// Count only the warmed production query/idle windows. Construction, JSON and
// console work are outside the window; no GPU, HWND or normal profile is used.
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
using Json=nlohmann::json;
using Clock=ScenePresentation::Clock;
int failures{},checks{};
void check(bool value,const char* label) {
    ++checks;if (!value) {++failures;std::cerr<<"FAIL: "<<label<<'\n';}
}
Clock::time_point at(double milliseconds) {
    return Clock::time_point{}+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double,std::milli>(milliseconds));
}
struct Fixture {
    static constexpr unsigned cells=9,focusedCell=4;
    static constexpr std::size_t focusedIndex=focusedCell+1;
    static constexpr ObjectId focusedId=focusedCell+2;
    Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    SceneCache cache;
    ScenePresentation presentation;
    std::shared_ptr<const TransformMap> world;
    std::shared_ptr<const SlotPresentationView> slotPresentation;

    explicit Fixture(std::size_t count,bool foregroundImages=false) {
        objects.reserve(count);
        if (foregroundImages)
            screen.monitors.push_back({L"Monitor\\DISPLAY1",screen.pixels,screen.pixels,screen.dpi,1,true});
        auto controller=SceneObject::createGroup(1);
        controller.object.x=250;controller.object.y=400;
        controller.object.width=controller.object.height=1;
        auto& group=*controller.custom.objectGroup;
        group.countX=cells;group.countY=1;group.cellWidth=group.cellHeight=60;
        group.spaceX=12;group.spaceY=0;group.templateId=2;
        group.hoverLayout=SlotHoverLayoutSettings{2,0};
        for (unsigned cell=0;cell<cells;++cell) group.cells.emplace(SlotGridCell{cell,0},cell+2);
        objects.push_back(std::move(controller));
        for (unsigned cell=0;cell<cells;++cell) {
            auto slot=SceneObject::createSlot(cell+2);
            slot.object.x=cell*72;slot.object.y=0;
            slot.object.width=slot.object.height=60;
            slot.object.hoverEnabled=true;
            slot.object.leftClickAllowed=slot.object.dragAllowed=slot.object.rightClickAllowed=true;
            slot.custom.slot->cell=SlotGridCell{cell,0};
            slot.basic.hoverFeedback.emplace();
            auto& feedback=*slot.basic.hoverFeedback;
            feedback.scaleEnabled=true;feedback.scale=1.25;
            feedback.enter=feedback.exit={Ease::Out,0,120};
            feedback.outlineEnabled=feedback.pressEnabled=feedback.clickEnabled=false;
            objects.push_back(std::move(slot));
        }
        // Active, pointer-capable unrelated objects remain in the production
        // render/input traversal but do not cover the selected row's points.
        while (objects.size()<count) {
            const auto index=objects.size();
            auto object=SceneObject::create(index+1);
            if (foregroundImages) {
                object.basic.image.emplace();
                object.object.monitorId=screen.monitors.front().id;
                object.object.loadOrder=3;
            }
            object.object.x=20+double(index%80)*23;
            object.object.y=850+double(index%5)*30;
            object.object.width=object.object.height=20;
            object.object.hoverEnabled=true;object.object.leftClickAllowed=true;
            objects.push_back(std::move(object));
        }
        for (const auto& object:objects) graph.add(object.id);
        for (unsigned cell=0;cell<cells;++cell) graph.connect(1,cell+2);
        // Probe prepares this policy before calling the hit kernel. A local
        // default map in query() would count an MSVC sentinel owned by the
        // fixture, not by the kernel under comparison.
        slotPresentation=cache.slotPresentation(objects,graph);
        world=cache.displayedWorld(objects,graph,screen);
        if (!world) throw std::bad_alloc();
        cache.geometries(objects,graph,screen);cache.renderOrder(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,{},at(0));
        presentation.synchronizeSlotHoverLayout(objects,graph,cache,*world,focusedId,true,at(0));
        presentation.advance(at(500));
        presentation.order(objects,*world,cache.orderRevision());
        presentation.clearChanges();presentation.resetCounters();
    }
    std::optional<ObjectId> query(Point point,bool continuation) {
        // Include the same lazy shared-policy lookup as the production adapter.
        const auto policy=cache.slotPresentation(objects,graph);
        const auto hit=InputSystem::hitPresentedTarget(objects,graph,cache,presentation,screen,world.get(),point,
            PointerTarget::Hover,nullptr,*policy,false,false,InputSystem::AcceptPresentedHit{},
            continuation?std::optional(focusedId):std::nullopt);
        return hit?std::optional(objects[hit->target].id):std::nullopt;
    }
    Point slotPoint() const {
        const auto display=presentation.transform(focusedIndex,world->at(focusedId));
        return screen.toPixels({display.x,display.y});
    }
    Point gapPoint() const {
        const auto display=presentation.transform(focusedIndex,world->at(focusedId));
        const auto next=presentation.transform(focusedIndex+1,world->at(focusedId+1));
        const auto left=objectGeometry(objects[focusedIndex],display,screen);
        const auto right=objectGeometry(objects[focusedIndex+1],next,screen);
        if (!left || !right || right->window.left-left->window.right<2)
            throw std::runtime_error("Fixture must retain an independently chosen actual gap");
        return {double(left->window.right+right->window.left)/2,screen.toPixels({display.x,display.y}).y};
    }
};
struct Sample {
    double nanoseconds{};
    std::uint64_t allocations{},checksum{};
};
template<class Action> Sample measureAction(Action&& action,unsigned iterations) {
    allocations.store(0,std::memory_order_relaxed);
    const auto start=Clock::now();
    countAllocations.store(true,std::memory_order_relaxed);
    std::uint64_t checksum{};
    for (unsigned i=0;i<iterations;++i) checksum+=action();
    countAllocations.store(false,std::memory_order_relaxed);
    return {std::chrono::duration<double,std::nano>(Clock::now()-start).count(),
        allocations.load(std::memory_order_relaxed),checksum};
}
void attributeAllocations(Fixture& fixture) {
    constexpr unsigned iterations=16;
    const auto emit=[&](const char* step,const Sample& sample) {
        const Json row={{"objects",fixture.objects.size()},{"iterations",iterations},{"step",step},
            {"allocations",sample.allocations},{"allocationsPerCall",double(sample.allocations)/iterations},
            {"nanoseconds",sample.nanoseconds},{"nanosecondsPerCall",sample.nanoseconds/iterations},
            {"checksum",sample.checksum},{"scope","Step attribution; distinct from paired production hit kernel"}};
        std::cout<<"SLOT_HOVER_ATTRIBUTION "<<row.dump()<<'\n';
    };
    emit("localEmptySlotPresentationView",measureAction([&] {
        const SlotPresentationView local;
        return local.empty()?1u:0u;
    },iterations));
    emit("warmedDisplayedWorld",measureAction([&] {
        const auto world=fixture.cache.displayedWorld(fixture.objects,fixture.graph,fixture.screen);
        return world?world->size():0;
    },iterations));
    emit("warmedRenderOrder",measureAction([&] {
        return fixture.cache.renderOrder(fixture.objects,fixture.graph,fixture.screen).size();
    },iterations));
    emit("warmedGeometries",measureAction([&] {
        return fixture.cache.geometries(fixture.objects,fixture.graph,fixture.screen).size();
    },iterations));
    emit("preparedViewProductionQuery",measureAction([&] {
        return fixture.query(fixture.slotPoint(),true).value_or(0);
    },iterations));

    // Probe's policy preparation is outside the paired hit-kernel measurement.
    // Measure it separately so no-rule indexing work is attributed to its
    // actual production owner instead of hidden or folded into the bridge.
    check(!fixture.objects.front().custom.slotPresentation,
        "no-rule policy attribution starts without a SlotPresentation declaration");
    emit("resolvePolicyWithoutRule",measureAction([&] {
        const auto policy=SlotPresentationSystem::resolve(fixture.objects,fixture.graph);
        return policy.itemScales.size()+policy.linkedSlots.size();
    },iterations));
    fixture.objects.front().custom.slotPresentation=SlotPresentationComponent{std::nullopt,false,1.15};
    fixture.cache.invalidateObject(fixture.objects.front().id);
    check(SlotPresentationSystem::resolve(fixture.objects,fixture.graph).itemScales.size()==Fixture::cells,
        "one-rule policy control produces all nine expected per-cell scales");
    emit("resolvePolicyOneScaleRule",measureAction([&] {
        const auto policy=SlotPresentationSystem::resolve(fixture.objects,fixture.graph);
        return policy.itemScales.size()+policy.linkedSlots.size();
    },iterations));
    const auto shared=fixture.cache.slotPresentation(fixture.objects,fixture.graph);
    const auto rebuilds=fixture.cache.slotPresentationRebuilds();
    const auto comparisons=fixture.cache.slotPresentationProjectionChecks();
    check(shared->itemScales.size()==Fixture::cells,"shared policy independently contains every expected managed Slot scale");
    const auto cached=measureAction([&] {
        const auto policy=fixture.cache.slotPresentation(fixture.objects,fixture.graph);
        return policy->itemScales.size()+policy->linkedSlots.size();
    },iterations);
    emit("sharedPolicyOneScaleRule",cached);
    check(cached.allocations==0 && fixture.cache.slotPresentationRebuilds()==rebuilds &&
        fixture.cache.slotPresentationProjectionChecks()==comparisons,
        "warmed shared policy queries allocate, rebuild and compare projections zero times");
    fixture.objects.front().custom.slotPresentation.reset();
    fixture.cache.invalidateObject(fixture.objects.front().id);
    fixture.slotPresentation=fixture.cache.slotPresentation(fixture.objects,fixture.graph);
}
Sample measure(Fixture& fixture,Point point,bool continuation,unsigned iterations) {
    allocations.store(0,std::memory_order_relaxed);
    const auto start=Clock::now();
    countAllocations.store(true,std::memory_order_relaxed);
    std::uint64_t checksum{};
    for (unsigned i=0;i<iterations;++i) checksum+=fixture.query(point,continuation).value_or(0);
    countAllocations.store(false,std::memory_order_relaxed);
    const auto elapsed=std::chrono::duration<double,std::nano>(Clock::now()-start).count();
    return {elapsed,allocations.load(std::memory_order_relaxed),checksum};
}
void run(std::size_t count,bool foregroundImages=false) {
    constexpr unsigned iterations=128,repetitions=5,warmup=16;
    Fixture fixture(count,foregroundImages);
    const auto physical=fixture.slotPoint(),gap=fixture.gapPoint();
    check(fixture.query(physical,false)==Fixture::focusedId && fixture.query(physical,true)==Fixture::focusedId,
        "same physical Slot is selected with and without the continuity argument");
    check(!fixture.query(gap,false) && fixture.query(gap,true)==Fixture::focusedId,
        "independent gap oracle distinguishes old miss from retained Slot hover");
    for (unsigned i=0;i<warmup;++i) for (const auto point:{physical,gap}) {
        fixture.query(point,false);fixture.query(point,true);
    }
    attributeAllocations(fixture);
    // Attribution temporarily edits a rule. Settle the restored scene before
    // measuring warmed queries; its one-time COW world refresh is edit work.
    fixture.world=fixture.cache.displayedWorld(fixture.objects,fixture.graph,fixture.screen);
    for (unsigned i=0;i<warmup;++i) for (const auto point:{physical,gap}) {
        fixture.query(point,false);fixture.query(point,true);
    }
    const auto policyRebuilds=fixture.cache.slotPresentationRebuilds();
    const auto policyChecks=fixture.cache.slotPresentationProjectionChecks();
    const auto layout=fixture.cache.layoutRevision(),aggregates=fixture.cache.aggregateUpdates();
    fixture.presentation.resetCounters();
    for (unsigned repetition=1;repetition<=repetitions;++repetition) {
        for (unsigned kind=0;kind<2;++kind) {
            const auto point=kind?gap:physical;
            std::array<Sample,2> samples;
            // Alternate B/A versus A/B admission to reduce fixed-order bias.
            for (unsigned step=0;step<2;++step) {
                const auto enabled=(step+(repetition&1))%2;
                samples[enabled]=measure(fixture,point,enabled!=0,iterations);
            }
            for (unsigned enabled=0;enabled<2;++enabled) {
                const auto& sample=samples[enabled];
                check(sample.checksum==(!kind || enabled?Fixture::focusedId*iterations:0),
                    "timed query batch preserved independently expected hit identity");
                check(sample.allocations==0,"warmed hover queries allocate no ordinary/aligned C++ storage");
                const Json row={{"objects",count},{"iterations",iterations},{"warmupQueriesPerVariant",warmup},
                    {"repetition",repetition},{"queryKind",kind?"gap":"physicalSlot"},{"continuity",enabled!=0},
                    {"nanoseconds",sample.nanoseconds},{"nanosecondsPerQuery",sample.nanoseconds/iterations},
                    {"allocations",sample.allocations},{"checksum",sample.checksum},
                    {"scope","Unpaced production hit kernel; excludes Probe dispatch, HWND input and application FPS"}};
                std::cout<<"SLOT_HOVER_COST "<<row.dump()<<'\n';
            }
        }
    }
    check(fixture.cache.layoutRevision()==layout && fixture.cache.aggregateUpdates()==aggregates,
        "hover query batches change neither scene layout nor ChildSize aggregate state");
    check(fixture.cache.slotPresentationRebuilds()==policyRebuilds &&
        fixture.cache.slotPresentationProjectionChecks()==policyChecks,
        "repeated moving hover queries neither rebuild nor rescan shared policy dependencies");
    const auto& queryCounters=fixture.presentation.counters();
    check(queryCounters.trackVisits==0 && queryCounters.composedVisits==0 && queryCounters.lifetimeVisits==0 &&
        queryCounters.hierarchyRebuilds==0 && queryCounters.storageGrowths==0,
        "hover queries do not advance or recompose the presentation engine");
    check(!fixture.presentation.animating(),"settled emphasis owns no running animation track");
    constexpr unsigned idleCalls=512;
    allocations.store(0,std::memory_order_relaxed);fixture.presentation.resetCounters();
    countAllocations.store(true,std::memory_order_relaxed);
    bool idleChanged=false;
    for (unsigned i=0;i<idleCalls;++i) idleChanged=fixture.presentation.advance(at(1000+i)) || idleChanged;
    countAllocations.store(false,std::memory_order_relaxed);
    const auto idleAllocations=allocations.load(std::memory_order_relaxed);
    const auto idle=fixture.presentation.counters();
    check(!idleChanged && idleAllocations==0 && idle.trackVisits==0 && idle.composedVisits==0 &&
        idle.lifetimeVisits==0 && idle.hierarchyRebuilds==0 && idle.storageGrowths==0,
        "explicit idle probes visit no tracks/subtrees and allocate no storage after completion");
    const Json idleRow={{"objects",count},{"explicitIdleProbes",idleCalls},{"changed",idleChanged},
        {"allocations",idleAllocations},{"trackVisits",idle.trackVisits},{"composedVisits",idle.composedVisits},
        {"timerMeasurement",false},{"scope","Explicit engine calls only; production timer wakes are not sampled"}};
    std::cout<<"SLOT_HOVER_IDLE "<<idleRow.dump()<<'\n';
}
}
int main() {
    try {
        // A transformed row must not copy the monitor ID of every unrelated image on each pointer query.
        run(36,true);
        for (const auto count:{100u,1000u,4096u}) run(count);
    } catch (const std::exception& error) {
        countAllocations.store(false,std::memory_order_relaxed);
        std::cerr<<"SETUP_OR_CHECK_ERROR: "<<error.what()<<'\n';return 2;
    }
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
