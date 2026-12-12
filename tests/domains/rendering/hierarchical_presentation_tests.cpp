#if defined(HUD_PRESENTATION_BASELINE_HEADER)
#include HUD_PRESENTATION_BASELINE_HEADER
#else
#include "native/domains/rendering/scene_presentation.hpp"
#include "native/domains/scene/detail_scene_entrance.hpp"
#endif
#include "native/domains/scene/item_surface_presentation.hpp"
#include "core/hover_session.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <malloc.h>
#include <new>
#include <string_view>

namespace {
std::atomic<bool> countAllocations{};
std::atomic<std::uint64_t> allocations{};
void allocation() { if (countAllocations.load(std::memory_order_relaxed)) allocations.fetch_add(1,std::memory_order_relaxed); }
int failures{},checks{};
void check(bool value,const char* name) {
    ++checks;if (!value) { ++failures;std::cerr<<"FAIL: "<<name<<'\n'; }
}
bool closeTo(double a,double b) { return std::abs(a-b)<1e-6; }
using Presentation=hud::RenderingSystem::Presentation;
using Clock=Presentation::Clock;
Clock::time_point at(double milliseconds) {
    return Clock::time_point{}+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double,std::milli>(milliseconds));
}
struct Fixture {
    std::vector<hud::SceneObject> objects;
    hud::ObjectGraph graph;
    hud::SceneCache cache;
    Presentation presentation;
    std::map<hud::ObjectId,std::size_t> pending;
    std::shared_ptr<const hud::TransformMap> world;
    explicit Fixture(std::size_t count=5) {
        objects.reserve(count);
        for (std::size_t index=0;index<count;++index) {
            auto object=hud::SceneObject::create(index+1);
            object.object.x=100;object.object.y=200;object.object.width=80;object.object.height=40;
            objects.push_back(std::move(object));graph.add(index+1);
        }
        if (count>=3) {
            graph.connect(1,2);graph.connect(2,3);
            objects[1].object.x=10;objects[1].object.y=0;
            objects[2].object.x=5;objects[2].object.y=0;
        }
    }
    void setActive(std::size_t index,bool active) {
        objects[index].object.active=active;cache.invalidateObject(objects[index].id);
    }
    void style(std::size_t index,hud::TransitionProfile show={},hud::TransitionProfile release={}) {
        objects[index].basic.animation=hud::AnimationComponent{show,{},release};
        cache.invalidateObject(objects[index].id);presentation.invalidate();
    }
    void sync(double time) {
        world=cache.world(objects,graph);
        if (!world) throw std::bad_alloc();
        presentation.synchronize(objects,graph,cache,*world,pending,at(time));
    }
};
}

// The allocation window covers only warmed presentation work, not fixture,
// JSON/console output or scene/cache preparation.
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
#if !defined(HUD_PRESENTATION_BASELINE_HEADER)
void automaticDetailEntrance() {
    using namespace hud;
    std::array<unsigned,3> bands{};
    double totalDuration{};
    double longestDelay{};
    bool bounded=true;
    const auto compressedDelay=[](double previousMs) { return previousMs*(250.0/450.0); };
    const auto stable=detail_scene::automaticEntranceProfile(4158,22,false);
    for (ObjectId id=1;id<=stateLimits::objects;++id) {
        const auto profile=detail_scene::automaticEntranceProfile(4158,id,false);
        const auto delay=profile.delayMs;
        const bool early=delay>=compressedDelay(30) && delay<=compressedDelay(130);
        const bool middle=delay>=compressedDelay(145) && delay<=compressedDelay(275);
        const bool late=delay>=compressedDelay(290) && delay<=250;
        bounded=bounded && (early || middle || late) && profile.durationMs>=210 && profile.durationMs<=300;
        ++bands[early?0:middle?1:2];
        totalDuration+=profile.durationMs;
        longestDelay=std::max(longestDelay,delay);
    }
    check(bounded && longestDelay>=compressedDelay(440) && bands[0]>1100 && bands[0]<1350 &&
        bands[1]>1300 && bands[1]<1550 && bands[2]>1300 && bands[2]<1550,
        "starts spread across all three windows up to the 250ms delay limit");
    check(std::abs(totalDuration/stateLimits::objects-255)<2 &&
        detail_scene::automaticEntranceProfile(4158,22,false)==stable &&
        detail_scene::automaticEntranceProfile(4158,22,true).delayMs==0,"duration, saved identity, and immediate start");

    Fixture dense(stateLimits::objects);
    dense.world=dense.cache.world(dense.objects,dense.graph);
    std::vector<TransitionProfile> denseOpening(dense.objects.size());
    denseOpening[0]=detail_scene::automaticEntranceProfile(4158,1,true);
    for (std::size_t i=3;i<denseOpening.size();++i)
        denseOpening[i]=detail_scene::automaticEntranceProfile(4158,dense.objects[i].id,false);
    dense.presentation.synchronize(dense.objects,dense.graph,dense.cache,*dense.world,dense.pending,at(0),denseOpening);
    dense.presentation.resetCounters();
    dense.presentation.advance(at(550));
    check(!dense.presentation.animating() && dense.presentation.counters().trackVisits<=stateLimits::objects,
        "the common clock settles a full scene with at most one visit per running object");
    dense.presentation.resetCounters();
    dense.presentation.advance(at(551));
    check(dense.presentation.counters().trackVisits==0,"no automatic entrance work remains after settling the full scene");

    Fixture f(6);
    f.graph.connect(1,4);
    f.graph.connect(3,5);
    f.graph.connect(2,6);
    f.cache.setDetailSceneDisplay({1,4,0});
    f.style(2,{}, {Ease::Out,0,120});
    f.sync(0);
    f.cache.setDetailSceneDisplay({1,4,2});
    f.world=f.cache.world(f.objects,f.graph);
    std::array<TransitionProfile,6> opening{};
    opening[2]={Ease::Out,0,300};
    opening[5]={Ease::Out,250,300};
    f.presentation.synchronize(f.objects,f.graph,f.cache,*f.world,f.pending,at(10),opening);
    check(f.presentation.opacity(3)==1 && f.presentation.opacity(2)==0 && f.presentation.opacity(4)==0 &&
        !f.presentation.inputEnabled(2) && !f.presentation.inputEnabled(4) && !f.presentation.inputEnabled(5),
        "the backdrop is immediate and fully transparent objects and children cannot take input");
    check(closeTo(f.presentation.transform(4,f.world->at(5)).scale,0.2),"the child inherits one initial group scale");
    f.sync(40);
    check(f.presentation.inputEnabled(2) && f.presentation.inputEnabled(4) && !f.presentation.inputEnabled(5) &&
        f.presentation.opacity(2)>0 && f.presentation.opacity(2)<1,"a resync keeps the original schedule and visible objects accept input");
    f.presentation.advance(at(259));
    check(f.presentation.opacity(5)==0 && !f.presentation.inputEnabled(5) && f.presentation.animating(),
        "the last object remains hidden and cannot take input until its 250ms delay ends");
    f.presentation.advance(at(261));
    check(f.presentation.opacity(5)>0 && f.presentation.animating(),"the last object begins its full transition after waiting");
    f.presentation.advance(at(559));
    check(f.presentation.animating(),"the duration still runs just before the combined deadline");
    f.presentation.advance(at(560));
    check(f.presentation.opacity(5)==1 && f.presentation.opacity(4)==1 && !f.presentation.animating(),
        "the delay and full duration leave no work after 550ms");

    f.cache.setDetailSceneDisplay({1,4,0});
    f.sync(765);
    f.cache.setDetailSceneDisplay({1,4,2});
    f.world=f.cache.world(f.objects,f.graph);
    f.presentation.synchronize(f.objects,f.graph,f.cache,*f.world,f.pending,at(770),opening);
    f.presentation.finishAutomaticEntrances();
    check(f.presentation.inputEnabled(5) && f.presentation.opacity(5)==1 && !f.presentation.animating(),
        "disabling automatic motion immediately completes active and waiting objects");
    f.cache.setDetailSceneDisplay({1,4,0});
    f.sync(785);
    check(!f.presentation.present(2) && !f.presentation.present(5) && !f.presentation.animating(),
        "a close removes the outgoing presentation and its animation work");
    f.cache.setDetailSceneDisplay({1,4,2});
    f.world=f.cache.world(f.objects,f.graph);
    f.presentation.synchronize(f.objects,f.graph,f.cache,*f.world,f.pending,at(800),opening,true);
    f.presentation.advance(at(840));
    const auto interruptedOpacity=f.presentation.opacity(2);
    f.cache.setDetailSceneDisplay({1,4,0});
    f.world=f.cache.world(f.objects,f.graph);
    f.presentation.synchronize(f.objects,f.graph,f.cache,*f.world,f.pending,at(840),{},true);
    check(f.presentation.held(2) && !f.presentation.inputEnabled(2) && !f.presentation.present(5) &&
        closeTo(f.presentation.opacity(2),interruptedOpacity),"only the visible authored Release continues from the interrupted appearance");
    f.sync(960);
    check(!f.presentation.present(0) && !f.presentation.present(2) && !f.presentation.animating(),
        "the interrupted release retires the outgoing detail shell and all playback work");

    auto authored=SceneObject::create(99);
    authored.basic.animation.emplace().clips.emplace(AnimationTrigger::Show,AnimationClip{false});
    check(detail_scene::blocksAutomaticEntrance(authored),"an explicitly disabled Show remains opted out");
    authored.basic.animation->clips.clear();
    authored.basic.animation->release={Ease::Out,0,200};
    check(!detail_scene::blocksAutomaticEntrance(authored),"an authored Release alone permits automatic Show");
    authored.basic.rectangle.emplace().fillViewport=true;
    check(detail_scene::blocksAutomaticEntrance(authored),"a viewport-filling rectangle never shrinks");
}

