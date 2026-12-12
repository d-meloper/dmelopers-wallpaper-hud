#include "core/responsive_layout.hpp"
#include "native/domains/scene/drag_snap_scene.hpp"
#include "core/fullscreen_playback.hpp"
#include "native/domains/scene/scene_cache.hpp"
#include "native/monitor_environment.hpp"
#include <iostream>
#include <string_view>

namespace {
int failures{};
void check(bool condition,std::string_view message) {
    if (!condition) { ++failures; std::cerr<<"FAIL: "<<message<<'\n'; }
}
bool isNear(double a,double b) { return std::abs(a-b)<1e-7; }
hud::Screen desktop() {
    hud::Screen screen{{0,0,1920,1080},96};
    screen.monitors={
        {L"primary",{0,0,1920,1080},{0,0,1920,1040},96,1,true},
        {L"left",{-2560,-300,0,1140},{-2520,-300,0,1140},144,1,false}
    };
    return *hud::ResponsiveLayout{1920,1080}.resolve(screen);
}
void fullscreenCoverage() {
    using namespace hud;
    const auto screen=desktop();
    const auto& primary=screen.monitors.front();
    const auto& left=screen.monitors.back();
    check(playbackMonitorCoverage(screen,left.workArea,{},true)==PlaybackMonitors{L"left"},
        "a maximized window uses the monitor even when its taskbar takes space");
    check(playbackMonitorCoverage(screen,left.workArea,left.workArea,false).empty(),
        "a taskbar-sized normal window does not qualify");
    check(playbackMonitorCoverage(screen,left.pixels,left.pixels,false)==PlaybackMonitors{L"left"},
        "fullscreen uses physical coordinates on a negative-origin mixed DPI monitor");
    const PixelRect spanning{left.pixels.left,left.pixels.top,primary.pixels.right,left.pixels.bottom};
    check(playbackMonitorCoverage(screen,spanning,spanning,false)==PlaybackMonitors{L"left",L"primary"},
        "a fullscreen client spanning both monitors qualifies both");
    const PixelRect seam{-12,100,12,200};
    check(playbackIntersection(seam,left.pixels)==PixelRect{-12,100,0,200} &&
        playbackIntersection(seam,primary.pixels)==PixelRect{0,100,12,200},
        "per-monitor clips retain just their half of a crossing visual");
}
void auditResponsiveDpi() {
    using namespace hud;
    const ResponsiveLayout reference{1920,1080};
    for (const auto primaryDpi:{96.0,144.0,192.0}) {
        for (const auto secondaryDpi:{96.0,120.0,144.0,168.0,192.0,216.0,240.0,288.0}) {
            for (const auto size:std::array<Point,4>{{{1080,1920},{1920,1080},{1920,1200},{3840,2160}}}) {
                auto environment=desktop(); environment.dpi=primaryDpi; environment.monitors[0].dpi=primaryDpi;
                environment.monitors[1].dpi=secondaryDpi;
                const PixelRect pixels{-5000,-333,-5000+int(size.x),-333+int(size.y)};
                environment.monitors[1].pixels=pixels;
                environment.monitors[1].workArea={pixels.left+40,pixels.top,pixels.right,pixels.bottom};
                const auto resolved=reference.resolve(environment);
                check(resolved.has_value(),"mixed-DPI resolution fixture resolves");
                if (!resolved) continue;
                const auto primary=resolved->forMonitor(L"primary"),secondary=resolved->forMonitor(L"left");
                Object pose; pose.monitorId=L"left"; pose.scale=1.375;
                pose.x=secondary.width()/2; pose.y=secondary.height()/2;
                const auto shape=geometry(pose,80.25,36.125,*resolved);
                check(shape && isNear((shape->right-shape->left)*resolved->renderFactor()/secondary.factor(),
                    80.25*pose.scale*primary.layoutScale),
                    "portrait and landscape monitors preserve the same Windows-DIP image size at 100 through 300 percent DPI");
                const Point grabbed{pose.x+10.125,pose.y-8.375};
                const auto returned=secondary.toLogical(secondary.toPixels(grabbed));
                check(isNear(returned.x,grabbed.x) && isNear(returned.y,grabbed.y),
                    "fractional input coordinates round trip under shared resolution scaling and per-monitor DPI");
                SubtreeBounds bounds; bounds.outlined=BoundsRect{-40.125,-18.0625,40.125,18.0625};
                pose.x=pose.y=0;
                const auto initial=boundsInPixels(bounds,pose,*resolved,2);
                check(initial.has_value(),"outlined mixed-DPI bounds are available");
                if (!initial) continue;
                const auto offset=clampBoundsOffset(*initial,environment.monitors[1].workArea);
                pose.x+=offset.x/secondary.layoutFactor(); pose.y-=offset.y/secondary.layoutFactor();
                const auto clamped=boundsInPixels(bounds,pose,*resolved,2);
                check(clamped && isNear(clamped->left,environment.monitors[1].workArea.left) &&
                    isNear(clamped->bottom,environment.monitors[1].workArea.bottom) &&
                    isNear(clamped->width(),80.25*pose.scale*secondary.layoutFactor()+2*std::ceil(2*secondary.factor())),
                    "work-area clamp and outline use the same physical transform without resizing the object");
                Object source; source.x=400; source.y=300; source.scale=pose.scale; source.monitorId=L"primary";
                const auto press=primary.toPixels({source.x+10.125,source.y-8.375});
                const Point cursor{(pixels.left+pixels.right)/2.0,(pixels.top+pixels.bottom)/2.0};
                DragGesture drag; drag.begin(source,press,*resolved,4,4);
                const auto moved=drag.move(cursor);
                const auto position=secondary.toPixels({moved.x+10.125,moved.y-8.375});
                const auto canceled=drag.cancel();
                check(moved.monitorId==L"left" && isNear(position.x,cursor.x) && isNear(position.y,cursor.y) &&
                    moved.scale==source.scale && canceled.monitorId==source.monitorId &&
                    canceled.x==source.x && canceled.y==source.y && canceled.scale==source.scale,
                    "DPI transfers retain the grabbed point and original scale, and cancel restores the source placement");
            }
        }
    }
    auto rotated=desktop(); rotated.pixels={0,0,1080,1920}; rotated.monitors[0].pixels=rotated.pixels;
    const auto portrait=reference.resolve(rotated);
    const auto portraitReference=ResponsiveLayout{1080,1920}.resolve(desktop());
    check(portrait && portraitReference && isNear(portrait->layoutScale,1) && isNear(portraitReference->layoutScale,1) &&
        isNear(portrait->monitors[1].layoutScale,1),"rotating either the primary viewport or authoring reference does not shrink the scene");
    auto resized=desktop(); resized.pixels={0,0,3840,2160}; resized.monitors[0].pixels=resized.pixels;
    const auto enlarged=reference.resolve(resized);
    check(enlarged && isNear(enlarged->layoutScale,2) && isNear(enlarged->forMonitor(L"left").layoutFactor(),3),
        "primary resolution changes update the shared scene scale while secondary DPI remains independent");
}
void auditDragSnapAxes() {
    using namespace hud;
    const Screen viewport{{0,0,200,200},96};
    const BoundsRect moving{86,76,106,96};
    DragSnapCandidates index;
    const std::array separate{
        DragSnapCandidate{10,{100,150,112,170}},
        DragSnapCandidate{20,{150,72,170,84}}
    };
    index.replace(separate);
    auto snap=evaluateDragSnap(moving,viewport,DragSnapMode::Align,&index);
    check(snap.x && snap.y && snap.offset.x==10 && snap.offset.y==-8 &&
        snap.x->coordinate==106 && snap.y->coordinate==78,
        "stationary lines on different objects independently outrank the nearer monitor line on both axes");
    const auto centreOnly=evaluateDragSnap(moving,viewport,DragSnapMode::Align,&index,[](ObjectId,ObjectId){return false;});
    check(centreOnly.x && centreOnly.y && centreOnly.x->coordinate==100 && centreOnly.y->coordinate==100 &&
        !centreOnly.x->spansMovingBounds && !centreOnly.y->spansMovingBounds,
        "ineligible nearby objects leave the existing monitor centre fallback on both axes");
    const auto landed=constrainDragSnap(snap,{106,78},0.00001,BoundsRect{96,68,116,88});
    check(landed.x && landed.y && landed.x->first==68 && landed.x->last==170 &&
        landed.y->first==96 && landed.y->last==170,
        "object guides span the stationary body and the moving bounds after both axis corrections");
    retainDragSnapGuides(snap,{105,78});
    check(!snap.x && snap.y,"an adjusted final position rejects only the displaced guide axis");
    check(!constrainDragSnap(landed,{106.51,78},.5).x && constrainDragSnap(landed,{106.49,78},.5).x,
        "rounded placement must land inside the one-DIP guide stripe");

    const auto nearest=[&] { return index.nearest(true,96,76,96,12,160).value_or(DragSnapGuideLine{}); };
    const std::array priority{
        DragSnapCandidate{1,{92,117,96,127}},
        DragSnapCandidate{2,{96,107,100,125}},
        DragSnapCandidate{3,{95,170,99,180}}
    };
    index.replace(priority);
    check(nearest().coordinate==97,"candidate ranking first minimizes the normal correction");
    index.replace(std::span(priority).first(2));
    check(nearest().coordinate==98,"equal normal corrections prefer a smaller gap along the alignment line");
    const std::array ties{
        DragSnapCandidate{21,{97,106,101,130}},
        DragSnapCandidate{20,{91,106,95,140}}
    };
    index.replace(ties);
    check(nearest().coordinate==93,"equal geometry scores prefer the stable physical object ID on either side");
    const std::array surfaces{
        DragSnapCandidate{20,{91,106,95,120},5},
        DragSnapCandidate{20,{91,106,95,140},1}
    };
    index.replace(surfaces);
    check(nearest().last==140,"a physical Slot and an alias on that surface tie-break by stable source ID");

    const Screen mixed{{-400,-300,400,300},144,2};
    const std::array threshold{
        DragSnapCandidate{1,{-157,50,-147,70}},
        DragSnapCandidate{2,{-172,50.01,-168,68}},
        DragSnapCandidate{3,{-156.99,40,-146.99,60}}
    };
    index.replace(threshold);
    const auto boundary=evaluateDragSnap({-176,-210,-164,-190},mixed,DragSnapMode::Align,&index);
    check(boundary.x && boundary.x->coordinate==-152 && boundary.offset.x==18 &&
        !boundary.y && boundary.offset.y==2,
        "a signed 144-DPI viewport admits 12-DIP correction and 160-DIP gap at the boundaries");
    index.replace(std::span(threshold).subspan(1));
    check(!evaluateDragSnap({-176,-210,-164,-190},mixed,DragSnapMode::Align,&index).x,
        "a candidate just beyond either physical threshold does not produce a guide");
    unsigned eligibilityChecks{};
    index.nearest(true,-170,-210,-190,18,240,[&](ObjectId,ObjectId){++eligibilityChecks;return true;});
    check(eligibilityChecks==0,"presentation lookup runs only for candidates inside both physical search thresholds");
    const auto centre=evaluateDragSnap({-48,5,-48,5},mixed,dragSnapMode(true,true));
    check(centre.x && centre.y && centre.x->coordinate==0 && centre.x->first==-300 &&
        centre.y->first==-400 && centre.y->last==400,
        "Shift falls back to the full monitor centre line within 32 OS DIPs");
    const auto grid=evaluateDragSnap({5,5,5,5},mixed,dragSnapMode(false,true),&index);
    const auto disabled=evaluateDragSnap({5,5,5,5},mixed,dragSnapMode(false,false),&index);
    check(!grid.x && !grid.y && grid.offset.x==1 && grid.offset.y==1 &&
        disabled.offset.x==0 && disabled.offset.y==0,
        "Always Snap without Shift uses the 4-OS-DIP grid without responsive scale, neighbour or centre guides");

    const Screen desktopClip{{-400,-300,400,300},96};
    const auto rotated=rotatedPixelGeometry(46,-48,206,-46,desktopClip,45,{126,-47});
    check(rotated && !drag_snap_detail::visiblePaintBounds(*rotated,desktopClip,PixelRect{0,0,100,100}),
        "a rotated AABB alone cannot qualify an object in a monitor corner");
}

void auditDragSnapCandidates() {
    using namespace hud;
    const auto rectangle=[](ObjectId id,double x,double y,std::wstring monitor=L"primary") {
        auto object=SceneObject::create(id);
        object.object.x=x;object.object.y=y;object.object.monitorId=std::move(monitor);
        object.basic.rectangle=RectangleComponent{20,20};
        return object;
    };
    auto moving=rectangle(1,100,500),movingChild=rectangle(2,10,10);
    auto locked=rectangle(3,330,500),otherMonitor=rectangle(4,400,500,L"left"),crossing=rectangle(5,-3,500);
    locked.object.dragEnabled=false;locked.object.blockEditInput=true;
    auto fill=rectangle(6,220,500),clear=rectangle(7,250,500),inactive=rectangle(8,280,500);
    fill.basic.rectangle->fillViewport=true;clear.basic.rectangle->opacity=0;inactive.object.active=false;
    auto system=rectangle(9,420,500),systemChild=rectangle(10,30,30);
    system.custom.indicatorBar.emplace();
    auto detailRoot=SceneObject::create(11),backdrop=rectangle(12,100,100),activeDetail=SceneObject::create(13);
    backdrop.basic.rectangle->fillViewport=true;
    auto detailContent=rectangle(14,131,165),otherDetail=SceneObject::create(15),otherContent=rectangle(16,141,165);
    auto presentationHidden=rectangle(17,680,500);
    auto alias=SceneObject::createSlot(19);
    alias.object=rectangle(19,700,500).object;
    auto source=SceneObject::createSlot(20);
    source.object=rectangle(20,400,500,L"left").object;
    auto item=SceneObject::createItem(21);
    item.object=rectangle(21,0,0).object;
    item.basic.rectangle=RectangleComponent{40,20};
    std::vector objects{moving,movingChild,locked,otherMonitor,crossing,fill,clear,inactive,system,systemChild,detailRoot,
        backdrop,activeDetail,detailContent,otherDetail,otherContent,presentationHidden,alias,source,item};
    ObjectGraph graph;
    for (const auto& object:objects) graph.add(object.id);
    for (const auto& link:std::array<ObjectLink,8>{{{1,2},{9,10},{11,12},{11,13},{13,14},{11,15},{15,16},{20,21}}})
        graph.connect(link.parent,link.child);
    SceneLayoutSystem layout;
    layout.setDetailSceneDisplay({11,12,0});
    const auto& hierarchy=layout.hierarchy(objects,graph);
    const std::array<ObjectId,1> roots{1};
    layout.watchDragSnapDisplay(dragSnapMovingHierarchy(objects,hierarchy,roots));
    check(layout.dragSnapMovingObjects()==std::set<ObjectId>{1,2},"moving roots exclude the complete selected hierarchy");
    SlotPresentationView slots;
    slots.linkedSlots={{19,20}};
    slots.itemScales={{19,.5}};
    const auto screen=desktop(),primary=screen.forMonitor(L"primary"),left=screen.forMonitor(L"left");
    DragSnapCandidateCache cache;
    std::vector<DragSnapCandidate> actual;
    unsigned builds{};
    bool targetPresent{true},targetHeld{},slotPresent{true},aliasSourcePresent{true};
    float targetOpacity{};
    const auto eligible=[&](ObjectId surface,ObjectId sourceId) {
        return dragSnapCandidatePresented(hierarchy,surface,sourceId,[&](std::size_t index,bool aliasSource) {
            switch (objects[index].id) {
                case 17: return targetPresent && !targetHeld && targetOpacity>0;
                case 19: return slotPresent;
                case 21: return aliasSource && aliasSourcePresent;
                default: return true;
            }
        });
    };
    const auto evaluate=[&](const Screen& viewport,std::optional<ObjectId> detail={}) -> const DragSnapCandidates& {
        const auto world=layout.displayedWorld(objects,graph,screen);
        if (!world) {
            check(false,"snap fixture resolves its display world");
            static const DragSnapCandidates empty;
            return empty;
        }
        const DragSnapCandidateKey key{layout.dragSnapDisplayRevision(),layout.slotPresentationRevision(),detail,viewport};
        return cache.get(key,[&] {
            ++builds;
            actual=sceneDragSnapCandidates(objects,graph,layout,*world,slots,screen,viewport,detail,
                layout.dragSnapMovingObjects());
            return actual;
        });
    };
    const auto ids=[&] {
        std::set<ObjectId> result;
        for (const auto& candidate:actual) result.insert(candidate.id);
        return result;
    };
    const auto nearest=[&](double x) { return evaluate(primary).nearest(true,x,560,600,12,160,eligible); };
    const auto initial=nearest(331);
    check(ids()==std::set<ObjectId>{3,5,17,19} && initial && initial->coordinate==330,
        "root geometry includes locked and physically crossing objects and omits other scenes, inactive bodies and system outputs");
    check(!nearest(679),"a placed but transparent object is ineligible in the first drag query");
    targetOpacity=1;
    const auto entered=nearest(679);
    check(entered && entered->coordinate==680,"a newly visible stationary object joins the current gesture");
    targetHeld=true;
    check(!nearest(679),"an exit-held target stops snapping even if its final paint still has opacity");
    targetHeld=false;
    targetOpacity=0;
    check(!nearest(679),"a fade to zero hides the line without a geometry change");
    targetOpacity=1;
    targetPresent=false;
    check(!nearest(679),"a retired presentation stops snapping");
    const auto projected=std::ranges::find(actual,ObjectId{19},&DragSnapCandidate::id);
    check(projected!=actual.end() && projected->logicalId==21 && isNear(dragSnapCentre(projected->bounds).x,700) &&
        isNear(projected->bounds.width(),20),
        "a linked Item uses its local visibility and scaled geometry projected on the real Slot monitor");
    check(nearest(699).has_value(),"a linked Item can snap through a visible Slot with a locally visible source");
    slotPresent=false;
    check(!nearest(699),"a hidden receiving Slot suppresses the linked Item's line");
    slotPresent=true;
    aliasSourcePresent=false;
    check(!nearest(699),"a hidden alias source suppresses its line even when its receiving Slot is visible");
    aliasSourcePresent=true;
    check(nearest(699).has_value() && builds==1,"presentation-only changes retain the original two axis indexes");
    bool stable=true;
    for (unsigned sample=0;sample<256;++sample) {
        objects[0].object.x=100+sample*2;
        layout.invalidateObject(1);
        const auto result=nearest(331);
        stable=stable && result && result->coordinate==330;
    }
    check(stable && builds==1,"256 moving root/descendant updates reuse one candidate collection and both axis indexes");
    objects[2].object.x=340;
    layout.invalidateObject(3);
    const auto changed=nearest(331);
    check(builds==2 && changed && changed->coordinate==340,
        "changing a stationary pose invalidates the candidate scope once and updates its line");
    evaluate(left);
    std::set<ObjectId> visibleLeft;
    for (const auto& candidate:actual)
        if (eligible(candidate.id,candidate.logicalId)) visibleLeft.insert(candidate.id);
    check(builds==3 && ids().contains(21) && visibleLeft==std::set<ObjectId>{4,5},
        "monitor transfer rebinds the candidates to the physical viewport while keeping genuine overlap");
    layout.setDetailSceneDisplay({11,12,13});
    evaluate(primary,13);
    check(builds==4 && ids()==std::set<ObjectId>{14},
        "an active child scene admits only its own painted subtree");
    layout.stopWatchingDragSnapDisplay();
    const auto stopped=layout.dragSnapDisplayRevision();
    layout.invalidateObject(3);
    layout.displayedWorld(objects,graph,screen);
    check(layout.dragSnapDisplayRevision()==stopped,"the layout stops tracking snap changes when the gesture ends");
}
}

