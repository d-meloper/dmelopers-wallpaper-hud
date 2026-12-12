#include "native/domains/rendering/scene_presentation.hpp"
#include "native/domains/scene/scene_runtime.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
int failures{}, checks{};
void check(bool value, std::string_view name) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << name << '\n'; }
}
bool approxEqual(double a, double b) { return std::abs(a-b)<1e-8; }
}

int main() {
    using namespace hud;
    const Screen screen{{-100,-50,1820,1030},144};
    auto group=SceneObject::create(1); group.object={300,250,1.25};
    auto slot=SceneObject::createSlot(2); slot.object={30,20,.8};setObjectSize(slot,60,60);
    auto item=SceneObject::createItem(3); item.object={2,-3,.75};
    setObjectSize(item,40,30); item.object.leftClickAllowed=item.object.dragAllowed=item.object.rightClickAllowed=false;
    auto other=SceneObject::createImage(4); other.object={350,280,.9};setObjectSize(other,80,70);
    auto nested=SceneObject::create(5); nested.object={-20,15,1.1};
    auto leaf=SceneObject::createImage(6); leaf.object={20,10,.6};setObjectSize(leaf,50,30);
    // Source-vector and hierarchy orders intentionally differ.
    std::vector<SceneObject> scene{item,other,leaf,group,nested,slot};
    for (auto& object:scene) if (!object.item()) {
        object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=true;
    }
    ObjectGraph graph;
    for (const auto& object:scene) graph.add(object.id);
    graph.connect(1,2); graph.connect(2,3); graph.connect(1,5); graph.connect(5,6);
    SceneCache cache;
    auto verify=[&] {
        const auto expected=sceneTransforms(scene,graph);
        const auto actual=cache.activeWorld(scene,graph);
        check(expected && actual,"valid cached and uncached scene snapshots");
        if (!expected || !actual) return;
        for (const auto& object:scene) {
            const auto& x=expected->at(object.id); const auto& y=actual->at(object.id);
            check(x.active==y.active,"effective activity matches full hierarchy resolution");
            if (x.active) check(approxEqual(x.x,y.x) && approxEqual(x.y,y.y) && approxEqual(x.scale,y.scale) &&
                x.position==y.position && x.loadOrder==y.loadOrder,"active cached transforms and order match full resolution");
        }
        std::vector<std::size_t> visible;
        for (auto index:sceneOrder(scene,true,&*expected))
            if (expected->at(scene[index].id).active && objectGeometry(scene[index],expected->at(scene[index].id),screen))
                visible.push_back(index);
        check(cache.visibleOrder(scene,graph,screen)==visible,"visible cache preserves placement, load and source order");
        for (const auto& object:scene) {
            const auto& world=expected->at(object.id);
            const auto point=screen.toPixels({world.x,world.y});
            for (auto purpose:{PointerTarget::Any,PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Drag,PointerTarget::Hover})
                check(hitScene(scene,graph,screen,point,purpose,&cache)==hitScene(scene,graph,screen,point,purpose),
                    "cached input agrees with full hit testing and slot ownership");
        }
    };
    verify();
    // Cover local edits and simultaneous ancestor/descendant edits without
    // relying on wall-clock timing, windows, user data or GPU availability.
    std::uint32_t random=0x137a02u;
    auto next=[&] { random=random*1664525u+1013904223u; return random; };
    for (unsigned round=0;round<240;++round) {
        for (unsigned edit=0;edit<3;++edit) {
            auto& object=scene[(next()>>16)%scene.size()]; const auto value=next();
            switch ((value>>24)%10) {
            case 0: object.object.x=double(value%600)-100; break;
            case 1: object.object.y=double(value%500)-50; break;
            case 2: object.object.scale=.25+double(value%8)/4; break;
            case 3: object.object.active=!object.object.active; break;
            case 4: object.object.loadOrder=static_cast<int>(value%9)-4; break;
            case 5: object.object.position=static_cast<ObjectPosition>(value%3); break;
            case 6: object.object.leftClickAllowed=!object.object.leftClickAllowed; break;
            case 7: object.object.dragAllowed=!object.object.dragAllowed; break;
            case 8: object.object.rightClickAllowed=!object.object.rightClickAllowed; break;
            case 9: object.object.hoverEnabled=!object.object.hoverEnabled; break;
            }
            cache.invalidateObject(object.id);
        }
        verify();
    }
    for (auto& object:scene) { object.object.active=true; cache.invalidateObject(object.id); }
    verify();
    const auto oldSnapshot=cache.activeWorld(scene,graph);
    const auto oldPosition=oldSnapshot->at(1).x;
    const auto parent=std::find_if(scene.begin(),scene.end(),[](const auto& object) { return object.id==1; });
    parent->object.active=false; cache.invalidateObject(1); verify();
    parent->object.x+=100; parent->object.scale*=2; cache.invalidateObject(1); verify();
    const auto inactive=std::find_if(scene.begin(),scene.end(),[](const auto& object) { return object.id==6; });
    inactive->object.active=false; cache.invalidateObject(6);
    parent->object.active=true; cache.invalidateObject(1); verify();
    check(!cache.activeWorld(scene,graph)->at(6).active,"reactivating a parent preserves an independently disabled descendant");
    check(oldSnapshot->at(1).x==oldPosition && oldSnapshot->at(1).active,"retained snapshots stay immutable after cache updates");
    std::reverse(scene.begin(),scene.end()); cache.invalidateStructure(); verify();
    graph.disconnect(5,6); graph.connect(4,6); verify();

    // A hover receiver follows its source through a transient binding. The
    // sender and receiver keep their stored transforms and graph edges.
    auto sender=std::find_if(scene.begin(),scene.end(),[](const auto& object) { return object.id==2; });
    sender->basic.hoverSend=HoverSendComponent{{7}};
    const auto sourceSize=std::pair{sender->object.width,sender->object.height};
    auto receiver=SceneObject::createImage(7);
    receiver.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::FollowHoveredObject};
    receiver.object.x=3; receiver.object.y=2; receiver.object.scale=.8;
    receiver.object.leftClickAllowed=receiver.object.dragAllowed=receiver.object.rightClickAllowed=false;setObjectSize(receiver,60,60);
    scene.push_back(receiver); graph.add(7);
    cache.setHoverCallBindings({HoverCallBinding{7,2,HoverDisplayMode::FollowHoveredObject}});
    auto bound=cache.activeWorld(scene,graph);
    check(bound && bound->at(7).active && approxEqual(bound->at(7).x,bound->at(2).x) &&
        approxEqual(bound->at(7).y,bound->at(2).y) && approxEqual(bound->at(7).scale,.8*bound->at(2).scale) &&
        cache.hoverFollowSize(scene,7)==sourceSize,
        "hover receiver follows the source transform and common size");
    cache.setHoverCallBindings({});
    const auto unbound=cache.activeWorld(scene,graph);
    check(unbound && approxEqual(unbound->at(7).x,3) && approxEqual(unbound->at(7).y,2) &&
        scene.back().object.x==3 && scene.back().object.y==2 && !graph.parent(7),
        "ending the hover binding restores the receiver's local transform without a graph edge");

    auto animatedParent=SceneObject::create(101); animatedParent.object={200,200,1};
    animatedParent.basic.animation.emplace();animatedParent.basic.animation->show={Ease::Linear,0,1000};
    auto animatedChild=SceneObject::createImage(102); animatedChild.object={20,0,1};
    setObjectSize(animatedChild,40,40);
    animatedChild.basic.animation.emplace();animatedChild.basic.animation->show={Ease::Linear,0,2000};
    std::vector<SceneObject> animated{animatedChild,animatedParent};
    ObjectGraph animationGraph; animationGraph.add(101); animationGraph.add(102);
    animationGraph.connect(101,102); SceneCache animationCache; ScenePresentation presentation;
    const auto start=ScenePresentation::Clock::time_point{};
    auto presentAt=[&](double seconds) {
        const auto world=animationCache.activeWorld(animated,animationGraph);
        animationCache.renderOrder(animated,animationGraph,screen);
        presentation.synchronize(animated,animationGraph,animationCache,*world,{},
            start+std::chrono::duration_cast<ScenePresentation::Clock::duration>(std::chrono::duration<double>(seconds)));
    };
    presentAt(0); presentAt(.5);
    check(approxEqual(presentation.opacity(1),.5) && approxEqual(presentation.opacity(0),.125),
        "parent and child entry fades use independent durations and composed opacity");
    check(approxEqual(presentation.transform(0,Object{}).scale,.925*.8875),
        "parent and child entry scale composition stays independent of logical scale");
    animated[1].object.active=false; animationCache.invalidateObject(101); presentAt(.6);
    check(!presentation.present(0) && !presentation.present(1) && !presentation.animating(),
        "hiding a parent immediately cancels every descendant entry animation");
    animated[1].object.active=true; animationCache.invalidateObject(101); presentAt(10);
    check(presentation.present(0) && presentation.present(1) && presentation.opacity(0)==0,
        "reactivation starts entry animations without including hidden wall-clock time");
    presentAt(12);
    check(presentation.opacity(0)==1 && presentation.opacity(1)==1 && !presentation.animating() &&
        !presentation.transformed(0) && !presentation.transformed(1),"completed entry animations return to identity transforms");

    DecodedImage gif;
    gif.frames={{0,0,0,30},{0,0,0,70},{0,0,0,100}};
    gif.frameEndsMs={30,100,200}; gif.durationMs=200; gif.loopCount=0;
    AnimationState playback; playback.updated=start; playback.clockActive=true;
    playback.advanceTo(start+std::chrono::milliseconds(75),gif);
    check(playback.playback.positionMs==75 && playback.playback.frame(gif.frameEndsMs)==1,
        "animation state samples original variable frame durations");
    playback.clockActive=false;
    playback.advanceTo(start+std::chrono::hours(1),gif);
    check(playback.playback.positionMs==75,"inactive animation clock preserves its exact phase");
    playback.clockActive=true; playback.playback.speed=2;
    playback.advanceTo(start+std::chrono::hours(1)+std::chrono::milliseconds(25),gif);
    check(playback.playback.positionMs==125 && playback.playback.frame(gif.frameEndsMs)==2,
        "reactivated animation continues its phase at the object's speed");

    // Property edits and history restoration must notify the playback owner
    // even when effective Active and image geometry have not changed.
    auto intervalGif=SceneObject::createImage(201);
    intervalGif.object={100,100,1}; setObjectSize(intervalGif,40,40);
    intervalGif.basic.image->image=std::make_shared<DecodedImage>(gif);
    intervalGif.basic.image->animation.emplace();
    std::vector<SceneObject> intervalScene{intervalGif};
    ObjectGraph intervalGraph; intervalGraph.add(intervalGif.id);
    SceneCache intervalCache;
    intervalCache.activeWorld(intervalScene,intervalGraph);
    intervalCache.takeActivityChecks();
    const auto intervalActivity=[&](std::int32_t interval,bool historyRestore) {
        intervalScene[0].object.updateMs=interval;
        if (historyRestore) intervalCache.invalidateObjects();
        else intervalCache.invalidateObject(intervalGif.id);
        intervalCache.activeWorld(intervalScene,intervalGraph);
        return intervalCache.takeActivityChecks().contains(intervalGif.id);
    };
    check(intervalActivity(0,false),"enabling GIF updates queues an activity transition");
    check(intervalActivity(-1,false),"disabling GIF updates queues an activity transition");
    check(intervalActivity(0,true),"history-restored GIF update interval queues an activity transition");
    check(!intervalActivity(0,false),"unchanged GIF update interval does not queue an activity transition");
    auto passiveParent=SceneObject::create(301);passiveParent.basic.rectangle.emplace();
    passiveParent.object.x=400;passiveParent.object.y=400;
    setObjectSize(passiveParent,10,10);
    auto passiveChild=SceneObject::create(302);passiveChild.basic.rectangle.emplace();
    passiveChild.object.x=50;passiveChild.object.y=0;
    setObjectSize(passiveChild,10,10);
    std::vector<SceneObject> passive{passiveParent,passiveChild};
    for(auto& object:passive)object.object.leftClickAllowed=object.object.dragAllowed=object.object.rightClickAllowed=false;
    ObjectGraph passiveGraph;passiveGraph.add(301);passiveGraph.add(302);passiveGraph.connect(301,302);
    SceneCache passiveCache;
    const auto passivePoint=screen.toPixels({450,400});
    check(!InputSystem::hasPointerInput(passive),"all-off scene has no possible pointer owner");
    const auto coldRevision=passiveCache.layoutRevision();
    for(auto purpose:{PointerTarget::Any,PointerTarget::LeftClick,PointerTarget::RightClick,PointerTarget::Drag,PointerTarget::Hover})
        check(!hitScene(passive,passiveGraph,screen,passivePoint,purpose,&passiveCache) &&
            passiveCache.layoutRevision()==coldRevision,"all-off hit returns before preparing mouse geometry");
    passive[1].object.rightClickAllowed=true;passiveCache.invalidateObjects();
    const auto enabledChild=hitScene(passive,passiveGraph,screen,passivePoint,PointerTarget::RightClick,&passiveCache);
    check(InputSystem::hasPointerInput(passive) && enabledChild && passive[*enabledChild].id==302,
        "one allowed child remains reachable below a denied parent");
    passive[1].object.rightClickAllowed=false;passive[0].object.leftClickAllowed=true;passiveCache.invalidateObjects();
    const auto enabledAncestor=hitScene(passive,passiveGraph,screen,passivePoint,PointerTarget::LeftClick,&passiveCache);
    check(enabledAncestor && passive[*enabledAncestor].id==301,
        "global guard retains allowed ancestor input through denied child geometry");
    passive[0].object.leftClickAllowed=false;passiveCache.invalidateObjects();
    const auto warmRevision=passiveCache.layoutRevision();
    check(!hitScene(passive,passiveGraph,screen,passivePoint,PointerTarget::LeftClick,&passiveCache) &&
        passiveCache.layoutRevision()==warmRevision,"switching the final input off avoids further mouse geometry work");
    std::cout << (failures?"FAILED: ":"PASS: ") << checks << " runtime cache/presentation audit checks\n";
    return failures?1:0;
}