Fixture emphasisFixture(std::size_t count=10,double rotation=0) {
    using namespace hud;
    Fixture f(0);f.objects.reserve(count);
    auto group=SceneObject::createGroup(1);
    group.object.x=400;group.object.y=350;group.object.scale=.85;group.object.rotation=rotation;
    auto& grid=*group.slotGroup();grid.countX=9;grid.countY=1;grid.cellWidth=80;grid.cellHeight=60;
    grid.spaceX=20;grid.templateId=10;grid.hoverLayout=SlotHoverLayoutSettings{2,0};
    for (unsigned cell=0;cell<9;++cell) grid.cells.emplace(SlotGridCell{cell,0},10+cell);
    f.objects.push_back(std::move(group));f.graph.add(1);
    for (unsigned cell=0;cell<9;++cell) {
        auto slot=SceneObject::createSlot(10+cell);
        slot.object.x=cell*100;slot.object.y=0;slot.object.leftClickAllowed=true;
        slot.custom.slot->cell=SlotGridCell{cell,0};
        setObjectSize(slot,80,60);
        slot.basic.hoverFeedback.emplace();
        auto& feedback=*slot.basic.hoverFeedback;
        feedback.scaleEnabled=true;feedback.scale=1.25;
        feedback.enter=feedback.exit={Ease::Out,0,120};
        feedback.outlineEnabled=feedback.pressEnabled=feedback.clickEnabled=false;
        f.objects.push_back(std::move(slot));
        f.graph.add(10+cell);f.graph.connect(1,10+cell);
    }
    for (std::size_t index=f.objects.size();index<count;++index) {
        auto unrelated=SceneObject::create(100+index);
        unrelated.object.x=100;unrelated.object.y=100;
        f.graph.add(unrelated.id);f.objects.push_back(std::move(unrelated));
    }
    f.sync(0);return f;
}

void emphasisBehavior() {
    using namespace hud;
    for (const double rotation:{0.0,25.0}) {
        auto f=emphasisFixture(10,rotation);
        const auto focus=[&](ObjectId slot,double time) {
            return f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,slot,true,at(time));
        };
        const auto rowCenter=[&]() {
            const auto group=f.world->at(1);
            const auto left=f.presentation.transform(1,f.world->at(10));
            const auto right=f.presentation.transform(9,f.world->at(18));
            const auto a=unrotateScenePoint({left.x-group.x,left.y-group.y},rotation);
            const auto b=unrotateScenePoint({right.x-group.x,right.y-group.y},rotation);
            return (a.x-80*left.scale/2+b.x+80*right.scale/2)/2;
        };
        const auto baselineCenter=rowCenter();
        const auto stableRow=[&]() {
            check(closeTo(rowCenter(),baselineCenter),"emphasis pins the whole row center at every sampled frame");
            const auto group=f.world->at(1);
            for (std::size_t index=1;index<=9;++index) {
                const auto base=f.world->at(f.objects[index].id);
                const auto visible=f.presentation.transform(index,base);
                const auto a=unrotateScenePoint({base.x-group.x,base.y-group.y},rotation);
                const auto b=unrotateScenePoint({visible.x-group.x,visible.y-group.y},rotation);
                check(closeTo(a.y-60*base.scale/2,b.y-60*visible.scale/2),
                    "emphasis preserves the bottom edge in the group's rotated frame");
                check(std::isfinite(visible.x) && std::isfinite(visible.y) && visible.scale>0,
                    "rapid emphasis retarget keeps finite positive display transforms");
            }
        };
        check(focus(10,0),"first Slot focus admits the emphasis transition");
        f.presentation.advance(at(30));stableRow();
        f.presentation.clearChanges();f.presentation.resetCounters();
        check(!focus(10,30),"retained same-Slot hover does not rebuild emphasis targets");
        check(f.presentation.counters().composedVisits==0 && !f.presentation.changes(),
            "retained same-Slot hover has no presentation change submission");
        f.presentation.advance(at(120));stableRow();
        check(closeTo(f.presentation.transform(1,f.world->at(10)).scale/.85,1.25),
            "same-Slot hover does not postpone the original120ms emphasis deadline");

        // Retarget during motion, including a reversal before the previous
        // destination has been reached. The expected center/bottom are derived
        // from the static row, not from the implementation's target offsets.
        focus(18,120);f.presentation.advance(at(150));stableRow();
        std::array<Object,9> before{};
        for (std::size_t index=1;index<=9;++index)
            before[index-1]=f.presentation.transform(index,f.world->at(f.objects[index].id));
        check(focus(10,150),"rapid reversal retargets the active row");
        bool continuous=true;
        for (std::size_t index=1;index<=9;++index) {
            const auto after=f.presentation.transform(index,f.world->at(f.objects[index].id));
            const auto& previous=before[index-1];
            continuous=continuous && closeTo(previous.x,after.x) && closeTo(previous.y,after.y) && closeTo(previous.scale,after.scale);
        }
        check(continuous,"rapid Slot reversal starts from the exact currently displayed transforms");
        for (const double time:{151.0,160.0,180.0,210.0,270.0}) {
            f.presentation.advance(at(time));stableRow();
        }
        check(!f.presentation.animating(),"settled emphasis retains its pose without an active frame clock");
        f.presentation.clearChanges();f.presentation.resetCounters();
        allocations=0;countAllocations=true;
        for (unsigned tick=0;tick<100;++tick) f.presentation.advance(at(1000+tick));
        countAllocations=false;
        const auto idle=f.presentation.counters();
        check(idle.trackVisits==0 && idle.composedVisits==0 && idle.lifetimeVisits==0 && allocations==0,
            "idle emphasis advance performs no track/subtree work or allocation");

        for (std::size_t index=1;index<=9;++index) {
            f.objects[index].disabledComponents.insert(ComponentType::HoverFeedback);
            f.cache.invalidateObject(f.objects[index].id);
        }
        f.presentation.invalidate();f.sync(1200);
        f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,10,true,at(1200));
        bool restored=!f.presentation.animating();
        for (std::size_t index=1;index<=9;++index) {
            const auto base=f.world->at(f.objects[index].id),visible=f.presentation.transform(index,base);
            restored=restored && closeTo(visible.x,base.x) && closeTo(visible.y,base.y) && closeTo(visible.scale,base.scale);
        }
        check(restored,"disabling all Slot mouse-emphasis components clears their transforms and active tracks immediately");
    }
    for (const std::size_t count:{100u,1000u,4096u}) {
        auto f=emphasisFixture(count);
        f.presentation.synchronizeSlotHoverLayout(f.objects,f.graph,f.cache,*f.world,10,true,at(0));
        f.presentation.advance(at(10));f.presentation.clearChanges();f.presentation.resetCounters();
        allocations=0;countAllocations=true;f.presentation.advance(at(20));countAllocations=false;
        const auto cost=f.presentation.counters();
        check(cost.trackVisits<=9 && cost.composedVisits<=9 && cost.hierarchyRebuilds==0,
            "one animated nine-Slot row visits no unrelated objects in100/1000/4096-object scenes");
        check(allocations==0 && cost.storageGrowths==0,"warmed emphasis frame performs no allocation");
    }
}

