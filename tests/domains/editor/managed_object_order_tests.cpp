#include "native/domains/editor/object_order_edit.hpp"
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace hud;
unsigned checks{},failures{};
void check(bool value,const char* label) {
    ++checks;if (!value) {++failures;std::cerr<<"FAIL: "<<label<<'\n';}
}
SavedObject object(ObjectId id,std::int64_t order,SortingLayer layer=SortingLayer::Desktop) {
    SavedObject value;value.id=id;value.transform.loadOrder=order;value.transform.sortingLayer=layer;
    value.transform.leftClickAllowed=value.transform.dragAllowed=value.transform.rightClickAllowed=true;
    value.basic.rectangle.emplace();return value;
}
ProbeState scene(std::initializer_list<SavedObject> objects) {
    ProbeState state;state.objects=objects;state.sceneId="managed-order-fixture";state.generation=1;state.nextObjectId=5000;
    return state;
}
SavedObject& find(ProbeState& state,ObjectId id) {
    for (auto& object:state.objects) if (object.id==id) return object;
    throw std::runtime_error("missing fixture object");
}
const SavedObject& find(const ProbeState& state,ObjectId id) {
    for (const auto& object:state.objects) if (object.id==id) return object;
    throw std::runtime_error("missing fixture object");
}
std::vector<ObjectId> order(const ProbeState& state,SortingLayer layer=SortingLayer::Desktop,
    std::optional<ObjectPosition> position={}) {
    std::vector<std::size_t> indices;
    for (std::size_t index=0;index<state.objects.size();++index)
        if (state.objects[index].transform.sortingLayer==layer &&
            (!position || state.objects[index].transform.position==*position)) indices.push_back(index);
    std::stable_sort(indices.begin(),indices.end(),[&](auto a,auto b) {
        return state.objects[a].transform.loadOrder<state.objects[b].transform.loadOrder;
    });
    std::vector<ObjectId> result;for (const auto index:indices) result.push_back(state.objects[index].id);return result;
}
ObjectOrderEditResult move(const ProbeState& state,ObjectId id,ObjectReorderOperation operation) {
    const std::array ids{id};return reorderObjects(state,ids,operation);
}
void legacyAndAllocation() {
    auto state=scene({object(31,7),object(11,7),object(21,-1),object(41,7,SortingLayer::Inventory)});
    find(state,11).transform.active=false;
    const auto changed=normalizeManagedOrders(state);
    check(uniqueManagedOrders(state),"legacy duplicate OILs become unique even for inactive objects");
    check(order(state)==std::vector<ObjectId>({21,31,11}),"legacy OIL/source-vector tie order is preserved, not ID order");
    check(find(state,41).transform.loadOrder==7,"unrelated SL values are untouched and can equal a different SL value");
    check(changed.size()==3 && normalizeManagedOrders(state).empty(),"legacy normalization is idempotent");
    auto candidate=state;candidate.objects.push_back(object(51,-100));candidate.objects.push_back(object(61,-50));
    const auto previous31=find(state,31).transform.loadOrder;
    finalizeManagedOrders(state,candidate);
    check(order(candidate)==std::vector<ObjectId>({21,31,11,51,61}),"new objects append to the SL front with incoming internal order");
    check(find(candidate,31).transform.loadOrder==previous31,"ordinary insertion leaves existing keys untouched");
    auto relayered=candidate;find(relayered,21).transform.sortingLayer=SortingLayer::Inventory;
    finalizeManagedOrders(candidate,relayered);
    check(order(relayered,SortingLayer::Inventory)==std::vector<ObjectId>({41,21}),"SL changes allocate at the destination layer front");
    check(uniqueManagedOrders(relayered),"new and relayered objects retain global per-SL uniqueness");
}
void fourMoves() {
    const auto state=scene({object(1,0),object(2,1024),object(3,2048),object(4,3072)});
    const auto forward=move(state,2,ObjectReorderOperation::Forward);
    check(SUCCEEDED(forward.code) && order(forward.candidate)==std::vector<ObjectId>({1,3,2,4}),"forward crosses the immediate external unit");
    check(forward.changedIds==std::set<ObjectId>({2,3}) && find(forward.candidate,2).transform.loadOrder==2048 &&
        find(forward.candidate,3).transform.loadOrder==1024,"single forward is an exact two-key swap");
    const auto backward=move(state,3,ObjectReorderOperation::Backward);
    check(SUCCEEDED(backward.code) && order(backward.candidate)==std::vector<ObjectId>({1,3,2,4}),"backward crosses the previous unit");
    const auto front=move(state,2,ObjectReorderOperation::Front);
    check(SUCCEEDED(front.code) && order(front.candidate)==std::vector<ObjectId>({1,3,4,2}) &&
        front.changedIds==std::set<ObjectId>({2}),"to-front changes only the moved key when edge space exists");
    const auto back=move(state,3,ObjectReorderOperation::Back);
    check(SUCCEEDED(back.code) && order(back.candidate)==std::vector<ObjectId>({3,1,2,4}) &&
        back.changedIds==std::set<ObjectId>({3}),"to-back changes only the moved key when edge space exists");
    const auto edge=move(state,4,ObjectReorderOperation::Forward);
    check(SUCCEEDED(edge.code) && edge.changedIds.empty(),"already-front single step is a no-op");
    check(order(state)==std::vector<ObjectId>({1,2,3,4}),"reorder never mutates its accepted input state");
}
void groupsAndSelection() {
    auto state=scene({object(1,0),object(2,1024),object(3,2048),object(4,3072),object(5,4096),object(6,5120),object(7,6144)});
    find(state,1).basic.inputGroup.emplace();find(state,5).basic.inputGroup.emplace();
    state.links={{1,3},{1,5},{5,6}};
    const auto front=move(state,1,ObjectReorderOperation::Front);
    check(SUCCEEDED(front.code) && order(front.candidate)==std::vector<ObjectId>({2,4,7,1,3,5,6}),
        "a scattered group moves as one contiguous block preserving internal order");
    check(front.affectedIds==std::set<ObjectId>({1,3,5,6}),"group move includes nested groups and their descendants");
    check(front.candidate.links==state.links,"group reordering does not rewrite graph links");
    const auto nested=move(state,5,ObjectReorderOperation::Back);
    check(SUCCEEDED(nested.code) && order(nested.candidate)==std::vector<ObjectId>({5,6,1,2,3,4,7}),"an explicitly selected inner group moves its own subtree only");
    auto disabled=state;find(disabled,1).disabledComponents.insert(ComponentType::InputGroup);
    const auto single=move(disabled,1,ObjectReorderOperation::Front);
    check(SUCCEEDED(single.code) && single.affectedIds==std::set<ObjectId>({1}),"disabled InputGroup reverts to a single-object move");
    const auto many=scene({object(1,0),object(2,1024),object(3,2048),object(4,3072),object(5,4096)});
    const std::array<ObjectId,2> ids{1,3};const auto moved=reorderObjects(many,ids,ObjectReorderOperation::Forward);
    check(SUCCEEDED(moved.code) && order(moved.candidate)==std::vector<ObjectId>({2,4,1,3,5}),"multi-selection packs and moves with stable selected/unselected relative order");
}
void domainsAndBounds() {
    auto state=scene({object(1,0),object(2,1024),object(3,2048),object(4,3072,SortingLayer::Inventory)});
    find(state,2).transform.position=ObjectPosition::Topmost;
    const auto moved=move(state,1,ObjectReorderOperation::Forward);
    check(SUCCEEDED(moved.code) && order(moved.candidate,SortingLayer::Desktop,ObjectPosition::Desktop)==std::vector<ObjectId>({3,1}),
        "one step finds its neighbour within the same Position and SL");
    check(find(moved.candidate,2).transform.loadOrder==1024 && find(moved.candidate,4).transform.loadOrder==3072,
        "another Position and another SL keep their keys in an ordinary step");
    check(uniqueManagedOrders(moved.candidate),"domain partitioning still reserves keys across the whole SL");
    const auto maximum=(std::numeric_limits<std::int64_t>::max)();
    const auto minimum=(std::numeric_limits<std::int64_t>::min)();
    const auto extreme=scene({object(1,minimum),object(2,maximum)});
    const auto front=move(extreme,1,ObjectReorderOperation::Front);
    check(SUCCEEDED(front.code) && uniqueManagedOrders(front.candidate) && order(front.candidate)==std::vector<ObjectId>({2,1}),
        "front at int64 maximum compacts only the affected SL without overflow");
    const auto back=move(extreme,2,ObjectReorderOperation::Back);
    check(SUCCEEDED(back.code) && uniqueManagedOrders(back.candidate) && order(back.candidate)==std::vector<ObjectId>({2,1}),
        "back at int64 minimum compacts without underflow");
    auto before=scene({object(1,maximum)});auto incoming=before;incoming.objects.push_back(object(2,0));
    finalizeManagedOrders(before,incoming);
    check(uniqueManagedOrders(incoming) && order(incoming)==std::vector<ObjectId>({1,2}),"creation at an exhausted layer edge compacts and preserves incoming intent");
    auto full=scene({});for (ObjectId id=1;id<=stateLimits::objects;++id) full.objects.push_back(object(id,0));
    normalizeManagedOrders(full);
    check(uniqueManagedOrders(full) && full.objects.size()==4096,"the existing 4096-object limit normalizes without widening limits");
    const auto same=move(full,stateLimits::objects,ObjectReorderOperation::Front);
    check(SUCCEEDED(same.code) && same.changedIds.empty(),"a full layer does not renumber on an already-front action");
}
void subsceneDomains() {
    const auto inventory=SortingLayer::Inventory;
    auto state=scene({object(1,-10000,inventory),object(2,2000,inventory),
        object(10,-4096,inventory),object(11,1000,inventory),object(12,4000,inventory),
        object(20,3000,inventory),object(21,3200,inventory),object(30,3001,inventory),object(31,1001,inventory)});
    auto& root=find(state,1);
    root.basic.rectangle.reset();
    root.transform.leftClickAllowed=root.transform.rightClickAllowed=root.transform.dragAllowed=false;
    auto& backdrop=find(state,2);
    backdrop.transform.dragAllowed=false;
    backdrop.basic.rectangle=RectangleComponent{64,64,0,detail_scene::backdropOpacity,true};
    find(state,10).name=L"First";
    find(state,20).name=L"Second";
    find(state,12).transform.position=ObjectPosition::Topmost;
    state.links={{1,2},{1,10},{10,11},{10,12},{1,20},{20,21}};
    state.libraryMetadata=nlohmann::json{{"version",2},{"instances",nlohmann::json::array()},
        {detail_scene::metadataKey,{{"rootId",ObjectId{1}},{"backdropId",ObjectId{2}},
            {"contentIds",std::array<ObjectId,2>{10,20}}}}}.dump();
    check(SUCCEEDED(validateSceneContent(state)),"subscene order fixture is an admitted scene");

    const auto forward=move(state,11,ObjectReorderOperation::Forward);
    check(SUCCEEDED(forward.code) && forward.changedIds==std::set<ObjectId>({11,12}) &&
        find(forward.candidate,11).transform.loadOrder==4000 && find(forward.candidate,12).transform.loadOrder==1000,
        "a subscene step skips the backdrop, main scene and other subscenes in the same layer");
    const auto back=move(state,12,ObjectReorderOperation::Back);
    check(SUCCEEDED(back.code) && back.changedIds==std::set<ObjectId>{12} &&
        find(back.candidate,12).transform.loadOrder<find(back.candidate,10).transform.loadOrder,
        "sending a subscene object to the back still crosses content authored at a different Position");
    const auto main=move(state,31,ObjectReorderOperation::Forward);
    check(SUCCEEDED(main.code) && main.changedIds==std::set<ObjectId>({30,31}),
        "a main-scene step skips all subscene objects");
    const auto other=move(state,20,ObjectReorderOperation::Backward);
    check(SUCCEEDED(other.code) && other.changedIds.empty(),"the back of another subscene is a no-op");

    const std::array<ObjectId,2> mixed{11,2};
    const auto protectedMove=reorderObjects(state,mixed,ObjectReorderOperation::Back);
    check(protectedMove.code==E_ACCESSDENIED && protectedMove.candidate.objects.empty() &&
        move(state,1,ObjectReorderOperation::Front).code==E_ACCESSDENIED,
        "the shell and backdrop are fixed even in direct or mixed requests");

    find(state,2).transform.loadOrder=-4097;
    const auto exhausted=move(state,12,ObjectReorderOperation::Back);
    check(SUCCEEDED(exhausted.code) && uniqueManagedOrders(exhausted.candidate) &&
        exhausted.changedIds==std::set<ObjectId>({10,11,12}) &&
        find(exhausted.candidate,12).transform.loadOrder==-4096 &&
        find(exhausted.candidate,2).transform.loadOrder==-4097,
        "an exhausted gap reuses only this subscene's labels and leaves the backdrop fixed");
}
void rejections() {
    const auto state=scene({object(1,0),object(2,1024)});
    const std::array<ObjectId,2> duplicate{1,1};const auto repeated=reorderObjects(state,duplicate,ObjectReorderOperation::Front);
    check(FAILED(repeated.code) && repeated.candidate.objects.empty(),"duplicate targets reject atomically");
    check(FAILED(move(state,999,ObjectReorderOperation::Front).code),"missing targets reject");
    check(FAILED(move(state,1,static_cast<ObjectReorderOperation>(99)).code),"unknown operation rejects");
    const std::array assignments{ObjectOrderAssignment{{1,2},5}};const auto absolute=setObjectsOrdersInLayer(state,assignments);
    check(FAILED(absolute.code) && absolute.errorCode=="ORDER_MANAGED" && absolute.candidate.objects.empty(),"absolute OIL writes cannot bypass managed ordering");
    check(find(state,1).transform.loadOrder==0 && find(state,2).transform.loadOrder==1024,"rejected edits leave the caller's state unchanged");
}
}
int main() {
    legacyAndAllocation();fourMoves();groupsAndSelection();domainsAndBounds();subsceneDomains();rejections();
    std::cout<<checks<<" checks, "<<failures<<" failures\n";return failures?1:0;
}
