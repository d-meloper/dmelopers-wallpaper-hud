#include "native/managers/clock_manager.hpp"

#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

int main() {
    using namespace hud;
    using namespace std::chrono_literals;

    auto gif=SceneObject::createImage(1);
    gif.object.x=100;gif.object.y=100;gif.object.updateMs=1000;
    setObjectSize(gif,40,40);
    auto image=std::make_shared<DecodedImage>();
    image->width=image->height=1;image->stride=4;image->pixels={255,255,255,255};
    image->frames={{0,0,0,100},{0,0,0,100}};
    image->frameEndsMs={100,200};image->durationMs=200;image->loopCount=0;
    gif.basic.image->image=image;
    gif.basic.image->animation.emplace();

    std::vector<SceneObject> objects{gif};
    ObjectGraph graph;graph.add(gif.id);
    const Screen screen{{0,0,640,480},96};
    SceneCache cache;
    ClockManager clock;clock.configure(50,true);
    const auto refresh=[&] {
        return clock.updatePlaybackSet(objects,graph,cache,screen,{},[](ObjectId) {});
    };
    refresh();
    if (cache.animatedVisible(objects,graph,screen).size()!=1 || clock.playbackSetRebuilds()!=1) {
        std::cerr<<"visible GIF playback set was not prepared\n";return 1;
    }

    // A presentation-only wake before this GIF's deadline must not rebuild its set.
    const auto initialUpdated=objects[0].basic.image->animation->updated;
    clock.advanceAnimations(objects,graph,cache,screen,false,false);
    refresh();
    if (clock.playbackSetRebuilds()!=1 || objects[0].basic.image->animation->updated!=initialUpdated) {
        std::cerr<<"unrelated wake rebuilt a GIF that was not due\n";return 2;
    }

    // Image installation may move updated forward after a deadline was armed.
    // Recalculate once at the old deadline instead of repeatedly rearming it.
    objects[0].object.updateMs=0;
    cache.invalidateObject(gif.id);clock.invalidateSet();refresh();
    const auto before=clock.playbackSetRebuilds();
    objects[0].basic.image->animation->updated=std::chrono::steady_clock::now()+1s;
    const auto position=objects[0].basic.image->animation->playback.positionMs;
    std::this_thread::sleep_for(50ms);
    clock.advanceAnimations(objects,graph,cache,screen,false,false);
    refresh();
    if (clock.playbackSetRebuilds()!=before+1 ||
        objects[0].basic.image->animation->playback.positionMs!=position) {
        std::cerr<<"stale armed deadline was not recalculated once\n";return 3;
    }
    clock.advanceAnimations(objects,graph,cache,screen,false,false);
    refresh();
    if (clock.playbackSetRebuilds()!=before+1) {
        std::cerr<<"recalculated future deadline rebuilt again before it was due\n";return 4;
    }

    // Independently phased sources may select the earlier first deadline,
    // but no second timer wake may occur inside that frame budget.
    std::vector<SceneObject> alignedObjects{gif};
    alignedObjects[0].object.updateMs=0;
    alignedObjects[0].basic.image->animation->updated=std::chrono::steady_clock::now();
    SceneCache alignedCache;
    ClockManager aligned;aligned.configure(50,true);
    aligned.updatePlaybackSet(alignedObjects,graph,alignedCache,screen,{},[](ObjectId) {});
    aligned.synchronizeDriver(false,true);
    const auto presentationDue=aligned.presentationDue();
    const auto gifDue=alignedObjects[0].basic.image->animation->updated+aligned.objectInterval(0);
    if (!presentationDue || aligned.scheduledDue()!=std::min(*presentationDue,gifDue)) {
        std::cerr<<"initial GIF/presentation deadline was not the earliest\n";return 5;
    }
    const auto sharedWake=*aligned.scheduledDue();
    // The first arm has generation 1; consume that arm as Probe::animationTick does.
    if (!aligned.ready(1)) {
        std::cerr<<"first timer generation was not armed\n";return 11;
    }
    aligned.timerFired(1,sharedWake);
    if (aligned.ready(1)) {
        std::cerr<<"consumed timer generation remained active\n";return 12;
    }
    const auto frame=aligned.objectInterval(0);
    if (aligned.presentationDue()!=sharedWake+frame) {
        std::cerr<<"presentation retained its former phase after a wake\n";return 8;
    }
    aligned.synchronizeDriver(false,true,sharedWake+frame/2);
    if (aligned.scheduledDue()!=sharedWake+frame) {
        std::cerr<<"near GIF or external deadline scheduled a second wake in one frame\n";return 6;
    }
    aligned.synchronizeDriver(false,false);
    if (!aligned.scheduledDue() || *aligned.scheduledDue()<sharedWake+frame) {
        std::cerr<<"GIF-only deadline bypassed the shared frame budget\n";return 9;
    }
    alignedObjects[0].object.updateMs=1000;
    alignedCache.invalidateObject(gif.id);aligned.invalidateSet();
    aligned.updatePlaybackSet(alignedObjects,graph,alignedCache,screen,{},[](ObjectId) {});
    aligned.synchronizeDriver(false,true);
    if (aligned.scheduledDue()!=std::max(*aligned.presentationDue(),sharedWake+frame)) {
        std::cerr<<"slow GIF pulled the presentation frame early\n";return 7;
    }
    aligned.synchronizeDriver(false,false);
    const auto slowGifDue=alignedObjects[0].basic.image->animation->updated+aligned.objectInterval(1000);
    if (aligned.scheduledDue()!=slowGifDue) {
        std::cerr<<"long GIF update interval changed without presentation\n";return 10;
    }

    // A newly started hover may spend part of its first interval preparing the
    // scene, while later wakes remain on the shared clock.
    ClockManager hovered;hovered.configure(60,false);
    const auto hoverStart=std::chrono::steady_clock::now()-100ms;
    const auto hoverFrame=hovered.objectInterval(0);
    hovered.synchronizeDriver(false,false,std::nullopt,hoverStart);
    if (hovered.presentationDue() || hovered.scheduledDue()) {
        std::cerr<<"an inactive hover seed armed a presentation timer\n";return 21;
    }
    hovered.synchronizeDriver(false,true,std::nullopt,hoverStart);
    if (hovered.presentationDue()!=hoverStart+hoverFrame || hovered.scheduledDue()!=hoverStart+hoverFrame || !hovered.ready(1)) {
        std::cerr<<"first hover deadline did not use its animation start\n";return 22;
    }
    hovered.synchronizeDriver(false,true,std::nullopt,hoverStart-1s);
    if (hovered.presentationDue()!=hoverStart+hoverFrame || !hovered.ready(1)) {
        std::cerr<<"a fresh hover seed rearmed an active deadline\n";return 23;
    }
    const auto hoverWake=std::chrono::steady_clock::now();
    hovered.timerFired(1,hoverWake);
    hovered.synchronizeDriver(false,false);
    hovered.synchronizeDriver(false,true,hoverWake+1ms,hoverStart);
    if (hovered.scheduledDue()!=hoverWake+hoverFrame) {
        std::cerr<<"hover seed and external deadline bypassed the shared frame cap\n";return 24;
    }
    hovered.synchronizeDriver(true,true,std::nullopt,hoverStart);
    if (hovered.presentationDue() || hovered.scheduledDue()) {
        std::cerr<<"closing left a seeded hover timer active\n";return 25;
    }

    // A fully transparent presentation has no GIF timer, while its active
    // playback clock settles elapsed time once when the image reappears.
    auto hiddenGif=SceneObject::createImage(2);
    hiddenGif.object.x=100;hiddenGif.object.y=100;hiddenGif.object.updateMs=0;
    setObjectSize(hiddenGif,40,40);
    auto finiteImage=std::make_shared<DecodedImage>(*image);
    finiteImage->loopCount=1;
    hiddenGif.basic.image->image=finiteImage;
    hiddenGif.basic.image->animation.emplace();
    std::vector<SceneObject> hiddenObjects{hiddenGif};
    ObjectGraph hiddenGraph;hiddenGraph.add(hiddenGif.id);
    SceneCache hiddenCache;
    ClockManager hiddenClock;hiddenClock.configure(60,true);
    bool shown=false;
    const auto updateHidden=[&] {
        return hiddenClock.updatePlaybackSet(hiddenObjects,hiddenGraph,hiddenCache,screen,{},
            [](ObjectId) {},[&](std::size_t) { return shown; });
    };
    updateHidden();
    hiddenObjects[0].basic.image->animation->updated=std::chrono::steady_clock::now()-1s;
    updateHidden();hiddenClock.synchronizeDriver(false,false);
    if (!hiddenObjects[0].basic.image->animation->clockActive ||
        hiddenObjects[0].basic.image->animation->playback.finished || hiddenClock.scheduledDue()) {
        std::cerr<<"hidden finite GIF advanced or kept a timer\n";return 13;
    }
    shown=true;
    if (!updateHidden() || !hiddenObjects[0].basic.image->animation->playback.finished) {
        std::cerr<<"reappearing finite GIF did not settle its elapsed playback\n";return 14;
    }
    hiddenClock.synchronizeDriver(false,false);
    if (hiddenClock.scheduledDue()) {
        std::cerr<<"completed GIF retained a timer after reappearing\n";return 15;
    }
    // An image scaled to zero keeps its logical object and playback clock,
    // but the renderer has no image to update until its scale is restored.
    std::vector<SceneObject> scaledObjects{hiddenGif};
    SceneCache scaledCache;
    ClockManager scaledClock;scaledClock.configure(60,true);
    const auto updateScaled=[&] {
        return scaledClock.updatePlaybackSet(scaledObjects,hiddenGraph,scaledCache,screen,{},[](ObjectId) {});
    };
    updateScaled();scaledClock.synchronizeDriver(false,false);
    if (scaledCache.animatedVisible(scaledObjects,hiddenGraph,screen).size()!=1 || !scaledClock.scheduledDue()) {
        std::cerr<<"shown finite GIF did not arm its timer\n";return 16;
    }
    auto& scaledImage=*scaledObjects[0].basic.image;
    scaledImage.scale=0;
    scaledCache.invalidateGeometry(hiddenGif.id);
    updateScaled();scaledClock.synchronizeDriver(false,false);
    scaledImage.animation->updated=std::chrono::steady_clock::now()-1s;
    scaledClock.advanceAnimations(scaledObjects,hiddenGraph,scaledCache,screen,false,false);
    if (!scaledCache.animatedVisible(scaledObjects,hiddenGraph,screen).empty() ||
        scaledCache.animatedActive(scaledObjects,hiddenGraph,screen).size()!=1 ||
        !scaledImage.animation->clockActive || scaledImage.animation->playback.finished || scaledClock.scheduledDue()) {
        std::cerr<<"scale-zero GIF advanced or kept a timer\n";return 17;
    }
    scaledImage.scale=1;scaledImage.offsetX=1000;
    scaledCache.invalidateGeometry(hiddenGif.id);
    updateScaled();scaledClock.synchronizeDriver(false,false);
    if (!scaledCache.geometries(scaledObjects,hiddenGraph,screen).front() ||
        !scaledCache.animatedVisible(scaledObjects,hiddenGraph,screen).empty() ||
        scaledImage.animation->playback.finished || scaledClock.scheduledDue()) {
        std::cerr<<"offscreen GIF used the on-screen logical bounds to keep a timer\n";return 18;
    }
    scaledImage.offsetX=0;
    scaledCache.invalidateGeometry(hiddenGif.id);
    if (!updateScaled() || !scaledImage.animation->playback.finished) {
        std::cerr<<"restored GIF did not settle elapsed playback\n";return 19;
    }
    scaledClock.synchronizeDriver(false,false);
    if (scaledClock.scheduledDue()) {
        std::cerr<<"restored completed GIF retained a timer\n";return 20;
    }
    return 0;
}