void ordinaryObjectHoverX() {
    using namespace hud;
    Fixture f;
    const Screen screen{{0,0,1920,1080},96};
    auto& receiver=f.objects[0];
    receiver.object.scale=.8;
    receiver.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
    f.objects[1].object.y=25;f.objects[1].object.scale=1.25;
    f.objects[3].object.x=400;f.objects[3].object.y=700;f.objects[3].object.scale=2;
    f.objects[3].object.width=170;f.objects[3].object.height=95;
    f.objects[4].object.x=800;f.objects[4].object.y=900;f.objects[4].object.scale=.5;
    f.objects[4].object.width=250;f.objects[4].object.height=70;
    f.objects[3].basic.hoverSend=HoverSendComponent{{1}};
    f.objects[4].basic.hoverSend=HoverSendComponent{{1}};
    f.style(0,{Ease::Linear,0,200},{Ease::Linear,0,250});
    receiver.basic.animation->showStartScale=.4;
    receiver.basic.animation->value={Ease::Linear,0,200};
    const auto saved=receiver.object;
    f.setActive(0,false);f.sync(0);
    const auto sync=[&](double time) {
        f.sync(time);f.presentation.synchronizeHoverX(f.objects,f.cache,*f.world,screen,at(time));
    };
    const auto display=[&](std::size_t index) {
        return f.presentation.transform(index,f.world->at(f.objects[index].id));
    };
    const auto bind=[&](ObjectId source,double time,bool alreadyVisible) {
        f.setActive(0,true);
        f.cache.setHoverCallBindings({HoverCallBinding{1,source,HoverDisplayMode::FollowHoveredX}});
        f.presentation.cancelRelease(1,at(time),alreadyVisible);sync(time);
    };
    check(!f.objects[3].slot() && !f.objects[4].slot() && !receiver.slot(),
        "FollowX fixture assembles ordinary sender and receiver objects without Slots");
    bind(4,0,false);
    for (const double time:{0.0,100.0,200.0}) {
        sync(time);const auto parent=display(0),child=display(1);
        const auto scale=.4+.6*time/200;
        const auto& parentBase=f.world->at(1);const auto& childBase=f.world->at(2);
        check(closeTo(parent.x,400) && closeTo(parent.y,saved.y) &&
            closeTo(parent.width,saved.width) && closeTo(parent.height,saved.height) && closeTo(parent.scale,saved.scale*scale),
            "ordinary FollowX keeps receiver Y, size and own show scale despite a differently sized source");
        check(closeTo(child.x-parent.x,(childBase.x-parentBase.x)*scale) &&
            closeTo(child.y-parent.y,(childBase.y-parentBase.y)*scale) && closeTo(child.scale,childBase.scale*scale),
            "ordinary child inherits its parent FollowX and show scale exactly once");
    }
    bind(5,250,true);
    check(closeTo(display(0).x,400),"new ordinary source starts the value transition at the last visible X");
    sync(300);const auto reconnectX=display(0).x;
    check(closeTo(reconnectX,500),"ordinary source X uses the receiver's animated value duration");
    bind(4,300,true);
    check(closeTo(display(0).x,reconnectX),"interrupted X retarget has no position jump");
    sync(301);const auto nextX=display(0).x;
    check(nextX-reconnectX>1.9 && nextX-reconnectX<2.01,
        "opposite X target reconnects with the previous visible velocity before reversing");
    sync(350);const auto frozenX=display(0).x;
    check(f.presentation.beginRelease(1,receiver.basic.animation->release,at(350)),
        "ordinary receiver retains its subtree through release");
    auto frozen=HoverCallBinding{1,4,HoverDisplayMode::FollowHoveredX};frozen.frozenWorld=f.world->at(1);
    f.setActive(0,false);f.cache.setHoverCallBindings({frozen});sync(350);sync(400);
    check(closeTo(display(0).x,frozenX) && f.presentation.held(1) && !f.presentation.inputEnabled(0) &&
        !f.presentation.inputEnabled(1),"release pauses X and disables the retained ordinary subtree input");
    bind(5,400,true);
    check(closeTo(display(0).x,frozenX) && closeTo(f.presentation.opacity(1),1) && !f.presentation.held(1),
        "ordinary reentry resumes the held X sample and restores one inherited opacity");
    sync(600);sync(650);
    check(closeTo(display(0).x,800) && !f.presentation.animating(),
        "reentered ordinary X movement settles and releases the common frame clock");
    check(receiver.object.x==saved.x && receiver.object.y==saved.y && receiver.object.scale==saved.scale &&
        receiver.object.width==saved.width && receiver.object.height==saved.height,
        "ordinary X motion and show/release leave stored placement and size unchanged");
    f.presentation.clear();
    check(!f.presentation.animating() && !f.presentation.hasTransforms() && !f.presentation.hasRetainedPresentation(),
        "scene reset clears ordinary X effect tracks and retained presentation ownership");

    Fixture cyclic(2);
    for (auto& object:cyclic.objects) {
        object.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
        object.basic.hoverSend=HoverSendComponent{};
    }
    cyclic.sync(0);
    cyclic.cache.setHoverCallBindings({HoverCallBinding{1,2,HoverDisplayMode::FollowHoveredX},
        HoverCallBinding{2,1,HoverDisplayMode::FollowHoveredX}});
    cyclic.sync(0);cyclic.presentation.synchronizeHoverX(cyclic.objects,cyclic.cache,*cyclic.world,screen,at(0));
    check(!cyclic.presentation.animating() && !cyclic.presentation.hasTransforms(),
        "cyclic ordinary FollowX bindings create no recursive transform dependency or track");
}

