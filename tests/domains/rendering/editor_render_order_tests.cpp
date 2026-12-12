#if defined(HUD_EDITOR_ORDER_BASELINE_HEADER)
#include HUD_EDITOR_ORDER_BASELINE_HEADER
#else
#include "native/domains/editor/editor_ui.hpp"
#define HUD_EDITOR_PAINT_SOURCE_SUPPORTED 1
#endif
#include <cmath>
#include <iostream>
#include <limits>
#include <iterator>
using namespace hud;
namespace {
int checks{},failures{};
void check(bool ok,const char* why) {++checks;if (!ok) {++failures;std::cerr<<"FAIL: "<<why<<'\n';}}
SceneObject image(ObjectId id,std::int64_t order) {
    auto o=SceneObject::createImage(id);o.object.loadOrder=order;o.object.x=o.object.y=100;
    setObjectSize(o,80,80);return o;
}
struct Fixture {
    Screen screen{{0,0,1920,1080},96};
    std::vector<SceneObject> objects;ObjectGraph graph;SceneLayoutSystem layout;TransformMap world;SceneHierarchy hierarchy;
    std::vector<std::optional<PixelRect>> bounds;std::vector<std::optional<Geometry>> geometry;
    std::array<std::vector<RenderItem>,sceneSurfaceCount> body;EditorRenderPalette palette;EditorRenderCache cache;
    Fixture(std::vector<SceneObject> o,std::initializer_list<ObjectLink> links={}):objects(std::move(o)) {
        for (const auto& value:objects) graph.add(value.id);
        for (const auto& link:links) graph.connect(link.parent,link.child);
        refresh();
    }
    void refresh() {
        layout.invalidateStructure();world=*layout.activeWorld(objects,graph);hierarchy=layout.hierarchy(objects,graph);
        bounds.assign(objects.size(),PixelRect{80,80,160,160});
        geometry.assign(objects.size(),Geometry{PixelRect{80,80,160,160},0,0,80,80});
    }
    void addPaint(ObjectId id,std::int64_t order,SortingLayer sorting=SortingLayer::Desktop,float opacity=1,
        unsigned surface=desktopFrontSurface) {
        body[surface].push_back({id,palette.cyan,*geometry.front(),0,order,{},0,opacity});
        body[surface].back().sortingLayer=sorting;
    }
    const auto& ui(ObjectId id,std::uint64_t orderRevision=1,std::uint64_t listRevision=1,bool changed=false,
        bool hover=false) {
#if defined(HUD_EDITOR_PAINT_SOURCE_SUPPORTED)
        const EditorPaintSource paint{&body,listRevision,changed};
        return cache.items(objects,graph,world,screen,hover?std::set<ObjectId>{}:std::set<ObjectId>{id},{},bounds,1,
            hierarchy,geometry,hover?std::optional(id):std::nullopt,orderRevision,paint);
#else
        (void)listRevision;(void)changed;
        return cache.items(objects,graph,world,screen,hover?std::set<ObjectId>{}:std::set<ObjectId>{id},{},bounds,1,
            hierarchy,geometry,hover?std::optional(id):std::nullopt,orderRevision);
#endif
    }
};
bool allOrder(const std::vector<RenderItem>& ui,std::int64_t order,SortingLayer sorting=SortingLayer::Desktop) {
    return !ui.empty() && std::all_of(ui.begin(),ui.end(),[&](const auto& item){return item.loadOrder==order && item.sortingLayer==sorting;});
}
void sparseBodyOrdering() {
    Fixture f({image(1,1024),image(2,2048),image(3,3072)});
    f.addPaint(1,1024);f.addPaint(2,2048);f.addPaint(3,3072);
    const auto& ui=f.ui(2)[desktopFrontSurface];
    check(allOrder(ui,2048),"selection strips use the selected body's sparse OIL rather than the retired constant 2");
    std::vector<RenderItem> merged;
    std::merge(f.body[desktopFrontSurface].begin(),f.body[desktopFrontSurface].end(),ui.begin(),ui.end(),std::back_inserter(merged),
        [](const auto& a,const auto& b){return sortingLess(a,b);});
    const auto position=[&](ObjectId id){return std::find_if(merged.begin(),merged.end(),[&](const auto& v){return v.id==id;})-merged.begin();};
    const auto first=std::find_if(merged.begin(),merged.end(),[](const auto& v){return v.id>100;})-merged.begin();
    check(position(1)<position(2) && position(2)<first,"scene/UI merge paints the border after both the rear body and its selected body");
    check(position(3)>first && merged.back().id==3,"a genuinely higher unrelated body still covers the selected border");
    const auto& hover=f.ui(2,1,1,false,true)[desktopFrontSurface];
    check(hover.size()==1 && allOrder(hover,2048),"editor hover tint shares the selected body's exact render key");
    f.world.at(2).sortingLayer=SortingLayer::Inventory;f.world.at(2).loadOrder=-4096;
    f.body={};f.addPaint(2,-4096,SortingLayer::Inventory);
    check(allOrder(f.ui(2,2)[desktopFrontSurface],-4096,SortingLayer::Inventory),"an SL/OIL change invalidates cached decoration ordering without changing geometry");
    f.world.at(2).loadOrder=(std::numeric_limits<std::int64_t>::max)();f.body={};f.addPaint(2,f.world.at(2).loadOrder,SortingLayer::Inventory);
    check(allOrder(f.ui(2,3)[desktopFrontSurface],f.world.at(2).loadOrder,SortingLayer::Inventory),"INT64_MAX order uses a tie after the body without overflow arithmetic");
}
void groupPaintAndMembership() {
    auto slot=image(10,0);slot.basic.inputGroup.emplace();auto item=image(20,3072);
    Fixture f({slot,item,image(30,2048)},{{10,20}});
    f.addPaint(10,0);f.addPaint(30,2048);f.addPaint(20,3072);
    check(allOrder(f.ui(10)[desktopFrontSurface],3072),"an InputGroup border follows the independent OIL of its visible Item");
    check(allOrder(f.ui(10,1,1,false,true)[desktopFrontSurface],3072),"group editor hover uses the same foreground descendant order");
    f.body={};f.addPaint(10,64);f.addPaint(30,2048);
    check(allOrder(f.ui(10,1,2)[desktopFrontSurface],64),"a source-list change retires a suppressed owned Item and uses only the linked destination's actual key");
    f.body={};f.addPaint(10,64);f.addPaint(20,9000,SortingLayer::Inventory,0);f.addPaint(30,2048);
    check(allOrder(f.ui(10,1,2,true)[desktopFrontSurface],64),"a presentation change ignores an invisible child part without promoting the group");
    f.world.at(20).position=ObjectPosition::Topmost;
    const auto otherSurface=sceneSurface(f.world.at(20));
    f.body={};f.addPaint(10,64);f.addPaint(20,12000,SortingLayer::Inventory,1,otherSurface);f.addPaint(30,2048);
    check(allOrder(f.ui(10,1,3)[desktopFrontSurface],64) && f.ui(10,1,3)[otherSurface].empty(),
        "a descendant in another Position surface does not move the selection across host boundaries");
    f.objects[0].disabledComponents.insert(ComponentType::InputGroup);f.refresh();
    f.body={};f.addPaint(10,0);f.addPaint(20,3072);
    check(allOrder(f.ui(10,2,4)[desktopFrontSurface],0),"an ordinary image without InputGroup keeps its own body key");
    f.objects[0].disabledComponents.insert(ComponentType::Image);f.refresh();
    f.body={};f.addPaint(20,3072);
    check(allOrder(f.ui(10,2,5)[desktopFrontSurface],3072),"Image Off makes the structural selection follow the actually painted descendant");
}
void nestedAndWarmCache() {
    auto root=SceneObject::create(10);root.object.x=root.object.y=100;root.basic.inputGroup.emplace();
    auto inner=SceneObject::create(20);inner.basic.inputGroup.emplace();
    Fixture f({root,inner,image(30,4096)},{{10,20},{20,30}});f.addPaint(30,4096,SortingLayer::Inventory);
    check(allOrder(f.ui(10)[desktopFrontSurface],4096,SortingLayer::Inventory),"postorder aggregation includes a visible nested InputGroup descendant");
    f.body={};
    check(allOrder(f.ui(10)[desktopFrontSurface],4096,SortingLayer::Inventory),
        "a warm cache does not scan the borrowed body lists while source revisions are unchanged");
    check(allOrder(f.ui(10,1,2)[desktopFrontSurface],0),
        "a list revision removes stale descendant keys even when geometry and OIL revision are unchanged");
    f.world.at(10).active=false;
    check(f.ui(10,1,3)[desktopFrontSurface].empty(),"an inactive selected owner contributes no selection decoration");
}
#if defined(HUD_EDITOR_PAINT_SOURCE_SUPPORTED)
void slotItemHandleDiscriminators() {
    Screen screen{{0,0,1280,800},96};
    screen.monitors={
        {L"primary",{0,0,1280,800},{0,0,1280,760},96,1,true},
        {L"scaled",{1280,0,2560,1000},{1280,24,2560,1000},144,0.8,false},
    };
    const auto diagonal=std::sqrt(0.5);
    const EditorResizeFrame frame{{{1900,400},{diagonal,diagonal},{-diagonal,diagonal},124,96},desktopFrontSurface,1};
    constexpr SceneResizeAvailability all{true,true,true};
    const auto slotHandles=editorResizeHandles(frame,screen,all);
    const auto itemHandles=editorResizeHandles(frame,screen,all,true);
    check(slotHandles.size()==8 && itemHandles.size()==4,"the Slot keeps eight points and the rotated Item has four corners");
    bool scales=true,exactHits=true;
    for (const auto& circle:itemHandles) {
        const auto slot=std::ranges::find_if(slotHandles,[&](const auto& handle) { return handle.hit.handle==circle.hit.handle; });
        const auto originalRadius=(circle.hit.handle.corner()?7.0:4.0)*1.5;
        scales&=slot!=slotHandles.end() && std::abs(slot->halfSize-originalRadius*0.8)<1e-8 &&
            std::abs(circle.halfSize-slot->halfSize*0.7)<1e-8 &&
            std::abs((circle.geometry.right-circle.geometry.left)*screen.renderFactor()-2*circle.halfSize)<1e-8;
        const auto inside=hitEditorResizeHandle(std::span(&circle,1),{circle.center.x+circle.halfSize-0.1,circle.center.y});
        const auto outside=hitEditorResizeHandle(std::span(&circle,1),{circle.center.x+circle.halfSize+0.1,circle.center.y});
        const auto corner=sceneResizeHandlePoint(frame.geometry,circle.hit.handle);
        exactHits&=circle.hit.handle.corner() && circle.center.x==corner.x && circle.center.y==corner.y &&
            inside && inside->slotItem && inside->handle==circle.hit.handle && !outside;
    }
    check(scales,"each Slot resize circle is 80 percent of its original size and each Item circle remains 70 percent of its Slot equivalent");
    check(exactHits,"rotated Item handles are centred on their real corners and use the smaller circular hit radius");

    const auto move=editorSlotItemMoveToggle(frame,screen,slotHandles,&frame);
    check(move && move->hit.togglesItemMove() && std::abs(move->halfSize-23.4)<1e-8,
        "the single move toggle is a 31.2 DIP square at the Item monitor DPI");
    if (!move) return;
    const auto toggleHit=hitEditorResizeHandle(std::span(&*move,1),move->center);
    const Point moveCorner{move->center.x+0.9*move->halfSize,move->center.y+0.9*move->halfSize};
    const auto atMoveCorner=hitEditorResizeHandle(std::span(&*move,1),moveCorner);
    check(toggleHit && toggleHit->togglesItemMove() && !toggleHit->movesItem() &&
        atMoveCorner && atMoveCorner->togglesItemMove() &&
        !hitEditorResizeHandle(std::span(&*move,1),{move->center.x+move->halfSize+0.1,move->center.y}) &&
        !hitEditorResizeHandle(std::span(&*move,1),frame.geometry.center),
        "only the toggle square selects the mode; its body is a separate target");

    auto clipped=frame;
    clipped.geometry={{40,200},{1,0},{0,1},100,70};
    const auto clippedHandles=editorResizeHandles(clipped,screen,all,true);
    check(clippedHandles.size()==2 && std::ranges::all_of(clippedHandles,[](const auto& handle) {
        return handle.hit.handle.x==1 && handle.center.x==90;
    }),"the clipped Item has only its two visible corners");

    auto tiny=frame;
    tiny.geometry.center={1294,36}; tiny.geometry.width=2; tiny.geometry.height=3;
    const auto tinyCorners=editorResizeHandles(tiny,screen,all,true);
    check(!tinyCorners.empty() && std::ranges::all_of(tinyCorners,[&](const auto& handle) {
        const auto corner=sceneResizeHandlePoint(tiny.geometry,handle.hit.handle);
        return handle.hit.handle.corner() && handle.center.x==corner.x && handle.center.y==corner.y;
    }),"tiny Item handles stay on the outline even when there is no room for all four");
    const auto tinySlot=editorResizeHandles(tiny,screen,all);
    const auto tinyToggle=editorSlotItemMoveToggle(tiny,screen,tinySlot);
    check(tinyToggle && tinyToggle->geometry.window.left>=1280 && tinyToggle->geometry.window.top>=24 &&
        tinyToggle->geometry.window.right<=2560 &&
        !hitEditorResizeHandle(std::span(&*tinyToggle,1),tiny.geometry.center),
        "a tiny Item retains a visible toggle without covering its body centre");
    tiny.geometry.center={1269,25};
    const auto primaryToggle=editorSlotItemMoveToggle(tiny,screen,editorResizeHandles(tiny,screen,all));
    check(primaryToggle && primaryToggle->halfSize==15.6 && primaryToggle->geometry.window.right<=1280,
        "at 96 DPI the single toggle fits at the right edge");

    std::array<std::vector<RenderItem>,sceneSurfaceCount> items;
    std::array<std::vector<Geometry>,sceneSurfaceCount> placement;
    EditorResizeDecorations decorations;
    auto& painted=items[desktopFrontSurface];
    decorations.append(items,placement,screen,std::span(&*move,1),std::nullopt);
    check(painted.size()==1 && painted[0].image && !painted[0].text && painted[0].detailTier==DetailPaintTier::Overlay,
        "the editor paints one move icon with the mode off");
    if (painted.size()!=1 || !painted[0].image) return;
    const auto offImage=painted[0].image;
    painted.clear();
    decorations.append(items,placement,screen,std::span(&*move,1),std::nullopt,std::nullopt,true);
    check(painted.size()==1 && painted[0].image,"the mode reuses the same single overlay with the active icon");
    if (painted.size()!=1 || !painted[0].image) return;
    const auto pixel=[](const DecodedImage& image,unsigned x,unsigned y) {
        const auto& data=image.atlas.front().pixels;
        const auto start=data.data()+std::size_t(y)*image.stride+x*4;
        return std::array{start[0],start[1],start[2],start[3]};
    };
    const std::array<std::uint8_t,4> yellow{64,191,255,255},gray{174,163,155,255},dark{40,30,26,255};
    const std::array<std::uint8_t,4> outline{43,35,16,255};
    const auto& onImage=*painted[0].image;
    check(offImage->width==52 && onImage.width==52 &&
        pixel(*offImage,0,0)==outline && pixel(onImage,0,0)==outline &&
        pixel(*offImage,25,25)==dark && pixel(onImage,25,25)==dark &&
        pixel(*offImage,25,12)==gray && pixel(onImage,25,12)==yellow,
        "the active move mode recolors just its glyph");
}

void slotActionFrameClearance() {
    const auto clear=[](Point center,double halfSize,const EditorResizeFrame& frame,double gap) {
        const auto& shape=frame.geometry;
        auto bounds=shape.center;
        auto outer=shape.center;
        for (int y:{-1,1}) for (int x:{-1,1}) {
            const auto corner=sceneResizeHandlePoint(shape,{x,y});
            bounds.x=std::min(bounds.x,corner.x); bounds.y=std::min(bounds.y,corner.y);
            outer.x=std::max(outer.x,corner.x); outer.y=std::max(outer.y,corner.y);
        }
        const auto distance=std::max({bounds.x-center.x-halfSize,center.x-halfSize-outer.x,
            bounds.y-center.y-halfSize,center.y-halfSize-outer.y});
        return distance+1e-8>=gap;
    };
    Screen screen{{0,0,240,200},96};
    const std::array slots{
        EditorResizeFrame{{{161,100},{1,0},{0,1},160,220},desktopFrontSurface,1},
        EditorResizeFrame{{{79,100},{1,0},{0,1},160,220},desktopFrontSurface,1},
        EditorResizeFrame{{{120,132},{1,0},{0,1},260,160},desktopFrontSurface,1},
        EditorResizeFrame{{{120,68},{1,0},{0,1},260,160},desktopFrontSurface,1},
    };
    bool fourDirections=true;
    for (const auto& slot:slots) {
        const EditorResizeFrame item{{slot.geometry.center,{1,0},{0,1},50,50},desktopFrontSurface,1};
        const auto toggle=editorSlotItemMoveToggle(item,screen,{},&slot);
        fourDirections&=toggle && clear(toggle->center,toggle->halfSize,item,12) &&
            clear(toggle->center,toggle->halfSize,slot,12) && toggle->geometry.window.left>=0 &&
            toggle->geometry.window.right<=240 && toggle->geometry.window.top>=0 && toggle->geometry.window.bottom<=200;
    }
    check(fourDirections,"all four sides can keep the move toggle clear of the selected Slot and Item");

    const auto diagonal=std::sqrt(0.5);
    const EditorResizeFrame rotated{{{122,93},{diagonal,diagonal},{-diagonal,diagonal},62,42},desktopFrontSurface,1};
    const EditorResizeFrame slot{{{109,78},{1,0},{0,1},130,108},desktopFrontSurface,1};
    const auto toggle=editorSlotItemMoveToggle(rotated,screen,{},&slot);
    check(toggle && clear(toggle->center,toggle->halfSize,rotated,12) && clear(toggle->center,toggle->halfSize,slot,12),
        "the rotated Item toggle stays outside both outline bounds");

    Screen narrow{{0,0,54,200},96};
    const EditorResizeFrame item{{{27,100},{1,0},{0,1},30,80},desktopFrontSurface,1};
    const auto alone=editorSlotItemMoveToggle(item,narrow);
    const EditorResizeFrame full{{{27,100},{1,0},{0,1},54,200},desktopFrontSurface,1};
    check(alone && clear(alone->center,alone->halfSize,item,12) && !editorSlotItemMoveToggle(full,narrow),
        "the move toggle fits a narrow screen when space beside the Item is available");
}

void selectionActionHandles() {
    const auto samePoint=[](Point first,Point second) {
        return std::hypot(first.x-second.x,first.y-second.y)<1e-8;
    };
    const auto contained=[](const PixelRect& bounds,const EditorResizeHandle& control) {
        const auto& window=control.geometry.window;
        return window.left>=bounds.left && window.top>=bounds.top && window.right<=bounds.right &&
            window.bottom<=bounds.bottom;
    };
    Screen screen{{0,0,640,500},96};
    screen.monitors={
        {L"primary",{0,0,640,500},{0,0,640,464},96,1,true},
        {L"scaled",{-480,40,0,540},{-480,64,0,540},144,0.8,false},
    };
    const EditorResizeFrame frame{{{320,250},{1,0},{0,1},140,100},desktopFrontSurface,1};
    auto handles=editorResizeHandles(frame,screen,{true,true,true});
    const auto locked=editorDragLockToggle(frame,screen,true);
    const auto unlocked=editorDragLockToggle(frame,screen,false);
    check(locked && unlocked && samePoint(locked->center,unlocked->center) &&
        locked->geometry.window==unlocked->geometry.window && locked->dragLocked && !unlocked->dragLocked &&
        locked->center.x==frame.geometry.center.x && locked->geometry.window.bottom<200 && locked->geometry.rotation==0,
        "the lock toggle stays upright above the frame and both states share the same geometry");
    if (!locked || !unlocked) return;
    handles.push_back(*locked);
    const auto rotate=editorRotationHandle(frame,screen,handles);
    check(rotate && rotate->center.x==frame.geometry.center.x && rotate->geometry.window.top>300,
        "the rotation handle starts outside the bottom midpoint and the bottom resize grip");
    if (!rotate) return;
    handles.push_back(*rotate);
    const auto lockHit=hitEditorResizeHandle(handles,locked->center);
    const auto rotationHit=hitEditorResizeHandle(handles,rotate->center);
    check(lockHit && lockHit->togglesDragLock() && rotationHit && rotationHit->rotatesSelection() &&
        !hitEditorResizeHandle(handles,{rotate->center.x+rotate->halfSize*0.9,rotate->center.y+rotate->halfSize*0.9}),
        "hit testing uses separate lock and rotation actions and the visible circular target");

    const auto diagonal=std::sqrt(0.5);
    auto tilted=frame;
    tilted.geometry.xAxis={diagonal,diagonal};
    tilted.geometry.yAxis={-diagonal,diagonal};
    tilted.geometry.center={335,258};
    const auto tiltedBottom=sceneResizeHandlePoint(tilted.geometry,{0,1});
    const auto draggedLock=editorDragLockToggle(tilted,screen,true,locked->center);
    const auto tiltedLock=editorDragLockToggle(tilted,screen,true);
    const auto tiltedRotate=editorRotationHandle(tilted,screen,{});
    check(draggedLock && samePoint(draggedLock->center,locked->center) && tiltedLock && tiltedRotate &&
        tiltedLock->center.x==tilted.geometry.center.x && tiltedLock->center.y<locked->center.y &&
        tiltedLock->geometry.rotation==0 && tiltedRotate->center.x<tiltedBottom.x && tiltedRotate->center.y>tiltedBottom.y &&
        std::abs((tiltedBottom.x-tiltedRotate->center.x)-(tiltedRotate->center.y-tiltedBottom.y))<1e-8,
        "rotation follows the tilted local bottom and the lock repositions above the outline after capture");

    auto inverted=frame;
    inverted.geometry.xAxis={-1,0};
    inverted.geometry.yAxis={0,-1};
    const auto upperLock=editorDragLockToggle(inverted,screen,true);
    const auto side=upperLock?editorRotationHandle(inverted,screen,std::span(&*upperLock,1)):std::nullopt;
    check(side && side->center.x>390 && side->center.y==frame.geometry.center.y,
        "when the inverted bottom collides with the lock, equal side clearance prefers screen right");
    if (upperLock && side) {
        const auto captured=editorRotationHandle(inverted,screen,std::span(&*upperLock,1),rotate->hit.handle);
        auto obstacle=*side;
        obstacle.center.y+=4;
        const std::array reserved{*upperLock,obstacle};
        const auto otherSide=editorRotationHandle(inverted,screen,reserved);
        check(captured && captured->hit.handle==rotate->hit.handle &&
            editor_resize_detail::overlapsResizeHandle(captured->center,captured->halfSize,*upperLock,0) &&
            otherSide && otherSide->center.x<250 && otherSide->center.y==frame.geometry.center.y,
            "the captured handle keeps its edge through overlap and idle handles avoid reserved controls");
    }

    auto nearTop=frame;
    nearTop.geometry.center={-468,81};
    nearTop.geometry.width=22;
    nearTop.geometry.height=28;
    const auto nearTopLock=editorDragLockToggle(nearTop,screen,false);
    check(nearTopLock && nearTopLock->halfSize==21 && nearTopLock->geometry.window.top==64 &&
        contained(screen.monitors[1].workArea,*nearTopLock),
        "the entire lock button stays on an offset 144-DPI monitor even at its top-left work-area corner");
    auto nearBottom=frame;
    nearBottom.geometry.center.y=411;
    const auto nearBottomRotation=editorRotationHandle(nearBottom,screen,{});
    check(nearBottomRotation && nearBottomRotation->center.x>390 && nearBottomRotation->center.y==411 &&
        contained(screen.monitors[0].workArea,*nearBottomRotation),
        "the taskbar work-area edge moves the rotation handle to a reachable side");

    auto overlap=frame;
    overlap.geometry.center.y=locked->center.y+frame.geometry.height/2+frame.padding;
    const auto pinned=editorDragLockToggle(overlap,screen,false,locked->center);
    const auto grips=editorResizeHandles(overlap,screen,{true,true,true},false,std::span(&*locked,1));
    check(pinned && samePoint(pinned->center,locked->center) &&
        std::ranges::none_of(grips,[](const auto& grip) { return grip.hit.handle==SceneResizeHandle{0,-1}; }),
        "a colliding resize grip yields to the pinned drag lock");

    std::array<std::vector<RenderItem>,sceneSurfaceCount> items;
    std::array<std::vector<Geometry>,sceneSurfaceCount> placement;
    EditorResizeDecorations decorations;
    const std::array paintedHandles{*locked,*unlocked,*rotate};
    decorations.append(items,placement,screen,paintedHandles,std::nullopt);
    const auto& painted=items[desktopFrontSurface];
    const auto& regions=placement[desktopFrontSurface];
    check(painted.size()==3 && regions.size()==3 &&
        painted[0].image && painted[1].image && painted[2].image &&
        painted[0].geometry.window==regions[0].window && painted[2].geometry.window==regions[2].window &&
        painted[0].detailTier==DetailPaintTier::Overlay && painted[2].detailTier==DetailPaintTier::Overlay,
        "each selection action contributes matching overlay and window geometry");
    if (painted.size()!=3 || !painted[0].image || !painted[1].image) return;
    const auto bodySample=[](const DecodedImage& icon) {
        return icon.atlas.front().pixels[std::size_t(icon.width*20/32)*icon.stride+(icon.width/2)*4];
    };
    check(bodySample(*painted[0].image)==editor_selection_style::stroke[0] &&
        bodySample(*painted[1].image)==editor_resize_detail::actionFace[0],
        "the locked glyph body is filled and the outlined unlocked glyph has a hollow body");
}
#endif
}
int main() {
    sparseBodyOrdering();groupPaintAndMembership();nestedAndWarmCache();
#if defined(HUD_EDITOR_PAINT_SOURCE_SUPPORTED)
    slotItemHandleDiscriminators();
    slotActionFrameClearance();
    selectionActionHandles();
#endif
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
