#include "native/domains/scene/scene_runtime.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/persistence/probe_state.hpp"
#include "native/block_skin.hpp"
#include <objbase.h>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

namespace {
int failures{},checks{};
void check(bool value,const char* name) { ++checks; if (!value) { ++failures; std::cerr<<"FAIL: "<<name<<'\n'; } }
std::wstring quote(const std::filesystem::path& path) { return L"\""+path.wstring()+L"\""; }
}
int wmain(int count,wchar_t** args) {
    using namespace hud;
    if (count!=2 || FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    try {
        const auto root=std::filesystem::absolute(args[1]).parent_path().parent_path()/L"scene-tests"/std::to_wstring(GetCurrentProcessId());
        std::filesystem::create_directories(root);
        const Screen screen{{0,0,1920,1080},96};
        {
            auto parent=SceneObject::createImage(1001);
            parent.object={400,400,1};setObjectSize(parent,80,60);
            auto child=SceneObject::createImage(1002);
            child.object={0,0,1};setObjectSize(child,80,60);
            parent.basic.childSize=ChildSizeComponent{child.id,true,true,0,0};
            std::vector<SceneObject> bound{parent,child};
            ObjectGraph boundGraph;
            if (!boundGraph.add(parent.id) || !boundGraph.add(child.id) ||
                !boundGraph.connect(parent.id,child.id) || !resolveChildSizes(bound,boundGraph))
                throw std::runtime_error("prepare child-size bound geometry");
            SceneCache cache;
            const auto before=cache.geometries(bound,boundGraph,screen).at(0);
            check(before && before->window.width()==80 && before->window.height()==60,
                  "child-size parent starts with cached 80 by 60 geometry");
            const auto warmRevision=cache.layoutRevision();
            cache.geometries(bound,boundGraph,screen);
            check(cache.layoutRevision()==warmRevision,"unchanged child-size geometry remains cached");
            setObjectSize(bound[1],140,90);
            std::set<ObjectId> resized;
            if (!resolveChildSizes(bound,boundGraph,ChildSizeLinkPolicy::RejectInvalid,&resized))
                throw std::runtime_error("resize child-size bound geometry");
            check(resized.contains(parent.id) && bound[0].object.x==400 && bound[0].object.y==400,
                  "centre-pivot child-size edit changes parent size without moving its centre");
            cache.invalidateObjects(); // Same invalidation used after installSizedObject.
            const auto after=cache.geometries(bound,boundGraph,screen).at(0);
            check(before && after && after->window.width()==140 && after->window.height()==90 &&
                  before->window.left+before->window.right==after->window.left+after->window.right &&
                  before->window.top+before->window.bottom==after->window.top+after->window.bottom &&
                  cache.layoutRevision()>warmRevision,
                  "size-only child binding refreshes the existing scene geometry cache");
        }
        auto group=SceneObject::create(1); group.object={300,300,2};
        group.object.leftClickAllowed=group.object.dragAllowed=group.object.rightClickAllowed=false;
        auto slot=SceneObject::createSlot(2); slot.object={10,-10,.5};
        slot.object.leftClickAllowed=slot.object.dragAllowed=slot.object.rightClickAllowed=false;
        slot.object.hoverEnabled=true;
        slot.basic.image->width=80; slot.basic.image->height=60;
        auto item=SceneObject::createItem(3); item.object={0,0,1};
        setObjectSize(item,40,30); item.basic.image->animation.emplace(); item.basic.image->animation->playback.speed=2;
        const auto output=root/L"슬롯 실행 결과.bin";
        item.basic.clickAction=LaunchAction{quote(args[1])+L" --capture "+quote(output)+L" slot-child"};
        std::vector<SceneObject> scene{group,slot,item};
        ObjectGraph graph; for (const auto& object:scene) graph.add(object.id);
        graph.connect(1,2); graph.connect(2,3);
        check(!group.basic.image && !group.item() && !slot.item() && !slot.basic.image->animation,
              "common object has no image/action/playback, slot has no action or dynamic state");
        const auto world=sceneTransforms(scene,graph);
        check(world && world->at(3).x==320 && world->at(3).y==280 && world->at(3).scale==1,"native scene uses relative transforms");
        const auto pixel=screen.toPixels({320,280});
        check(!hitScene(scene,graph,screen,pixel,PointerTarget::LeftClick) && !sceneAction(scene,graph,2),
              "disabled slot blocks its own click and child action");
        scene[1].object.leftClickAllowed=scene[1].object.dragAllowed=scene[1].object.rightClickAllowed=true;
        const auto hit=hitScene(scene,graph,screen,pixel,PointerTarget::LeftClick);
        check(hit==1 && scene[*hit].id==2,"transparent slot receives clicks through its non-interactable item");
        check(hitScene(scene,graph,screen,pixel,PointerTarget::Hover)==1,"slot owns both click and hover through its non-interactable item");
        scene[0].object.rightClickAllowed=true;scene[0].object.dragAllowed=true;
        check(hitScene(scene,graph,screen,pixel,PointerTarget::LeftClick)==1 &&
              hitScene(scene,graph,screen,pixel,PointerTarget::RightClick)==0 &&
              hitScene(scene,graph,screen,pixel,PointerTarget::Drag)==0,
              "parent-first routing uses each permission and does not inherit a denied left click into the Slot");
        scene[1].object.leftClickAllowed=false;
        check(!hitScene(scene,graph,screen,pixel,PointerTarget::LeftClick) && !sceneAction(scene,graph,2),
              "left-click denial blocks action dispatch independently of permitted drag and right click");
        scene[1].object.leftClickAllowed=true;
        scene[0].object.rightClickAllowed=false;scene[0].object.dragAllowed=false;
        scene[2].object.hoverEnabled=false;
        check(hitScene(scene,graph,screen,pixel,PointerTarget::Hover)==1,"child hover policy cannot mask its owning slot");
        const auto bounds=objectGeometry(scene[2],world->at(3),screen);
        check(bounds && bounds->window.width()==40 && bounds->window.height()==30 && !scene[2].image(),
              "fixed image dimensions define a transparent hit area without an image asset");
        const auto* action=sceneAction(scene,graph,2);
        check(action && action->path==item.basic.clickAction->path && !sceneAction(scene,graph,3),"slot resolves child action and bound item never executes directly");
        check(action && SUCCEEDED(executeLaunch(2,*action).code),"slot child action uses the real Windows launch path");
        scene[0].object.active=false;
        const auto suspended=sceneTransforms(scene,graph);
        check(suspended && !suspended->at(3).active && !hitScene(scene,graph,screen,pixel,PointerTarget::Any) && !sceneAction(scene,graph,2),
              "inactive parent suppresses the complete subtree and event/action routing");
        scene[0].object.active=true;
        scene[0].object.position=ObjectPosition::Topmost;
        check(sceneTransforms(scene,graph)->at(3).position==ObjectPosition::Desktop && scene[2].object.position==ObjectPosition::Desktop,
              "child keeps its saved Position after an ancestor's placement changes");
        scene[0].object.position=ObjectPosition::Normal;
        auto overlay=SceneObject::createImage(4); overlay.object={320,280,1}; overlay.basic.image->width=40; overlay.basic.image->height=30;
        scene.push_back(overlay); graph.add(4);
        scene[1].object.loadOrder=10; scene[2].object.loadOrder=5;
        check(hitScene(scene,graph,screen,pixel,PointerTarget::Any)==1,"larger load order wins drawing and hit testing independent of creation order");
        scene[3].object.position=ObjectPosition::Topmost;
        check(hitScene(scene,graph,screen,pixel,PointerTarget::Any)==3,"topmost placement remains above normal objects");
        scene.pop_back(); graph.remove(4);
        scene[1].object.position=ObjectPosition::Desktop; scene[1].object.loadOrder=-17;
        const auto deadline=GetTickCount64()+3000;
        while (!std::filesystem::exists(output) && GetTickCount64()<deadline) Sleep(10);
        check(std::filesystem::exists(output) && std::filesystem::file_size(output)==22,"real child command receives exact slot-child argument");
        ProbeState state; state.framesPerSecond=24; state.selectedId=3;
        scene[1].object.leftClickAllowed=scene[1].object.dragAllowed=scene[1].object.rightClickAllowed=false;
        for (const auto& object:scene) state.objects.push_back(saveObject(object));
        state.links.assign(graph.links().begin(),graph.links().end());
        const auto statePath=root/L"scene.bin";
        check(SUCCEEDED(saveProbeState(statePath,state)),"save typed scene with hierarchy");
        const auto restored=loadProbeState(statePath);
        check(SUCCEEDED(restored.code) && restored.state.objects.size()==3 && restored.state.links==state.links &&
              !restored.state.objects[0].basic.image && !restored.state.objects[1].item() &&
              restored.state.objects[1].transform.y==-10 && !restored.state.objects[1].transform.leftClickAllowed &&
              !restored.state.objects[1].transform.dragAllowed && !restored.state.objects[1].transform.rightClickAllowed &&
              restored.state.objects[1].transform.position==ObjectPosition::Desktop && restored.state.objects[1].transform.loadOrder==-17 &&
              restored.state.objects[2].basic.image->width==40 && restored.state.objects[2].basic.image->animationSpeed==2 &&
              restored.state.objects[2].basic.clickAction && restored.state.objects[2].basic.clickAction->path==item.basic.clickAction->path,
              "restore component types, negative local offsets, dimensions, policies, action and dynamic speed");
        auto invalid=state; invalid.links.push_back({1,3});
        check(FAILED(saveProbeState(statePath,invalid)) && loadProbeState(statePath).state.links==state.links,"second parent cannot overwrite a valid saved scene");
        invalid=state; invalid.links.push_back({3,1});
        check(FAILED(saveProbeState(statePath,invalid)),"cyclic hierarchy rejected without partial persistence");
        graph.disconnect(2,3);
        check(!sceneAction(scene,graph,2) && sceneAction(scene,graph,3),"detached item regains its own launch path");
        const auto locals=rebaseTransforms(graph,*world);
        for (auto& object:scene) {
            const auto& value=locals.at(object.id);
            object.object.x=value.x; object.object.y=value.y; object.object.scale=value.scale;
        }
        scene[2].object.leftClickAllowed=scene[2].object.dragAllowed=scene[2].object.rightClickAllowed=false; scene[1].object.hoverEnabled=false;
        check(!hitScene(scene,graph,screen,pixel,PointerTarget::LeftClick) && !hitScene(scene,graph,screen,pixel,PointerTarget::Hover),
              "disabled click and hover deliver no events even for overlapping transparent images");
        auto hotbar=minecraftHotbar(projectResourceRoot(),screen,100);
        unsigned slots{},items{},dynamic{}; bool paths=true;
        ObjectGraph hotbarGraph; std::vector<SceneObject> hotbarObjects;
        for (const auto& object:hotbar.objects) {
            slots+=object.custom.slot.has_value(); items+=object.custom.item.has_value();
            dynamic+=object.basic.image && object.basic.image->animationSpeed.has_value();
            if (object.basic.image && !object.basic.image->path.empty()) paths=paths && std::filesystem::is_regular_file(object.basic.image->path);
            hotbarGraph.add(object.id); hotbarObjects.push_back(restoreObject(object));
        }
        for (const auto& link:hotbar.links) hotbarGraph.connect(link.parent,link.child);
        const auto original=sceneTransforms(hotbarObjects,hotbarGraph);
        check(hotbar.objects.size()==20 && hotbar.links.size()==19 && slots==9 && items==9 && dynamic==2 && paths,
              "Minecraft hotbar contains 9 independent slots/items and existing static/dynamic resource files");
        hotbarObjects[0].object.scale=2; hotbarObjects[0].object.x+=30;
        const auto scaled=sceneTransforms(hotbarObjects,hotbarGraph);
        const auto firstItem=hotbar.selectedId;
        check(original && scaled && original->at(firstItem).x==720 && scaled->at(firstItem).x==510 && scaled->at(firstItem).scale==2,
              "moving/scaling the hotbar root moves and scales all nested items");
        const auto single=minecraftSlot(projectResourceRoot(),screen,200);
        check(single.objects.size()==1 && single.links.empty() && single.selectedId==200 &&
              std::filesystem::path(single.objects[0].basic.image->path).filename()==L"slot.png" && std::filesystem::is_regular_file(single.objects[0].basic.image->path),
              "default slot factory creates one empty Slot with its real skin image");
    } catch (const std::exception& error) { check(false,error.what()); }
      catch (...) { check(false,"unexpected typed scene failure"); }
    CoUninitialize(); std::cout<<(failures?"FAILED":"PASS")<<": "<<checks<<" typed scene/runtime checks\n";
    return failures?1:0;
}