void bubbleFollowCost() {
    using namespace hud;
    Fixture f(2);f.graph.connect(1,2);
    auto slot=SceneObject::createSlot(3);slot.object.x=800;slot.object.y=200;
    slot.object.width=slot.object.height=100;
    slot.basic.hoverSend=HoverSendComponent{{1,2}};
    f.objects.push_back(std::move(slot));f.graph.add(3);
    auto& bubble=f.objects[0];auto& caption=f.objects[1];
    bubble.object.x=960;bubble.object.y=300;bubble.object.scale=.8;
    bubble.object.width=200;bubble.object.height=60;
    bubble.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
    bubble.basic.childSize=ChildSizeComponent{2,true,true,100,50};
    caption.object.x=-.6231689453125;caption.object.y=.5572509765625;caption.object.scale=1.25;
    caption.object.width=100;caption.object.height=10;
    caption.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::SlotItemTextDisplay,HoverDisplayMode::Fixed};
    Screen screen{{0,0,1920,1080},96};
    const auto sync=[&](double time) {
        f.sync(time);f.presentation.synchronizeHoverX(f.objects,f.cache,*f.world,screen,at(time));
    };
    const auto display=[&] { return f.presentation.transform(0,f.world->at(1)); };
    HoverCallBinding bubbleBinding{1,3,HoverDisplayMode::FollowHoveredX};
    bubbleBinding.placement=HoverCallPlacement{0,18,8};
    f.cache.setHoverCallBindings({bubbleBinding,HoverCallBinding{2,3,HoverDisplayMode::Fixed}});
    sync(0);sync(1);
    std::cout<<"BUBBLE_GEOMETRY x="<<display().x<<" y="<<display().y<<" width="<<display().width
        <<" height="<<display().height<<" scale="<<display().scale<<" sourceHeight="<<f.world->at(3).height<<'\n';
    // Independent oracle: 50 Slot half-height +24 bubble half-height +18*.8 gap.
    check(closeTo(display().x,800) && closeTo(display().y,288.4),"bubble follows both axes with18 DIP scaled gap");

    HoverSession hover;unsigned events{};
    for (unsigned i=0;i<1024;++i) hover.update(3,[&](auto){++events;});
    check(events==1,"same Slot pointer samples dispatch only the initial enter");

    f.presentation.clearChanges();f.presentation.resetCounters();
    allocations=0;countAllocations=true;
    for (unsigned i=0;i<1024;++i) sync(10+i);
    countAllocations=false;
    const auto stable=f.presentation.counters();
    check(!f.presentation.animating() && !f.presentation.changes() && stable.trackVisits==0 &&
        stable.composedVisits==0 && allocations==0,"unchanged bubble synchronization reapplies no transforms and allocates nothing");
    std::cout<<"BUBBLE_STABLE calls1024 tracks="<<stable.trackVisits<<" composed="<<stable.composedVisits
        <<" allocations="<<allocations.load()<<'\n';

    f.presentation.clearChanges();f.presentation.resetCounters();
    bool idleChanged=false;
    for (unsigned i=0;i<1024;++i) idleChanged=f.presentation.advance(at(1100+i)) || idleChanged;
    const auto idle=f.presentation.counters();
    check(!idleChanged && !f.presentation.animating() && idle.trackVisits==0 && idle.composedVisits==0,
        "settled bubble retains no animation clock work during explicit idle probes");

    f.objects[2].object.y=260;f.cache.invalidateObject(3);sync(2200);
    check(closeTo(display().y,348.4),"a moved Slot still updates bubble Y after unchanged probes");
    f.objects[2].object.x=1915;f.objects[2].object.y=1000;f.cache.invalidateObject(3);sync(2201);
    check(closeTo(display().x,1832) && closeTo(display().y,1048),
        "moving during one hover keeps the selected side and fits the bubble to the work area");
    bubbleBinding.placement=HoverCallPlacement{0,18,8};
    f.cache.setHoverCallBindings({bubbleBinding,HoverCallBinding{2,3,HoverDisplayMode::Fixed}});
    sync(2202);
    std::cout<<"BUBBLE_EDGE x="<<display().x<<" y="<<display().y<<'\n';
    check(closeTo(display().x,1832) && closeTo(display().y,911.6),
        "a new hover flips below the Slot on its first sample at the top-right edge");
    f.objects[2].object.x=5;f.cache.invalidateObject(3);sync(2203);
    check(closeTo(display().x,88),"left edge preserves8 DIP margin around the full bubble");

    // An unrelated live show causes global transform work, but must not mark
    // a stationary follower or its caption dirty again on every frame.
    auto unrelated=SceneObject::create(4);unrelated.object.x=1300;unrelated.object.y=700;
    f.objects.push_back(std::move(unrelated));f.graph.add(4);
    f.style(3,{Ease::Linear,0,1000});sync(2300);sync(2301);
    f.presentation.clearChanges();f.presentation.resetCounters();
    unsigned bubbleChanges{};
    allocations=0;countAllocations=true;
    for (unsigned i=1;i<=512;++i) {
        f.presentation.advance(at(2301+i));
        for (const auto index:f.presentation.changedIndices()) if (index<2) ++bubbleChanges;
        f.presentation.clearChanges();
    }
    countAllocations=false;
    const auto active=f.presentation.counters();
    check(bubbleChanges==0 && active.composedVisits==512 && allocations==0,
        "unrelated animation frames do not recompose a stationary bubble subtree");
    std::cout<<"BUBBLE_UNRELATED frames512 followerChanges="<<bubbleChanges<<" composed="<<active.composedVisits
        <<" allocations="<<allocations.load()<<'\n';
    f.presentation.advance(at(3400));
    check(!f.presentation.animating(),"unrelated show completion leaves no follower frame reservation");
}

void tooltipFlipTolerance() {
    using namespace hud;
    const auto place=[](const Screen& screen,double sourceY,double offsetY,
        double height=40,std::wstring sourceMonitor={},double margin=8) {
        Fixture f(2);
        auto& bubble=f.objects[0];
        bubble.basic.rectangle.emplace();
        bubble.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
        setObjectSize(bubble,80,height);
        auto& source=f.objects[1];
        source.object.y=sourceY;
        source.object.monitorId=std::move(sourceMonitor);
        source.basic.hoverSend=HoverSendComponent{{1}};
        HoverCallBinding binding{1,2,HoverDisplayMode::FollowHoveredX};
        binding.placement=HoverCallPlacement{0,offsetY,margin};
        f.cache.setHoverCallBindings({binding});
        f.sync(0);
        f.presentation.synchronizeHoverX(f.objects,f.cache,*f.world,screen,at(0));
        return f.presentation.transform(0,f.world->at(1)).y;
    };
    Screen screen{{0,0,1920,1080},96};
    check(closeTo(place(screen,1015,0),1052),"top margin alone keeps the tooltip on the preferred side");
    check(closeTo(place(screen,1032,0),1052),"top overflow of exactly 12 DIP keeps the fitted position");
    check(closeTo(place(screen,1033,0),993),"top overflow greater than 12 DIP flips the tooltip below");
    check(closeTo(place(screen,52,-4),28),"bottom overflow of exactly 12 DIP keeps the fitted position");
    check(closeTo(place(screen,51,-4),95),"bottom overflow greater than 12 DIP flips the tooltip above");
    check(closeTo(place(screen,540,0,1100),540),"oversized tooltip centers on the work-area axis");

    screen.monitors={{L"primary",screen.pixels,screen.pixels,96,1,true},
        {L"secondary",{1920,0,3540,1080},{1920,0,3540,1080},144,1,false}};
    check(closeTo(place(screen,685,0,40,L"secondary"),1052),
        "12 DIP on a 144 DPI source monitor allows up to 18 physical pixels");
    check(closeTo(place(screen,686,0,40,L"secondary"),979),
        "cross-monitor overflow beyond 18 physical pixels flips");

    screen.monitors={{L"primary",screen.pixels,screen.pixels,96,.5,true},
        {L"secondary",{-1920,-240,0,840},{-1910,-200,-25,800},192,.75,false}};
    check(closeTo(place(screen,676,0,40,L"secondary"),2532),
        "exactly 24 physical pixels of top overflow keep the preferred side with the existing margin");
    check(closeTo(place(screen,676.5,0,40,L"secondary"),2429.5),
        "top overflow beyond 24 pixels flips despite different responsive scales and monitor origins");
    check(closeTo(place(screen,46,-6,40,L"secondary"),588),
        "exactly 24 physical pixels of bottom overflow keep the preferred side with the existing margin");
    check(closeTo(place(screen,45.5,-6,40,L"secondary"),702.5),
        "bottom overflow beyond 24 pixels flips above the source");

    screen.monitors.front().layoutScale=1.3;
    check(closeTo(place(screen,672,0,20,L"secondary",0),1280/1.3-10),
        "roundoff in a fractional receiver scale does not flip exactly 24 pixels of overflow");
    check(closeTo(place(screen,672.01,0,20,L"secondary",0),1218.015/1.3-10),
        "fractional-pixel overflow beyond 24 pixels still flips");
}