int main() {
    fullscreenCoverage();
    using namespace hud;
    auditResponsiveDpi();
    auditDragSnapAxes();
    auditDragSnapCandidates();
    const auto screen=desktop();
    check(screen.desktopBounds()==PixelRect{-2560,-300,1920,1140},"virtual desktop preserves signed origins and vertical offsets");
    const auto left=screen.forMonitor(L"left");
    check(isNear(left.layoutScale,screen.layoutScale) && isNear(left.layoutFactor(),1.5) &&
        isNear(left.factor(),1.5) && isNear(left.renderFactor(),1),
        "monitors share scene resolution scaling while actual DPI and renderer units remain separate");
    const auto original=Point{510.25,880.75};
    const auto roundtrip=screen.toLogical(screen.toPixels(original,L"left"),L"left");
    check(isNear(roundtrip.x,original.x) && isNear(roundtrip.y,original.y),"mixed DPI signed monitor coordinates round trip");

    // Image shadows paint independently of the base image and its selection geometry.
    auto shadowedImage=SceneObject::createImage(2796);
    shadowedImage.object.x=1870; shadowedImage.object.y=90;
    shadowedImage.object.width=shadowedImage.object.height=100;
    shadowedImage.object.monitorId=L"primary";
    shadowedImage.basic.image->width=shadowedImage.basic.image->height=100;
    static_cast<ShadowOptions&>(shadowedImage.basic.image->shadow)={true,0,0.5,16,45,12,8};
    auto plainImage=shadowedImage; plainImage.id=2799; plainImage.basic.image->shadow.enabled=false;
    std::vector<SceneObject> shadowedObjects{shadowedImage},plainObjects{plainImage};
    ObjectGraph shadowedGraph,plainGraph;
    shadowedGraph.add(2796); plainGraph.add(2799);
    SceneCache shadowedCache,plainCache;
    const auto shadowedWorld=shadowedCache.displayedWorld(shadowedObjects,shadowedGraph,screen);
    const auto plainWorld=plainCache.displayedWorld(plainObjects,plainGraph,screen);
    const auto shadowedGeometry=objectGeometry(shadowedObjects[0],shadowedWorld->at(2796),screen);
    const auto plainGeometry=objectGeometry(plainObjects[0],plainWorld->at(2799),screen);
    const auto workArea=screen.workArea(L"primary");
    check(plainGeometry && plainGeometry->window.right==workArea.right && plainGeometry->window.bottom==workArea.bottom,
        "shadow-disabled image reaches the right and bottom work-area edges");
    check(shadowedGeometry && shadowedGeometry->window.right==workArea.right && shadowedGeometry->window.bottom==workArea.bottom,
        "shadow-enabled image reaches the right and bottom work-area edges");
    check(shadowedGeometry && plainGeometry && shadowedGeometry->window==plainGeometry->window,
        "image shadow does not change displayed base-image or selection geometry");

    auto shadowedText=SceneObject::create(2800);
    shadowedText.object=shadowedImage.object;
    shadowedText.basic.text.emplace(); shadowedText.basic.text->sizeMode=TextSizeMode::Fixed;
    shadowedText.basic.text->width=shadowedText.basic.text->height=100;
    shadowedText.basic.text->shadow={true,0,0.5,16,45,12,8};
    shadowedText.textWidth=shadowedText.textHeight=100;
    auto preparedShadowedText=std::make_shared<PreparedText>();
    preparedShadowedText->value=*shadowedText.basic.text;
    preparedShadowedText->width=preparedShadowedText->height=100;
    shadowedText.preparedText=preparedShadowedText;
    auto plainText=shadowedText; plainText.id=2801; plainText.basic.text->shadow.enabled=false;
    auto preparedPlainText=std::make_shared<PreparedText>(*preparedShadowedText);
    preparedPlainText->value=*plainText.basic.text; plainText.preparedText=preparedPlainText;
    std::vector<SceneObject> shadowedTexts{shadowedText},plainTexts{plainText};
    ObjectGraph shadowedTextGraph,plainTextGraph;
    shadowedTextGraph.add(2800); plainTextGraph.add(2801);
    SceneCache shadowedTextCache,plainTextCache;
    const auto shadowedTextWorld=shadowedTextCache.displayedWorld(shadowedTexts,shadowedTextGraph,screen);
    const auto plainTextWorld=plainTextCache.displayedWorld(plainTexts,plainTextGraph,screen);
    const auto shadowedTextSelection=objectGeometry(shadowedTexts[0],shadowedTextWorld->at(2800),screen);
    const auto plainTextSelection=objectGeometry(plainTexts[0],plainTextWorld->at(2801),screen);
    const auto shadowedTextHost=textVisualGeometry(shadowedTexts[0],shadowedTextWorld->at(2800),screen);
    const auto plainTextHost=textVisualGeometry(plainTexts[0],plainTextWorld->at(2801),screen);
    check(plainTextSelection && plainTextSelection->window.right>=workArea.right-1 &&
        plainTextSelection->window.bottom>=workArea.bottom-1,
        "shadow-disabled fixed text reaches the right and bottom edges within its one-pixel paint margin");
    check(shadowedTextSelection && plainTextSelection &&
        shadowedTextSelection->window==plainTextSelection->window,
        "text shadow does not change displayed base-text or selection geometry");
    check(shadowedTextHost && plainTextHost && shadowedTextHost->window.width()>plainTextHost->window.width(),
        "text shadow keeps an expanded paint host independently of base-text placement");

    Object image; image.x=960; image.y=540; image.monitorId=L"left";
    const auto shape=geometry(image,100,50,screen);
    check(shape && isNear((shape->right-shape->left)*screen.renderFactor(),150),
        "secondary image geometry is normalized to the renderer DPI rather than the secondary DPI");
    Object crossing; crossing.x=50; crossing.y=500; crossing.monitorId=L"primary";
    DragGesture gesture;
    gesture.begin(crossing,{55,580},screen,4,4);
    auto moved=gesture.move({2,580});
    check(moved.monitorId==L"primary","object overflow does not switch monitors while the cursor remains on its original screen");
    moved=gesture.move({-1,580});
    check(moved.monitorId==L"left","root transfers when the physical cursor enters the other monitor");
    const auto grabbed=screen.toLogical({-1,580},L"left");
    check(isNear(moved.x,grabbed.x-5),"the grabbed local point follows the cursor after a responsive scale change");
    gesture.cancel();
    gesture.begin(crossing,{55,580},screen,4,4,false);
    check(gesture.move({-500,580}).monitorId==L"primary","ordinary child gestures cannot transfer their root monitor");
    auto gap=screen; gap.monitors[1].pixels.right=-100;
    gesture.begin(crossing,{55,580},gap,4,4);
    check(!gap.monitorAt({-50,580}) && gesture.move({-50,580}).monitorId==L"primary",
        "a gap between monitor rectangles does not select the nearest monitor early");

    auto root=SceneObject::create(1);
    // This case asserts the parent's own input box. New objects require an
    // explicit input permission before that box contributes to the aggregate.
    root.object.rightClickAllowed=true;
    root.object.x=20; root.object.y=100; root.object.monitorId=L"primary";
    auto child=SceneObject::createImage(2);
    child.object.monitorId=L"left";
    setObjectSize(child,100,50);
    child.basic.outline=OutlineComponent{true,{},OutlineStyle{0xffffff,2}};
    auto transparent=std::make_shared<DecodedImage>();
    transparent->width=100; transparent->height=50; transparent->stride=400;
    transparent->pixels.resize(20000); child.basic.image->image=transparent;
    std::vector<SceneObject> objects{root,child};
    ObjectGraph graph; graph.add(1); graph.add(2); graph.connect(1,2);
    SceneCache cache;
    const auto raw=cache.activeWorld(objects,graph);
    const auto displayed=cache.displayedWorld(objects,graph,screen,2);
    const auto positionBounds=cache.physicalBounds(objects,graph,1,screen);
    check(raw && displayed && positionBounds && positionBounds->left<screen.pixels.left &&
        isNear(raw->at(1).x,20) && isNear(displayed->at(1).x,20) && isNear(displayed->at(2).x,20),
        "outline-inclusive transparent image bounds can extend offscreen without adjusting the hierarchy");
    check(displayed->at(2).monitorId==L"primary" && cache.rootOf(objects,graph,2)==1,
        "the root monitor owns the output transform of its descendants");
    const auto updates=cache.aggregateUpdates();
    cache.displayedWorld(objects,graph,screen,2); cache.geometries(objects,graph,screen);
    check(cache.aggregateUpdates()==updates,"repeated render/input reads do not reaggregate subtree bounds");
    objects[0].object.x=80; cache.invalidateObject(1);
    cache.displayedWorld(objects,graph,screen,2);
    check(cache.aggregateUpdates()==updates,"root translation does not rebuild local subtree bounds");
    objects[0].object.scale=1.25; objects[0].object.monitorId=L"left"; cache.invalidateObject(1);
    const auto transferred=cache.displayedWorld(objects,graph,screen,2);
    check(transferred->at(2).monitorId==L"left" && cache.aggregateUpdates()==updates,
        "root scale and monitor changes reuse the same local subtree aggregate");
    objects[1].object.x=150; cache.invalidateObject(2);
    cache.displayedWorld(objects,graph,screen,2);
    check(cache.aggregateUpdates()>updates,"a child pose edit updates its ancestor aggregate");
    const auto childUpdates=cache.aggregateUpdates();
    objects[1].basic.image->animation.emplace(); objects[1].basic.image->animation->playback.positionMs=125;
    cache.displayedWorld(objects,graph,screen,2);
    check(cache.aggregateUpdates()==childUpdates,"GIF phase changes do not invalidate full-rectangle bounds");
    const auto oldRaw=cache.activeWorld(objects,graph);
    auto unplugged=screen; unplugged.monitors.erase(unplugged.monitors.begin()+1);
    cache.displayedWorld(objects,graph,unplugged,2);
    check(objects[0].object.monitorId==L"left" && isNear(objects[0].object.x,80),
        "temporary primary fallback preserves the requested monitor and canonical placement");
    const auto reconnected=cache.displayedWorld(objects,graph,screen,2);
    check(reconnected->at(1).monitorId==L"left" && oldRaw->at(1).monitorId==L"left" && cache.aggregateUpdates()==childUpdates,
        "reconnection restores the original monitor without changing logical aggregate data");

    auto portraitEnvironment=screen;
    portraitEnvironment.monitors.push_back({L"portrait",{1920,-1480,3000,1080},{1920,-1480,3000,1040},144,1,false});
    const auto connectedPortrait=*ResponsiveLayout{1920,1080}.resolve(portraitEnvironment);
    auto unbounded=SceneObject::createImage(701);
    unbounded.object.x=500; unbounded.object.y=2000;  unbounded.object.monitorId=L"portrait";
    unbounded.basic.image->width=unbounded.basic.image->height=64;
    std::vector<SceneObject> fallbackObjects{unbounded}; ObjectGraph fallbackGraph; fallbackGraph.add(701);
    SceneCache fallbackCache;
    const auto preferred=fallbackCache.displayedWorld(fallbackObjects,fallbackGraph,connectedPortrait);
    check(isNear(preferred->at(701).x,500) && isNear(preferred->at(701).y,2000),
        "an available portrait monitor retains its preferred placement");
    const auto temporary=fallbackCache.displayedWorld(fallbackObjects,fallbackGraph,screen);
    const auto temporaryBounds=fallbackCache.physicalBounds(fallbackObjects,fallbackGraph,701,screen);
    const auto fallbackRaw=fallbackCache.activeWorld(fallbackObjects,fallbackGraph);
    check(temporaryBounds && temporaryBounds->bottom<screen.pixels.top &&
        isNear(temporary->at(701).x,500) && isNear(temporary->at(701).y,2000) &&
        fallbackRaw->at(701).monitorId==L"portrait" && isNear(fallbackObjects[0].object.y,2000),
        "a missing preferred monitor uses the primary output transform without fitting or rewriting the saved pose");
    const auto returned=fallbackCache.displayedWorld(fallbackObjects,fallbackGraph,connectedPortrait);
    check(isNear(returned->at(701).x,500) && isNear(returned->at(701).y,2000) && returned->at(701).monitorId==L"portrait",
        "reconnecting the portrait monitor restores the preferred output");
    fallbackObjects[0].object.y=6000; fallbackCache.invalidateObject(701);
    check(isNear(fallbackCache.displayedWorld(fallbackObjects,fallbackGraph,connectedPortrait)->at(701).y,6000),
        "offscreen placement remains unrestricted while its preferred monitor is connected");
    objects[1].object.active=false; cache.invalidateObject(2);
    const auto inactiveBounds=cache.localBounds(objects,graph,1);
    SceneCache initialInactiveCache;
    const auto initiallyInactiveBounds=initialInactiveCache.localBounds(objects,graph,1);
    const BoundsRect rootInputBounds{-objects[0].object.width/2,-objects[0].object.height/2,
        objects[0].object.width/2,objects[0].object.height/2};
    check(inactiveBounds.plain==rootInputBounds && !inactiveBounds.outlined &&
        initiallyInactiveBounds==inactiveBounds,
        "inactive child subtrees do not expand their parent's own input bounds on toggles or initial load");
    objects[1].object.active=true; objects[1].object.x=0; setObjectSize(objects[1],2500,50);
    objects[0].object.monitorId=L"primary"; objects[0].object.scale=1;
    cache.invalidateObject(2); cache.invalidateGeometry(2); cache.invalidateObject(1);
    const auto oversized=cache.displayedWorld(objects,graph,screen,2);
    const auto oversizedBounds=cache.physicalBounds(objects,graph,1,screen);
    check(oversizedBounds && isNear((oversizedBounds->left+oversizedBounds->right)/2,80) &&
        isNear(oversized->at(1).scale,1) && isNear(objects[0].object.x,80),
        "an oversized child keeps its authored placement at the edge");
    objects[1].object.x=100; cache.invalidateObject(2);
    const auto settled=cache.displayedWorld(objects,graph,screen,2);

    auto highlight=makeSlotHighlight(3,L"highlight",L"");
    setObjectSize(highlight,5000,60); highlight.object.active=true;
    objects[1].basic.hoverSend=HoverSendComponent{{3}};
    cache.invalidateObject(2);
    objects.push_back(highlight); graph.add(3);
    cache.setHoverCallBindings({HoverCallBinding{3,2,HoverDisplayMode::FollowHoveredObject}});
    const auto highlighted=cache.displayedWorld(objects,graph,screen,2);
    check(highlighted->at(3).monitorId==L"primary" && cache.rootOf(objects,graph,3)==1 &&
        isNear(highlighted->at(1).x,settled->at(1).x),
        "transient hover display follows its source root and does not displace its source root");

    auto first=SceneObject::createImage(201),peer=SceneObject::createImage(202);
    first.object.x=1820; peer.object.x=1430;
    for (auto* object:{&first,&peer}) {
        object->object.y=500; object->object.monitorId=L"primary";
        setObjectSize(*object,200,100);
    }
    std::vector<SceneObject> separate{first,peer};
    ObjectGraph separateGraph; separateGraph.add(201); separateGraph.add(202);
    SceneCache separateCache;
    separateCache.displayedWorld(separate,separateGraph,screen);
    const auto peerBounds=separateCache.physicalBounds(separate,separateGraph,202,screen);
    setObjectSize(separate.front(),1000,100); separateCache.invalidateGeometry(201);
    const auto resizedWorld=separateCache.displayedWorld(separate,separateGraph,screen);
    const auto resizedBounds=separateCache.physicalBounds(separate,separateGraph,201,screen);
    check(resizedBounds && resizedBounds->right>screen.pixels.right && isNear(resizedWorld->at(201).x,1820) &&
        isNear(resizedWorld->at(202).x,1430) && separateCache.physicalBounds(separate,separateGraph,202,screen)==peerBounds,
        "resizing one object past an edge preserves its center and another object's placement");

    const auto environmentBefore=monitorEnvironmentCounts;
    const auto nativeEnvironment=readMonitorEnvironment();
    check(nativeEnvironment.has_value(),"one startup monitor environment snapshot is available");
    const auto environmentStartup=monitorEnvironmentCounts;
    check(environmentStartup.enumerations==environmentBefore.enumerations+1 &&
        environmentStartup.displayConfigReads==environmentBefore.displayConfigReads+1 &&
        environmentStartup.dpiReads>environmentBefore.dpiReads,
        "startup performs exactly one monitor enumeration and one display-configuration read");
    if (nativeEnvironment) {
        const auto actual=ResponsiveLayout::capture(*nativeEnvironment).resolve(*nativeEnvironment);
        check(actual.has_value(),"startup monitor snapshot resolves a responsive layout");
        if (actual) {
            auto animated=SceneObject::createImage(501);
            animated.basic.image->width=animated.basic.image->height=64; animated.basic.image->animation.emplace();
            animated.object.x=animated.object.y=100; animated.object.monitorId=actual->monitors.front().id;
            std::vector<SceneObject> frames{animated}; ObjectGraph frameGraph; frameGraph.add(501);
            SceneCache frameCache; frameCache.geometries(frames,frameGraph,*actual);
            const auto frameAggregateUpdates=frameCache.aggregateUpdates();
            for (unsigned frame=0;frame<1000;++frame) {
                frames[0].object.x=100+frame*.125; frames[0].object.scale=1+(frame%3)*.125;
                frames[0].object.monitorId=actual->monitors[frame%actual->monitors.size()].id;
                frames[0].basic.image->animation->playback.positionMs=frame*16.0;
                frameCache.invalidateObject(501);
                frameCache.displayedWorld(frames,frameGraph,*actual);
                frameCache.geometries(frames,frameGraph,*actual);
                frameCache.inputOrder(frames,frameGraph,*actual,PointerTarget::Any);
            }
            check(frameCache.aggregateUpdates()==frameAggregateUpdates,
                "1000 root transform, monitor and GIF-phase updates reuse local subtree aggregates");
        }
    }
    check(monitorEnvironmentCounts.enumerations==environmentStartup.enumerations &&
        monitorEnvironmentCounts.displayConfigReads==environmentStartup.displayConfigReads &&
        monitorEnvironmentCounts.dpiReads==environmentStartup.dpiReads,
        "1000 geometry, input-cache and GIF-like updates perform no OS monitor, display-configuration or DPI reads");
    std::cout<<(failures?"FAILED":"PASS")<<": monitor placement and incremental bounds\n";
    return failures?1:0;
}
