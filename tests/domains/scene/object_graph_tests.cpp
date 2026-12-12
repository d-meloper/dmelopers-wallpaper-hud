#include "core/object_graph.hpp"
#include "core/object.hpp"
#include "core/object_sorting.hpp"
#include "core/transforms.hpp"
#include <iostream>
#include <string_view>
namespace { int failures{}; void check(bool value,std::string_view name) { if (!value) { ++failures; std::cerr<<name<<'\n'; } } }
int main() {
    using namespace hud;
    ObjectGraph graph;
    for (ObjectId id=1;id<=6;++id) graph.add(id);
    check(graph.connect(1,2) && graph.connect(1,3) && !graph.connect(2,3),"one parent, multiple children");
    check(graph.parents(3)==std::vector<ObjectId>({1}),"parent queries share the canonical edge store");
    check(!graph.connect(3,1) && !graph.connect(3,3) && !graph.connect(3,99),"cycles, self-links and dangling links rejected");
    check(graph.connect(3,4) && graph.connect(3,5) && !graph.connect(6,4),
          "graph permits multiple children while rejecting a second parent");
    check(graph.children(3)==std::vector<ObjectId>({4,5}) && graph.parent(4)==3,
          "graph queries retain generic parent and child edges");
    graph.disconnect(3,4);
    check(!graph.parent(4) && graph.parent(5)==3,"detaching one child preserves sibling edges");
    graph.connect(3,4); graph.remove(3);
    check(graph.contains(4) && graph.contains(5) && !graph.parent(4) && !graph.parent(5),
          "parent deletion detaches surviving children");
    check(graph.parents(4).empty() && graph.children(1)==std::vector<ObjectId>({2}),"deletion removes both query directions");
    std::vector<ObjectEvent> events; HoverTracker hover;
    auto sink=[&](auto event) { events.push_back(event); };
    hover.update(4,sink); hover.update(4,sink); hover.update(5,sink); hover.update(std::nullopt,sink);
    check(events.size()==4 && events[0].id==4 && events[0].type==ObjectEventType::HoverEnter &&
          events[1].id==4 && events[1].type==ObjectEventType::HoverLeave &&
          events[2].id==5 && events[2].type==ObjectEventType::HoverEnter &&
          events[3].id==5 && events[3].type==ObjectEventType::HoverLeave,
          "hover tracker sends enter and leave only when the target changes");
    hover.update(4,sink); const auto count=events.size(); hover.forget(4); hover.update(std::nullopt,sink);
    check(events.size()==count,"deleting or disabling an object cancels its pending hover ownership");
    Object dragObject{100,100,1};
    dragObject.leftClickAllowed=dragObject.dragAllowed=dragObject.rightClickAllowed=false;
    dragObject.hoverEnabled=false;
    DragGesture drag; drag.begin(dragObject,{100,100},{{0,0,1920,1080},96},4,4);
    const auto moved=drag.move({110,110});
    check(!moved.leftClickAllowed && !moved.dragAllowed && !moved.rightClickAllowed && !moved.hoverEnabled,
          "drag preserves each event permission and hover policy");
    ObjectGraph tree; tree.add(1); tree.add(2); tree.add(3);
    tree.connect(1,2); tree.connect(2,3);
    TransformMap local{{1,{200,300,2}},{2,{-20,10,.5}},{3,{4,-2,3}}};
    auto world=resolveTransforms(tree,local);
    check(world && world->at(2).x==160 && world->at(2).y==320 && world->at(3).x==164 && world->at(3).y==318 && world->at(3).scale==3,
          "nested transforms compose signed relative offsets and scale");
    local[1]={220,330,4}; const auto changed=resolveTransforms(tree,local);
    check(changed && changed->at(3).x==148 && changed->at(3).y==366 && changed->at(3).scale==6,"parent movement and scaling propagate to all descendants");
    local[1].position=ObjectPosition::Topmost; local[2].position=ObjectPosition::Desktop;
    const auto layered=resolveTransforms(tree,local);
    check(layered && layered->at(2).position==ObjectPosition::Desktop && layered->at(3).position==ObjectPosition::Desktop,
          "parent Position changes do not override a child's saved placement");
    struct DisplayNode { ObjectId id; Object pose; };
    std::vector<DisplayNode> displayNodes{{1,{}},{2,{}},{3,{}}};
    displayNodes[0].pose.position=ObjectPosition::Topmost;
    displayNodes[0].pose.sortingLayer=SortingLayer::Inventory;
    displayNodes[0].pose.loadOrder=5;
    displayNodes[1].pose.position=ObjectPosition::Desktop;
    displayNodes[1].pose.sortingLayer=SortingLayer::Desktop;
    displayNodes[1].pose.loadOrder=1;
    displayNodes[2].pose.position=ObjectPosition::Normal;
    displayNodes[2].pose.sortingLayer=SortingLayer::DesktopHighlight;
    displayNodes[2].pose.loadOrder=3;
    ObjectGraph beforeAttach; for (ObjectId id=1;id<=3;++id) beforeAttach.add(id);
    beforeAttach.connect(2,3);
    auto afterAttach=beforeAttach; afterAttach.connect(1,2);
    const auto seeded=newParentDisplayChanges(displayNodes,beforeAttach,afterAttach,
        [](const DisplayNode& node)->const Object& {return node.pose;});
    check(seeded && seeded->size()==1 && seeded->contains(2) &&
          seeded->at(2).position==ObjectPosition::Topmost && seeded->at(2).layer==SortingLayer::Inventory,
          "new parent seeds Position and Sorting Layer on the directly attached child only");
    if (seeded && seeded->contains(2)) applyParentDisplay(displayNodes[1].pose,seeded->at(2));
    check(displayNodes[1].pose.loadOrder==1 && displayNodes[2].pose.position==ObjectPosition::Normal &&
          displayNodes[2].pose.sortingLayer==SortingLayer::DesktopHighlight && displayNodes[2].pose.loadOrder==3,
          "new parent preserves every Order In Layer and existing descendants' display values");
    displayNodes[0].pose.position=ObjectPosition::Normal;
    displayNodes[1].pose.sortingLayer=SortingLayer::DesktopHighlight;
    const auto unchanged=newParentDisplayChanges(displayNodes,afterAttach,afterAttach,
        [](const DisplayNode& node)->const Object& {return node.pose;});
    check(unchanged && unchanged->empty() && displayNodes[1].pose.position==ObjectPosition::Topmost &&
          displayNodes[1].pose.sortingLayer==SortingLayer::DesktopHighlight,
          "later parent or child edits do not reseed an unchanged parent edge");
    tree.disconnect(1,2); const auto detached=rebaseTransforms(tree,*world); const auto after=resolveTransforms(tree,detached);
    check(after && after->at(3).x==164 && after->at(3).y==318 && after->at(3).scale==3,"detaching preserves world transforms of the entire subtree");
    tree.connect(1,3); // rejected: item already has a parent
    check(tree.parent(3)==2,"multiple transform parents are rejected");
    const auto outside=geometry({-5,100,1},20,20,{{0,0,1920,1080},96});
    check(outside && outside->window.width()==5 && !geometry({-50,100,1},20,20,{{0,0,1920,1080},96}),"children clip correctly outside a screen without integer overflow");
    std::cout<<(failures?"FAIL":"PASS")<<": object graph, transforms and hover transitions\n";
    return failures?1:0;
}