void adaptiveItemNames() {
    using namespace hud;
    Fixture f(2);f.graph.connect(1,2);
    auto& bubble=f.objects[0];auto& caption=f.objects[1];
    bubble.object.monitorId=L"primary";bubble.object.scale=.8;
    bubble.basic.rectangle.emplace();bubble.basic.childSize=ChildSizeComponent{2,true,true,80,35};
    bubble.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
    caption.object.x=0;caption.object.y=1;caption.object.scale=1.25;caption.object.resizePivotY=ResizePivotY::Bottom;
    caption.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::SlotItemTextDisplay,HoverDisplayMode::Fixed};
    caption.basic.text.emplace();caption.basic.text->fontSize=18;caption.basic.text->width=160;
    const auto savedCaption=*caption.basic.text;const auto savedGeometry=caption.object;
    auto item=SceneObject::create(3);item.object.monitorId=L"primary";item.object.x=18;item.object.y=680;
    f.objects.push_back(std::move(item));f.graph.add(3);
    Screen screen{{0,0,1280,720},96};
    screen.monitors={{L"primary",screen.pixels,{0,0,1280,680},96,1,true},
        {L"compact",{1280,0,1448,168},{1284,0,1448,145},144,1.2,false}};
    HoverCallRuntime calls;
    unsigned sample{};
    const auto synchronize=[&] {
        const auto& indices=f.cache.hierarchy(f.objects,f.graph).indices;
        const auto receivers=calls.automaticNameReceivers(f.objects,indices);
        const auto world=f.cache.worldForNodes(f.objects,f.graph,receivers);
        f.cache.setHoverCallBindings(calls.bindings(f.objects,f.graph,indices,screen,world.get()));
        f.sync(++sample);f.presentation.synchronizeHoverX(f.objects,f.cache,*f.world,screen,at(sample));
        const auto* displayed=f.cache.hoverPresentationObject(2);
        return displayed?displayed->preparedText:std::shared_ptr<const PreparedText>{};
    };
    const auto receive=[&](const std::wstring& name,bool managed) {
        HoverCallContext context;context.sourceId=3;context.world=f.objects[2].object;context.slotItemName=name;
        if (managed) {context.placement=HoverCallPlacement{};context.tooltipItem=3;}
        calls.receive(1,context);context.placement.reset();context.itemText=managed;calls.receive(2,std::move(context));
        return synchronize();
    };
    const auto metrics=[](const PreparedText& prepared) {
        DWRITE_TEXT_METRICS result{};prepared.layout->GetMetrics(&result);return result;
    };
    const auto shortName=receive(L"더보기",false);
    check(shortName && shortName->value.sizeMode==TextSizeMode::Automatic && shortName->width<160 &&
        metrics(*shortName).lineCount==1,"a short legacy name keeps its natural one-line width");
    if (!shortName) return;
    const std::wstring korean=L"아이템 이름이 길어져도 이름의 글자와 버블의 배경이 한 화면 안에 함께 들어가야 합니다 😊";
    const auto wrapped=receive(korean,true);
    check(wrapped && wrapped->value.content==korean && wrapped->width<=160 && metrics(*wrapped).lineCount>1 &&
        wrapped->height>shortName->height,"a Korean name wraps and grows the bubble with its measured height");
    if (!wrapped) return;
    check(synchronize()==wrapped,"the same name, authored format and effective limits reuse the prepared layout");
    check(*f.objects[1].basic.text==savedCaption && f.objects[1].object==savedGeometry,
        "the hover name, its sizing mode and the persisted caption pose remain untouched");
    const auto* shell=f.cache.hoverPresentationObject(1);
    const auto* projected=f.cache.hoverPresentationObject(2);
    check(shell && projected && projected->object.y==savedGeometry.y,"the wrapped caption keeps its alignment in the resizing shell");
    if (shell && projected) {
        const auto glyphs=transformBounds(*textPaintBounds(*projected),projected->object);
        check(glyphs.left>=-shell->object.width/2 && glyphs.right<=shell->object.width/2 &&
            glyphs.top>=-shell->object.height/2 && glyphs.bottom<=shell->object.height/2,
            "the shell encloses the scaled multiline caption, including glyph overhang");
    }
    std::wstring unbroken(250,L'W');unbroken.insert(5,L"\U0001f60a");
    const auto spacious=receive(unbroken,true);
    check(spacious && metrics(*spacious).lineCount>1,"a long unbroken name wraps at shaped character boundaries");
    f.objects[2].object.monitorId=L"compact";f.objects[2].object.y=75;f.cache.invalidateObject(3);
    const auto bounded=synchronize();
    if (spacious && bounded) std::cout<<"ITEM_NAME_BOUNDS spacious="<<spacious->width<<","<<spacious->height<<","<<metrics(*spacious).lineCount
        <<" compact="<<bounded->width<<","<<bounded->height<<","<<metrics(*bounded).lineCount<<" same="<<(spacious==bounded)
        <<" monitor="<<(f.world->at(3).monitorId==L"compact")<<" bubbleMonitor="<<(f.world->at(1).monitorId==L"primary")<<'\n';
    check(bounded && spacious && bounded!=spacious && bounded->width<spacious->width && bounded->height<spacious->height &&
        bounded->value.content==unbroken,"a different DPI and work area remeasure the same name without modifying it");
    if (!bounded) return;
    UINT32 clusterCount{};bounded->layout->GetClusterMetrics(nullptr,0,&clusterCount);
    std::vector<DWRITE_CLUSTER_METRICS> clusters(clusterCount);
    check(SUCCEEDED(bounded->layout->GetClusterMetrics(clusters.data(),clusterCount,&clusterCount)),"trimmed layout exposes valid clusters");
    std::size_t renderedLength{};
    for (const auto& cluster:clusters) renderedLength+=cluster.length;
    check(renderedLength<unbroken.size() && metrics(*bounded).height<=bounded->height,
        "vertical overflow trims to a complete last visible line while retaining the full name");
    const auto& bubblePose=f.world->at(1);
    const auto physical=boundsInPixels(f.cache.localBounds(f.objects,f.graph,1),f.presentation.transform(0,bubblePose),screen);
    const auto area=screen.workArea(L"compact");
    if (physical) std::cout<<"ITEM_NAME_PHYSICAL "<<physical->left<<","<<physical->top<<","<<physical->right<<","<<physical->bottom
        <<" workarea="<<area.left<<","<<area.top<<","<<area.right<<","<<area.bottom<<'\n';
    check(physical && physical->left>=area.left && physical->right<=area.right &&
        physical->top>=area.top && physical->bottom<=area.bottom,"the compact bubble fits in the other monitor's actual work area");
    calls.hold(1,bubblePose);calls.hold(2,f.world->at(2));
    screen.monitors[1].workArea.bottom=100;
    check(synchronize()==bounded,"a retained exit keeps its last measured name and size across a work-area change");
}

void detailScenePresentation() {
    using namespace hud;
    Fixture f(0);
    for (ObjectId id=1;id<=7;++id) {
        auto object=SceneObject::create(id);
        f.objects.push_back(std::move(object));
        f.graph.add(id);
    }
    f.graph.connect(1,2);f.graph.connect(1,3);f.graph.connect(3,4);
    f.graph.connect(1,5);f.graph.connect(5,6);
    f.objects[1].object.sortingLayer=SortingLayer::InventoryHighlight;
    f.objects[2].object.monitorId=L"secondary";
    f.objects[3].object.position=ObjectPosition::Topmost;
    f.objects[4].object.monitorId=L"primary";
    f.objects[6].object.sortingLayer=SortingLayer::InventoryHighlight;
    f.style(3,{},TransitionProfile{Ease::Linear,0,1000});

    f.cache.setDetailSceneDisplay({1,2,0});
    f.sync(0);
    check(!f.presentation.present(0) && !f.presentation.present(1) && !f.presentation.present(3) &&
        !f.presentation.present(5) && f.presentation.present(6),"closed detail scenes omit the shell, backdrop and content");

    f.cache.setDetailSceneDisplay({1,2,3});
    f.sync(10);
    const auto& hierarchy=f.cache.hierarchy(f.objects,f.graph);
    check(f.presentation.present(1) && f.presentation.inputEnabled(3) && !f.presentation.present(5),
        "opening the first detail presents only its own content and the backdrop");
    check(scenePaintOrderKey(f.objects,hierarchy,*f.world,6)<scenePaintOrderKey(f.objects,hierarchy,*f.world,1) &&
        scenePaintOrderKey(f.objects,hierarchy,*f.world,1)<scenePaintOrderKey(f.objects,hierarchy,*f.world,3),
        "detail paint rank keeps the backdrop between main HUD and content despite authored layers");
    Screen screen{{0,0,2560,720},96};
    screen.monitors={{L"primary",{0,0,1280,720},{0,0,1280,680},96,1,true},
        {L"secondary",{1280,0,2560,720},{1280,0,2560,680}}};
    const auto displayed=f.cache.displayedWorld(f.objects,f.graph,screen,OutlineStyle{}.width);
    check(displayed && sceneSurface(displayed->at(4))==desktopFrontSurface &&
        f.objects[3].object.position==ObjectPosition::Topmost,
        "detail projection retains the old desktop-front band and preserves authored position");
    check(displayed && displayed->at(2).monitorId==L"secondary" && displayed->at(4).monitorId==L"secondary" &&
        f.cache.rootOf(f.objects,f.graph,4)==3,
        "detail content keeps its own root monitor under the shared shell");

    const auto activity=f.cache.activityRevision();
    f.cache.setDetailSceneDisplay({1,2,5});
    f.sync(20);
    check(f.cache.activityRevision()==activity+4 && f.presentation.present(0) && f.presentation.present(1),
        "switching detail scenes changes only the old and new content, not the shared shell or backdrop");
    check(!f.presentation.present(3) && !f.presentation.inputEnabled(3) && f.presentation.inputEnabled(5),
        "a switched detail cannot retain release frames or input above the next scene");
    const auto switched=f.cache.displayedWorld(f.objects,f.graph,screen,OutlineStyle{}.width);
    check(switched && switched->at(2).monitorId==L"primary" && switched->at(6).monitorId==L"primary",
        "the same backdrop follows the newly active detail's monitor");
    check(std::ranges::all_of(f.objects,[](const auto& object){return object.object.active;}),
        "the detail display state never changes authored Active values");
    f.cache.setDetailSceneDisplay({1,2,0});
    f.sync(30);
    check(!f.presentation.present(1) && !f.presentation.present(5) && f.presentation.present(6),
        "closing a detail returns to the main scene alone");
}

void behavior() {
    using namespace hud;
    emphasisBehavior();
    ordinaryObjectHoverX();
    tooltipFlipTolerance();
    adaptiveItemNames();
    detailScenePresentation();
    {
        // Mirror Sponge's stored .8 parent and1.25 text scales without GPU,
        // font measurement or any normal profile. PreparedText is geometry only.
        Fixture f(2);f.graph.connect(1,2);
        auto slot=SceneObject::createSlot(3);slot.object.x=800;slot.object.y=200;
        slot.basic.hoverSend=HoverSendComponent{{1,2}};
        f.objects.push_back(std::move(slot));f.graph.add(3);
        auto& bubble=f.objects[0];auto& caption=f.objects[1];
        bubble.object.x=960;bubble.object.y=292;bubble.object.scale=.8;
        bubble.object.width=150;bubble.object.height=68;
        bubble.basic.rectangle.emplace(); // Full bubble body assumed by the placement oracle.
        bubble.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredX};
        bubble.basic.childSize=ChildSizeComponent{2,true,true,100,50};
        caption.object.x=-.6231689453125;caption.object.y=.5572509765625;caption.object.scale=1.25;
        caption.object.width=50;caption.object.height=18;caption.basic.text.emplace();
        caption.basic.text->content=L"더보기";caption.basic.text->fontSize=18;caption.basic.text->weight=900;
        caption.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::SlotItemTextDisplay,HoverDisplayMode::Fixed};
        auto prepared=std::make_shared<PreparedText>();prepared->value=*caption.basic.text;
        prepared->width=50;prepared->height=18;caption.preparedText=prepared;
        caption.textWidth=50;caption.textHeight=18;
        f.style(0,{Ease::Out,0,200},{Ease::Linear,0,250});f.style(1,{},{});
        bubble.basic.animation->showStartScale=.2;
        f.setActive(0,false);f.setActive(1,false);f.sync(0);
        const Screen screen{{0,0,1920,1080},96};
        const auto syncHover=[&](double time) {
            f.sync(time);f.presentation.synchronizeHoverX(f.objects,f.cache,*f.world,screen,at(time));
        };
        HoverCallBinding parentBinding{1,3,HoverDisplayMode::FollowHoveredX};
        parentBinding.placement=HoverCallPlacement{0,18,8};
        HoverCallBinding childBinding{2,3,HoverDisplayMode::Fixed};childBinding.textLayout=prepared;
        const auto bindings=[&](bool frozen) {
            auto parent=parentBinding,child=childBinding;
            if (frozen) { parent.frozenWorld=f.world->at(1);child.frozenWorld=f.world->at(2); }
            f.cache.setHoverCallBindings({parent,child});
        };
        f.setActive(0,true);f.setActive(1,true);bindings(false);
        f.presentation.cancelRelease(1,at(0),false);f.presentation.cancelRelease(2,at(0),false);syncHover(0);
        const auto parentBase=f.world->at(1),childBase=f.world->at(2);
        check(closeTo(parentBase.scale,.8) && closeTo(childBase.scale,1),"Sponge stored parent/text scales remain independent of presentation");
        check(!bubble.basic.animation->value.animated(),"Sponge X interpolation is Off in the inheritance case");
        for (const auto time:{0.0,33.3333333333,66.6666666667,100.0,150.0,200.0}) {
            f.presentation.advance(at(time));
            const auto parent=f.presentation.transform(0,parentBase),child=f.presentation.transform(1,childBase);
            const auto expected=.2+.8*AnimationSystem::eased(Ease::Out,time/200);
            check(closeTo(parent.scale/parentBase.scale,expected),"parent uses20%-100% Ease Out over200ms");
            check(closeTo(child.scale/childBase.scale,expected),"Off text child inherits exactly the parent scale at every sample");
            check(closeTo(f.presentation.localScale(1),1),"text does not add another local show scale");
            // Factory Slot height60: 200+30+68*.8/2+18*.8=271.6.
            check(closeTo(parent.y,271.6) && closeTo(parent.x,800),"bubble follows Slot XY with18 DIP scaled gap throughout show");
            const auto* projected=f.cache.hoverPresentationObject(2);
            const auto text=textRenderItem(projected?*projected:caption,child,screen,1,childBase.scale);
            check(text.has_value(),"prepared child text has render geometry throughout parent show");
            if (text) {
                const auto glyphScale=(text->geometry.right-text->geometry.left)*screen.renderFactor()/prepared->width;
                check(closeTo(glyphScale,child.scale),"text geometry uses inherited scale rather than its full logical size");
                check(closeTo(text->textRasterScale,childBase.scale),"text raster scale stays stable while visual scale animates");
            }
        }
        f.presentation.beginRelease(1,bubble.basic.animation->release,at(250));
        f.presentation.beginRelease(2,caption.basic.animation->release,at(250));
        f.setActive(0,false);f.setActive(1,false);bindings(true);syncHover(250);f.presentation.advance(at(300));
        f.setActive(0,true);f.setActive(1,true);bindings(false);
        f.presentation.cancelRelease(1,at(300),true);f.presentation.cancelRelease(2,at(300),true);syncHover(300);
        check(closeTo(f.presentation.transform(0,f.world->at(1)).scale/.8,1) &&
            closeTo(f.presentation.transform(1,f.world->at(2)).scale,1) && closeTo(f.presentation.localScale(1),1),
            "visible re-entry restores the one inherited scale without replaying a child effect");
        f.presentation.beginRelease(1,bubble.basic.animation->release,at(400));
        f.presentation.beginRelease(2,caption.basic.animation->release,at(400));
        f.setActive(0,false);f.setActive(1,false);bindings(true);syncHover(400);f.presentation.advance(at(650));
        f.presentation.clearFinishedReleases();f.cache.setHoverCallBindings({});syncHover(650);
        check(!f.presentation.present(0) && !f.presentation.present(1),"parent completion closes both inherited presentations");
        f.setActive(0,true);f.setActive(1,true);bindings(false);
        f.presentation.cancelRelease(1,at(700),false);f.presentation.cancelRelease(2,at(700),false);syncHover(700);
        check(closeTo(f.presentation.transform(0,f.world->at(1)).scale/.8,.2) &&
            closeTo(f.presentation.transform(1,f.world->at(2)).scale,.2) && closeTo(f.presentation.localScale(1),1),
            "fully hidden re-entry starts both parent and Off text at the same20% scale once");
        f.presentation.advance(at(900));
        check(!f.presentation.animating() && closeTo(bubble.object.scale,.8) && closeTo(caption.object.scale,1.25),
            "show completion becomes idle without changing stored parent/text scales");
    }
    {
        Fixture f;
        f.objects[1]=SceneObject::createSlot(2);f.objects[2]=SceneObject::createItem(3);f.objects[3]=SceneObject::createSlot(4);
        f.objects[1].object.x=10;f.objects[1].object.y=0;f.objects[2].object.x=5;f.objects[2].object.y=0;
        f.objects[3].object.x=200;f.objects[3].object.y=0;f.graph.connect(1,4);f.cache.invalidateStructure();
        f.style(0,{Ease::Linear,0,1000});f.style(1,{Ease::Linear,0,2000});
        f.style(2,{Ease::Linear,0,500});f.style(3,{Ease::Linear,0,1000});f.sync(0);f.presentation.advance(at(250));
        const auto slot=f.presentation.transform(3,f.world->at(4));
        const auto item=linkedItemSurfaceDisplay(slot,f.world->at(2),f.presentation.localTransform(2,f.world->at(3)),1.3);
        check(closeTo(item.x,281.43828125) && closeTo(item.scale,.947156640625),
            "linked Item carries destination ancestry and source local effect once");
        const auto stale=linkedItemSurfaceDisplay(slot,f.world->at(2),f.presentation.transform(2,f.world->at(3)),1.3);
        check(!closeTo(stale.x,item.x) && !closeTo(stale.scale,item.scale),
            "full source Item transform would duplicate animated source ancestry on an alias");
    }
    {
        Fixture f;
        f.style(0,{Ease::Linear,0,1000});f.style(1,{Ease::Linear,0,2000});
        f.sync(0);f.presentation.advance(at(500));
        check(closeTo(f.presentation.localOpacity(0),0.5) && closeTo(f.presentation.localOpacity(1),0.25),"independent local show curves");
        check(closeTo(f.presentation.opacity(1),0.125) && closeTo(f.presentation.opacity(2),0.125),"each ancestor opacity composed once");
        check(closeTo(f.presentation.localScale(0),0.925) && closeTo(f.presentation.localScale(1),0.8875),"existing show scale preserved");
        const auto transformed=f.presentation.transform(1,f.world->at(2));
        check(closeTo(transformed.x,109.25) && closeTo(transformed.scale,0.925*0.8875),"parent pivot and local scale compose");
    }
    {
        Fixture f(3);
        const Screen screen{{0,0,640,480},96};
        for (std::size_t index=0;index<2;++index) {
            f.style(index);
            f.objects[index].basic.image.emplace();
            auto& clip=f.objects[index].basic.animation->clips[AnimationTrigger::Show];
            clip.effects={{AnimationEffectKind::Scale,true,0,1,0,0,{Ease::OutBack,index==0?50.0:100.0,300}},
                {AnimationEffectKind::Opacity,true,0,1,0,0,{Ease::Out,0,180}}};
        }
        f.objects[2].basic.image.emplace();
        f.setActive(0,false);f.sync(0);f.presentation.clearChanges();
        f.setActive(0,true);f.sync(10);f.presentation.clearChanges();
        const auto current=[&](std::size_t index) {
            return f.presentation.transform(index,f.world->at(f.objects[index].id));
        };
        f.presentation.advance(at(26));
        check(f.presentation.changes().transform && f.presentation.opacity(0)>0 &&
            f.presentation.present(0) && current(0).scale==0 &&
            !objectGeometry(f.objects[0],current(0),screen),
            "a delayed Show may change opacity before an image can have a visual");
        f.presentation.clearChanges();
        f.presentation.advance(at(76));
        check(current(0).scale>0 && current(1).scale==0 && current(2).scale==0 &&
            objectGeometry(f.objects[0],current(0),screen) && !objectGeometry(f.objects[2],current(2),screen),
            "a delayed child keeps its own and inherited image geometry collapsed after the parent starts");
        f.presentation.clearChanges();
        f.presentation.advance(at(126));
        const auto changed=f.presentation.changedIndices();
        check(f.presentation.changes().transform && current(1).scale>0 && current(2).scale>0 &&
            std::find(changed.begin(),changed.end(),2)!=changed.end() &&
            objectGeometry(f.objects[2],current(2),screen) &&
            objectGeometry(f.objects[2],f.presentation.inputTransform(2,f.world->at(3)),screen),
            "the first positive scale queues the previously collapsed descendant for visual and input admission");
        f.presentation.advance(at(411));
        check(!f.presentation.animating() && closeTo(current(2).scale,1) && closeTo(f.presentation.opacity(2),1),
            "the staggered Show settles at the saved pose without ongoing presentation work");
    }
    {
        Fixture f;
        f.graph.connect(1,4);f.setActive(3,false);
        f.style(0,{}, {Ease::Linear,0,500});f.sync(0);f.presentation.takeChanges();
        check(f.presentation.releaseCapable(0) && f.presentation.releaseCapable(1) && !f.presentation.releaseCapable(4),"release eligibility inherited once");
        check(f.presentation.beginRelease(1,{Ease::Linear,0,500},at(100)),"parent release retained");
        check(f.presentation.beginRelease(2,{},at(100)),"child without exit clip retained by parent");
        check(f.presentation.held(2) && !f.presentation.inputEnabled(0) && !f.presentation.inputEnabled(2),"entire retained subtree stops input immediately");
        check(!f.presentation.present(3) && f.presentation.newlyHeldIndices().size()==3,"previously inactive child never retained");
        f.presentation.takeChanges();f.presentation.advance(at(350));
        check(closeTo(f.presentation.opacity(0),0.5) && closeTo(f.presentation.opacity(2),0.5),"parent-only fade reaches nested descendants");
        check(closeTo(f.presentation.localOpacity(1),1),"inherited fade does not duplicate child local opacity");
        check(f.presentation.changes().opacity && !f.presentation.changes().transform && !f.presentation.changes().lifetime,"alpha frame reports no layout or lifetime change");
        f.presentation.advance(at(600));
        check(!f.presentation.present(0) && !f.presentation.present(2) && !f.presentation.hasRetainedPresentation(),"parent completion closes retained descendants");
        check(f.presentation.finishedReleases().size()==3 && !f.presentation.animating(),"finished IDs include retained child receivers and driver becomes idle");
    }
    {
        Fixture f;f.sync(0);
        f.presentation.beginRelease(1,{Ease::Linear,0,500},at(100));
        f.presentation.beginRelease(2,{Ease::Linear,0,1000},at(100));
        f.presentation.advance(at(350));
        check(closeTo(f.presentation.localOpacity(1),0.75) && closeTo(f.presentation.opacity(2),0.375),"explicit child and parent release effects each apply once");
        f.presentation.advance(at(600));
        check(!f.presentation.present(2) && !f.presentation.animating(),"parent completion cancels longer descendant clip");
    }
    {
        Fixture f;
        f.style(0,{}, {Ease::Linear,0,500});f.style(1,{}, {Ease::Linear,0,500});f.sync(0);
        f.setActive(0,false);f.sync(100);f.presentation.advance(at(350));
        check(f.presentation.releasing(1) && closeTo(f.presentation.localOpacity(1),0.5),"effective parent OFF starts a child's declared exit clip");
        check(closeTo(f.presentation.opacity(1),0.25) && f.objects[1].object.active,"explicit child exit composes once without changing local Active");
    }
    {
        Fixture f;f.style(0,{Ease::Linear,0,1000},{Ease::Linear,0,500});f.sync(0);
        f.setActive(0,false);f.sync(0);
        check(!f.presentation.hasRetainedPresentation() && !f.presentation.animating(),"zero-opacity OFF cannot leave an unscheduled retained lifetime");
    }
    {
        Fixture f;f.style(0,{Ease::Linear,0,500},{Ease::Linear,0,500});f.sync(0);f.sync(500);
        f.setActive(0,false);f.sync(600);
        check(f.presentation.present(0) && f.presentation.held(2) && !f.presentation.inputEnabled(2),"ordinary Active OFF retains presentation while input is off");
        f.presentation.advance(at(850));
        check(closeTo(f.presentation.opacity(2),0.5),"ordinary Active OFF uses release curve");
        f.objects[0].object.x=600;f.cache.invalidateObject(1);f.sync(850);
        check(closeTo(f.presentation.pose(0).x,100),"exit pose stays at last displayed position");
        f.setActive(0,true);f.sync(850);
        check(closeTo(f.presentation.localOpacity(0),0.5) && !f.presentation.held(2),"ordinary Active ON resumes show from current opacity");
        f.presentation.advance(at(1100));
        check(closeTo(f.presentation.opacity(2),0.75),"resumed show does not restart from zero");
    }
    {
        Fixture f;f.sync(0);
        f.presentation.beginRelease(1,{Ease::Linear,0,500},at(100));
        f.presentation.beginRelease(2,{},at(100));
        f.presentation.advance(at(300));
        f.presentation.cancelRelease(1,at(300),true);f.presentation.cancelRelease(2,at(300),true);f.sync(300);
        check(closeTo(f.presentation.opacity(2),1) && !f.presentation.held(2) && f.presentation.inputEnabled(2),"hover re-entry restores full opacity and cancels inherited lifetime");
        f.presentation.advance(at(1000));
        check(f.presentation.present(2) && closeTo(f.presentation.opacity(2),1),"canceled completion never hides re-entered text");
    }
    {
        Fixture f;f.sync(0);
        f.presentation.beginRelease(1,{Ease::Linear,0,500},at(0));f.presentation.advance(at(500));
        f.presentation.cancelRelease(1,at(500),true);f.sync(500);
        check(f.presentation.finishedReleases().empty() && f.presentation.present(2),"same-frame re-entry invalidates unconsumed completion IDs");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.style(1,{}, {Ease::Linear,0,1000});f.sync(0);
        f.setActive(0,false);f.sync(100);f.presentation.advance(at(200));
        check(f.presentation.finishRelease(2),"finishRelease accepts a retained receiver subtree");
        check(f.presentation.present(0) && f.presentation.held(0) && !f.presentation.present(1) && !f.presentation.present(2),"finishRelease closes only the requested subtree");
        check(f.presentation.finishedReleases().size()==2 && f.presentation.present(4),"targeted finish exposes child IDs and preserves unrelated objects");
        check(!f.presentation.finishRelease(999),"finishRelease rejects a missing ID without affecting other clips");
        f.presentation.cancelRelease(2,at(200),true);f.setActive(0,true);f.presentation.cancelRelease(1,at(200),true);f.sync(200);
        check(f.presentation.finishedReleases().empty() && f.presentation.present(2),"targeted finish completion cannot erase a rapid new entry");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.setActive(0,false);f.sync(0);
        f.presentation.finishRelease(1);
        check(f.presentation.finishRelease(1,false),"reset clears reopen suppression even on an already hidden receiver");
        f.sync(100);check(!f.presentation.present(0),"reset keeps a logically inactive receiver hidden");
        f.setActive(0,true);f.sync(100);
        check(f.presentation.present(0) && f.presentation.inputEnabled(0),"explicit Active ON after reset can preview the receiver");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.sync(0);f.setActive(0,false);f.sync(100);
        f.presentation.advance(at(200));f.objects[0].disabledComponents.insert(ComponentType::Animation);
        f.cache.invalidateObject(1);f.presentation.invalidate();f.sync(200);
        check(!f.presentation.present(0) && !f.presentation.hasRetainedPresentation() && !f.presentation.animating(),"disabling root animation immediately ends its old release");
        check(f.presentation.finishedReleases().size()==3 && !f.presentation.releaseCapable(1),"disabled root releases resources and eligibility through descendants");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.sync(0);
        f.presentation.beginRelease(1,{Ease::Linear,0,500},at(100));
        f.objects[0].basic.animation.reset();f.cache.invalidateObject(1);f.presentation.invalidate();f.sync(200);
        check(!f.presentation.present(0) && !f.presentation.animating(),"removing AnimationComponent cancels an explicit hover release");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.style(1,{}, {Ease::Linear,0,500});f.sync(0);
        f.setActive(0,false);f.sync(100);f.presentation.advance(at(350));
        check(closeTo(f.presentation.opacity(1),0.25),"child local release is active before component disable");
        f.objects[1].disabledComponents.insert(ComponentType::Animation);
        f.cache.invalidateObject(2);f.presentation.invalidate();f.sync(350);
        check(!f.presentation.releasing(1) && f.presentation.held(1) && closeTo(f.presentation.localOpacity(1),1),"disabled child drops only its local track under a retained parent");
        check(closeTo(f.presentation.opacity(2),0.5) && closeTo(f.presentation.localScale(1),1) && !f.presentation.inputEnabled(2),"child inherits parent fade with neutral local scale and input off");
        f.presentation.advance(at(600));
        check(!f.presentation.present(2) && !f.presentation.animating(),"disabled child retains no lifetime beyond its parent");
    }
    {
        Fixture f;f.style(0,{}, {Ease::Linear,0,500});f.sync(0);f.setActive(0,false);f.sync(100);
        f.presentation.advance(at(350));f.objects[0].basic.animation->release={Ease::Linear,0,1000};
        f.cache.invalidateObject(1);f.presentation.invalidate();f.sync(350);
        check(closeTo(f.presentation.opacity(0),0.5),"changing exit style retains the current displayed opacity");
        f.presentation.advance(at(850));
        check(closeTo(f.presentation.opacity(0),0.25) && f.presentation.present(0),"new exit style starts its duration at the current value");
        f.presentation.advance(at(1350));check(!f.presentation.present(0),"retargeted exit completes at its new deadline");
    }
    {
        Fixture f;f.style(4,{Ease::Linear,0,1000});f.sync(0);f.sync(250);
        f.presentation.beginRelease(1,{Ease::Linear,0,500},at(250));f.presentation.cancelAllReleases();
        check(!f.presentation.present(0) && f.presentation.present(4) && f.presentation.animating(),"release reset leaves unrelated steady/show objects intact");
        f.presentation.advance(at(500));
        check(closeTo(f.presentation.opacity(4),0.5),"unrelated show clip continues after release reset");
    }
    {
        Fixture f;f.sync(0);f.presentation.beginRelease(1,{Ease::Linear,0,500},at(100));
        f.graph.disconnect(1,2);f.cache.invalidateStructure();f.sync(200);
        check(!f.presentation.hasRetainedPresentation() && f.presentation.retiredPresentations().size()==3,"graph edits retire stale held IDs");
        f.presentation.clearRetiredPresentations();
        check(f.presentation.retiredPresentations().empty(),"retired IDs are explicitly acknowledged");
    }
    for (const std::size_t count:{100u,1000u,4096u}) {
        Fixture f(count);f.sync(0);f.presentation.beginRelease(1,{Ease::Linear,0,1000},at(100));
        f.presentation.clearChanges();f.presentation.resetCounters();allocations=0;countAllocations=true;
        f.presentation.advance(at(200));
        countAllocations=false;
        const auto counters=f.presentation.counters();
        check(counters.trackVisits==1 && counters.composedVisits==3 && counters.hierarchyRebuilds==0,"alpha work limited to active track and affected subtree");
        check(allocations==0 && counters.storageGrowths==0,"warmed alpha tick performs no allocation");
        check(f.presentation.changedIndices().size()==3 && !f.presentation.changes().transform,"sparse changed indices exclude unrelated scene objects");
    }
}
#endif

// This identical show workload can also be compiled against the original
// Presentation header, supplied by the root's frozen baseline artifact.
void benchmark(bool release) {
    using namespace hud;
    constexpr unsigned iterations=2000000;
    for (const std::size_t count:{100u,1000u,4096u}) {
        Fixture f(count);
        if (!release) f.style(0,{Ease::Linear,0,10000000});
        f.sync(0);
#if !defined(HUD_PRESENTATION_BASELINE_HEADER)
        if (release) f.presentation.beginRelease(1,{Ease::Linear,0,10000000},at(0));
        f.presentation.clearChanges();f.presentation.resetCounters();
#else
        if (release) continue;
#endif
        FILETIME created{},exited{},kernelBefore{},userBefore{},kernelAfter{},userAfter{};
        GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernelBefore,&userBefore);
        ULONG64 cyclesBefore{},cyclesAfter{};
        QueryThreadCycleTime(GetCurrentThread(),&cyclesBefore);
        allocations=0;countAllocations=true;
        const auto start=Clock::now();
        for (unsigned tick=1;tick<=iterations;++tick) {
            const auto now=at(tick);
            f.presentation.advance(now);
            f.presentation.synchronize(f.objects,f.graph,f.cache,*f.world,f.pending,now);
#if !defined(HUD_PRESENTATION_BASELINE_HEADER)
            f.presentation.clearChanges();
#endif
        }
        const auto elapsed=std::chrono::duration<double,std::micro>(Clock::now()-start).count();
        countAllocations=false;
        QueryThreadCycleTime(GetCurrentThread(),&cyclesAfter);
        GetProcessTimes(GetCurrentProcess(),&created,&exited,&kernelAfter,&userAfter);
        const auto time=[](FILETIME value) {
            return (static_cast<std::uint64_t>(value.dwHighDateTime)<<32)|value.dwLowDateTime;
        };
        const auto cpuUs=double(time(kernelAfter)-time(kernelBefore)+time(userAfter)-time(userBefore))/10;
        std::cout<<"{\"mode\":\""<<(release?"release":"show")<<"\",\"objects\":"<<count
            <<",\"iterations\":"<<iterations<<",\"elapsedUs\":"<<elapsed<<",\"cpuUs\":"<<cpuUs
            <<",\"threadCycles\":"<<(cyclesAfter-cyclesBefore)<<",\"allocations\":"<<allocations.load();
#if !defined(HUD_PRESENTATION_BASELINE_HEADER)
        const auto counters=f.presentation.counters();
        std::cout<<",\"trackVisits\":"<<counters.trackVisits<<",\"composedVisits\":"<<counters.composedVisits
            <<",\"hierarchyRebuilds\":"<<counters.hierarchyRebuilds<<",\"storageGrowths\":"<<counters.storageGrowths;
#endif
        std::cout<<"}\n";
    }
}
}

int main(int argc,char** argv) {
    if (argc==2 && std::string_view(argv[1])=="--benchmark") { benchmark(false);return 0; }
    if (argc==2 && std::string_view(argv[1])=="--benchmark-release") { benchmark(true);return 0; }
#if !defined(HUD_PRESENTATION_BASELINE_HEADER)
    if (argc==2 && std::string_view(argv[1])=="--automatic-detail-entrance") {
        automaticDetailEntrance();
        std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
    }
    if (argc==2 && std::string_view(argv[1])=="--hover-follow") {
        ordinaryObjectHoverX();bubbleFollowCost();
        std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
    }
    automaticDetailEntrance();
    behavior();
    bubbleFollowCost();
#endif
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
