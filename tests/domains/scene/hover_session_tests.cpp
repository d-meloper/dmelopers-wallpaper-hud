#include "core/hover_session.hpp"
#include "native/domains/scene/item_tooltip_presentation.hpp"
#include "native/domains/scene/input_system.hpp"
#include <array>
#include <iostream>
#include <string_view>

namespace {
using namespace hud;
int checks{},failures{};
void check(bool value,std::string_view name) {
    ++checks;
    if (!value) { ++failures;std::cerr<<name<<'\n'; }
}
void sessionTransitions() {
    HoverSession session;
    std::vector<ObjectEvent> events;
    const auto sink=[&](ObjectEvent event) { events.push_back(event); };
    session.setPoint({20,30});session.update(std::nullopt,sink);
    check(events.empty() && session.point().has_value(),"empty target keeps a sampled point without an event");
    session.update(301,sink);
    for (unsigned i=0;i<1024;++i) { session.setPoint({20+double(i%4),30});session.update(301,sink); }
    check(events.size()==1 && events.front().type==ObjectEventType::HoverEnter,
        "same target from move or stationary re-evaluation never repeats enter");
    session.setContextMenuOpen(true,true);
    check(!session.clear(HoverClearReason::SurfaceChange,sink) && session.current()==301 && !session.point(),
        "popup capture/surface change preserves hover and clears only its stale point");
    session.requestResume();session.setContextMenuOpen(false);
    check(session.resumePending() && !session.clear(HoverClearReason::SurfaceChange,sink),
        "surface change between popup closing and cursor re-evaluation preserves hover");
    check(session.beginResume() && !session.beginResume(),"menu resume is consumed exactly once");
    session.setPoint({90,40});session.update(302,sink);
    check(events.size()==3 && events[1].id==301 && events[1].type==ObjectEventType::HoverLeave &&
        events[2].id==302 && events[2].type==ObjectEventType::HoverEnter,
        "resuming uses current physical target instead of restoring previous identity");
    session.setContextMenuOpen(true,true);session.requestResume();
    check(session.clear(HoverClearReason::Cancel,sink) && !session.current() && !session.resumePending() &&
        !session.contextMenuPreservesHover() && events.size()==4,
        "explicit cancellation terminates menu-preserved hover and pending resume");
    session.setContextMenuOpen(false);
    session.update(302,sink);session.setPoint({90,40});
    check(session.forget(302,sink) && events.back().id==302 && events.back().type==ObjectEventType::HoverLeave &&
        !session.point(),"source removal delivers leave before forgetting its identity");
    const auto count=events.size();
    check(!session.forget(302,sink) && !session.clear(HoverClearReason::Cancel,sink) && events.size()==count,
        "duplicate cleanup is idempotent");
    session.setPoint({90,40});session.update(std::nullopt,sink);session.update(401,sink);
    check(events.size()==count+1 && events.back().id==401,
        "new object beneath a stationary sampled point can enter from no previous target");
    session.reset();
    check(!session.current() && session.point().has_value() && !session.resumePending(),
        "scene reset clears identity while retaining the caller's re-evaluation point");
    session.setContextMenuOpen(true);
    session.requestResume(true);
    check(!session.beginResume(),"a fresh edit hover hit waits for the menu to close");
    session.setContextMenuOpen(false);
    check(session.beginResume() && !session.point() && !session.beginResume(),
        "edit hover requests one fresh hit without a preserved hover target");
    session.requestResume(true);
    session.reset();
    check(!session.beginResume(),"scene reset discards a pending edit hover hit");
}

void leaveRecheckDoesNotRearm() {
    InputSystem input;
    unsigned leaves=1,releases=0;
    for (unsigned turn=0;turn<16 && !releases;++turn) {
        if (!leaves) { ++releases;continue; }
        --leaves;
        input.clearHoverPoint();
        input.requestHoverRecheck();
        // A Win32 track request on a surface that no longer has mouse input
        // can post another leave before the queued button release.
        if (input.beginHoverResume()==HoverResume::Rearm) ++leaves;
    }
    check(releases==1 && !leaves && !input.hoverResumePending(),
        "the deferred hover refresh from a leave cannot postpone queued button input");

    input.setContextMenuOpen(true);
    input.requestHoverRecheck();
    input.requestHoverResume(true);
    input.requestHoverRecheck();
    check(!input.beginHoverResume(),"the popup keeps its pending hover refresh until it closes");
    input.setContextMenuOpen(false);
    check(input.beginHoverResume()==HoverResume::Rearm && !input.beginHoverResume(),
        "coalesced leaves retain one explicit request to restart tracking after the popup");
}

struct Fixture {
    static constexpr ObjectId source=113,alternate=907,display=2201,receiver=4403;
    std::vector<SceneObject> objects;
    ObjectGraph graph;
    std::map<ObjectId,std::size_t> indices;
    std::vector<std::size_t> starts;
    TransformMap world;
    HoverCallRuntime runtime;
    unsigned activations{},reentries{},releases{},retirements{};
    bool retain{};
    Fixture() {
        auto sender=SceneObject::create(source);
        sender.name=L"ordinary source";sender.object.hoverEnabled=true;
        sender.object.x=53;sender.object.y=72;sender.object.width=80;sender.object.height=30;
        sender.basic.hoverSend=HoverSendComponent{{display,receiver,999999}};
        auto other=sender;other.id=alternate;other.name=L"another ordinary source";
        auto output=SceneObject::create(display);
        output.object.active=false;output.basic.rectangle=RectangleComponent{};
        output.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::HoverDisplay,HoverDisplayMode::Fixed};
        auto plain=SceneObject::create(receiver);
        plain.basic.hoverReceive=HoverReceiveComponent{HoverReceiveKind::ReceiveOnly,HoverDisplayMode::Fixed};
        objects={sender,other,output,plain};reindex();
    }
    void reindex() {
        indices.clear();starts.clear();world.clear();
        for (std::size_t i=0;i<objects.size();++i) {
            indices.emplace(objects[i].id,i);starts.push_back(i);world.emplace(objects[i].id,objects[i].object);
            graph.add(objects[i].id);
        }
    }
    struct Adapter {
        Fixture& f;
        HoverReleaseResult release(ObjectId id,TransitionProfile) {
            ++f.releases;auto& object=f.objects[f.indices.at(id)];
            const auto saved=object.object;object.object.active=false;
            return {f.retain,f.retain?std::optional(saved):std::nullopt};
        }
        void activate(ObjectId id) { ++f.activations;f.objects[f.indices.at(id)].object.active=true; }
        void reenter(ObjectId,bool) { ++f.reentries; }
    };
    bool dispatch(ObjectEvent event,bool allowEnter=true,bool withWorld=true,std::optional<PresentedHoverItem> displayed={}) {
        Adapter adapter{*this};
        return runtime.dispatch(event,objects,graph,indices,starts,withWorld?&world:nullptr,allowEnter,adapter,displayed);
    }
};
void ordinaryReceivers() {
    Fixture f;HoverSession session;
    const auto sink=[&](ObjectEvent event) { f.dispatch(event); };
    session.update(Fixture::source,sink);
    for (unsigned i=0;i<1024;++i) session.update(Fixture::source,sink);
    check(f.activations==1 && f.reentries==1 && f.runtime.received().size()==2,
        "ordinary source delivers once to a display and receive-only object without Slot or name inference");
    const auto& context=f.runtime.received().at(Fixture::display);
    check(context.sourceId==Fixture::source && context.world.x==53 && context.width==80 && !context.slotItemName,
        "generic receiver records ordinary source geometry without inventing Slot text");
    auto bindings=f.runtime.bindings(f.objects,f.graph,f.indices,Screen{},&f.world);
    check(bindings.size()==1 && bindings.front().receiver==Fixture::display &&
        bindings.front().source==Fixture::source && bindings.front().mode==HoverDisplayMode::Fixed,
        "only display receivers create presentation bindings");
    const auto saved=f.objects[f.indices.at(Fixture::source)].object;
    f.world.erase(Fixture::source);f.indices.erase(Fixture::source);f.graph.remove(Fixture::source);
    check(f.dispatch({Fixture::source,ObjectEventType::HoverLeave},false,false) && f.runtime.received().empty() &&
        f.releases==1,"leave cleanup works after source deletion with no world and enter admission disabled");
    check(!f.dispatch({Fixture::source,ObjectEventType::HoverLeave},false,false) && f.releases==1,
        "repeated leave does not release retired receivers twice");
    check(saved.x==53,"hover routing does not mutate the sender's stored pose");
}
void retainedReentry() {
    Fixture f;f.retain=true;
    f.dispatch({Fixture::source,ObjectEventType::HoverEnter});
    f.dispatch({Fixture::source,ObjectEventType::HoverLeave});
    check(f.runtime.received().size()==1 && f.runtime.received().at(Fixture::display).releasePending &&
        f.runtime.received().at(Fixture::display).frozenWorld.has_value(),
        "exit retains only the display context while its presentation release runs");
    f.dispatch({Fixture::alternate,ObjectEventType::HoverEnter});
    const auto retired=[&](ObjectId) { ++f.retirements; };
    check(!f.runtime.retire(Fixture::display,false,retired) && f.retirements==0 &&
        f.runtime.received().at(Fixture::display).sourceId==Fixture::alternate &&
        !f.runtime.received().at(Fixture::display).releasePending &&
        !f.runtime.received().at(Fixture::display).frozenWorld,
        "completion from a previous exit cannot erase a fresh enter context");
    f.dispatch({Fixture::alternate,ObjectEventType::HoverLeave});
    check(f.runtime.retire(Fixture::display,false,retired) && f.retirements==1 && f.runtime.received().empty(),
        "current release completion drops its context exactly once");
    f.dispatch({Fixture::source,ObjectEventType::HoverEnter});
    check(f.runtime.retire(Fixture::display,true,retired) && f.retirements==2,
        "structural receiver retirement clears a live context without requiring an exit clip");
    f.runtime.clearReceived();check(f.runtime.received().empty(),"scene replacement releases every receiver context");
}
void admissionAndCycles() {
    Fixture f;
    f.objects[f.indices.at(Fixture::display)].basic.hoverReceive->mode=HoverDisplayMode::FollowHoveredX;
    f.graph.connect(Fixture::display,Fixture::source);
    f.dispatch({Fixture::source,ObjectEventType::HoverEnter});
    check(!f.runtime.received().contains(Fixture::display) && f.runtime.received().contains(Fixture::receiver),
        "following an ancestor source is rejected without blocking unrelated receive-only delivery");
    f.runtime.clearReceived();
    check(!f.dispatch({Fixture::alternate,ObjectEventType::HoverEnter},false) && f.runtime.received().empty(),
        "blocked enter cannot activate or retain receivers");
    f.objects[f.indices.at(Fixture::receiver)].disabledComponents.insert(ComponentType::HoverReceive);
    f.objects[f.indices.at(Fixture::display)].disabledComponents.insert(ComponentType::HoverReceive);
    check(!f.dispatch({Fixture::alternate,ObjectEventType::HoverEnter}) && f.runtime.received().empty(),
        "disabled receiver modules remain inert");
    check(!f.dispatch({Fixture::source,ObjectEventType::Click}),"click is not a hover receiver event");
}
void itemTooltipUsesPresentedScene() {
    constexpr ObjectId desktopSlot=11,detailSlot=12,itemId=13,desktopBubble=21,desktopText=22,detailBubble=23,detailText=24;
    constexpr ObjectId explicitBubble=25,explicitText=26;
    constexpr ObjectId detailRoot=40,backdrop=41,activeDetail=42,anotherDetail=43;
    Fixture f;
    const auto add=[&](SceneObject object) { f.objects.push_back(std::move(object)); };
    add(SceneObject::createSlot(desktopSlot));
    add(SceneObject::createSlot(detailSlot));
    auto item=SceneObject::createItem(itemId);
    item.custom.item->name=L"발표 자료";
    const ItemTooltipOptions saved{true,desktopBubble,desktopText,3.0,7.0,4.0};
    item.custom.item->tooltip=saved;
    add(std::move(item));
    for (const auto id:{desktopBubble,detailBubble,explicitBubble}) {
        auto shell=SceneObject::create(id);
        shell.object.active=false;shell.object.loadOrder=100;
        shell.basic.rectangle=RectangleComponent{};
        add(std::move(shell));
    }
    for (const auto id:{desktopText,detailText,explicitText}) {
        auto caption=SceneObject::create(id);
        caption.object.active=false;caption.object.loadOrder=-100;
        caption.basic.text=TextComponent{};
        add(std::move(caption));
    }
    for (const auto id:{detailRoot,backdrop,activeDetail,anotherDetail}) add(SceneObject::create(id));
    f.reindex();
    f.objects[f.indices.at(Fixture::source)].basic.hoverSend.reset();
    check(f.graph.connect(detailRoot,backdrop) && f.graph.connect(detailRoot,activeDetail) &&
        f.graph.connect(detailRoot,anotherDetail) && f.graph.connect(activeDetail,detailSlot) &&
        f.graph.connect(activeDetail,detailBubble) && f.graph.connect(detailBubble,detailText) &&
        f.graph.connect(desktopBubble,desktopText) && f.graph.connect(explicitBubble,explicitText) &&
        f.graph.connect(desktopSlot,itemId),"bind tooltip fixtures");
    const detail_scene::Registry details{detailRoot,backdrop,{activeDetail,anotherDetail}};
    const SlotPresentationView aliases{{{detailSlot,desktopSlot}}};
    const auto authored=[&](ObjectId anchor,ObjectId id)->std::optional<edit_mode::ItemTooltipTargets> {
        if (id!=itemId) return {};
        return detail_scene::contentAncestor(details,f.graph,anchor)?
            edit_mode::ItemTooltipTargets{detailBubble,detailText}:edit_mode::ItemTooltipTargets{desktopBubble,desktopText};
    };
    const auto read=[&](ObjectId surface,std::optional<ObjectId> active,const SlotPresentationView& slots) {
        return resolveItemTooltipForScene(presentedHoverItem(surface,f.objects,f.graph,f.indices,slots),
            details,f.graph,active,authored);
    };
    const auto root=read(itemId,{},SlotPresentationView{});
    check(root.anchor==desktopSlot && root.item==itemId && root.tooltip && root.tooltip->displayObjectId==desktopBubble,
        "hovering an owned Item resolves the displayed Slot as the root tooltip anchor");
    auto custom=presentedHoverItem(itemId,f.objects,f.graph,f.indices);
    custom.tooltip->displayObjectId=explicitBubble;custom.tooltip->textObjectId=explicitText;
    const auto explicitRoot=resolveItemTooltipForScene(custom,details,f.graph,{},authored);
    check(explicitRoot.tooltip && explicitRoot.tooltip->displayObjectId==explicitBubble &&
        explicitRoot.tooltip->textObjectId==explicitText,"the asset fallback preserves a valid explicit pair in the displayed scene");
    const auto detail=read(detailSlot,activeDetail,aliases);
    check(detail.anchor==detailSlot && detail.item==itemId && detail.tooltip &&
        detail.tooltip->displayObjectId==detailBubble && detail.tooltip->textObjectId==detailText &&
        detail.tooltip->offsetX==saved.offsetX && detail.tooltip->offsetY==saved.offsetY,
        "linked Item uses the visible detail Slot and authored detail pair while retaining saved offsets");
    check(!read(desktopSlot,activeDetail,aliases).tooltip && !read(detailSlot,anotherDetail,aliases).tooltip &&
        !read(detailSlot,{},aliases).tooltip,"the composition admits tooltips from only the active scene");
    check(f.dispatch({Fixture::source,ObjectEventType::HoverEnter},true,true,detail) &&
        f.runtime.received().contains(detailBubble) && f.runtime.received().contains(detailText) && !f.activations,
        "managed shell and caption are delivered without setting their stored Active flags");
    auto bindings=f.runtime.bindings(f.objects,f.graph,f.indices,Screen{{0,0,1280,720},96},&f.world);
    check(bindings.size()==2 && std::ranges::all_of(bindings,[&](const auto& binding) {
        return binding.source==detailSlot && binding.tooltipItem==itemId;
    }),"both bindings use the presentation anchor while hover events remain owned by the receiver");
    HoverCallBinding currentCaption{detailText,detailSlot};
    currentCaption.itemText=true;currentCaption.tooltipItem=itemId;
    auto previousCaption=currentCaption;previousCaption.receiver=desktopText;previousCaption.releasePending=true;
    const ItemTooltipPaintScope activePaint{0,2,&f.world.at(detailSlot),true,detailText};
    check(activePaint.admits(&currentCaption) && !activePaint.admits(&previousCaption),
        "a retained caption cannot paint inside a shell that now presents a different caption");
    SceneCache cache;
    cache.setDetailSceneDisplay({detailRoot,backdrop,activeDetail});
    cache.setHoverCallBindings(std::move(bindings));
    const auto world=cache.displayedWorld(f.objects,f.graph,Screen{{0,0,1280,720},96},0,false);
    check(world && world->at(detailBubble).active && world->at(detailText).active && !world->at(desktopBubble).active &&
        !cache.hoverDirectInputVisible(detailBubble) && !cache.hoverDirectInputVisible(detailText),
        "the alternate live pair displays and remains transparent to input even without saved references to it");
    check(f.objects[f.indices.at(itemId)].custom.item->tooltip==saved &&
        f.objects[f.indices.at(detailBubble)].object.loadOrder==100 && f.objects[f.indices.at(detailText)].object.loadOrder==-100,
        "composing the alternate pair keeps the stored Item binding and object order");
    f.graph.disconnect(desktopSlot,itemId);
    check(f.graph.connect(detailSlot,itemId),"move the Item to the active detail Slot");
    const auto moved=read(detailSlot,activeDetail,SlotPresentationView{});
    check(moved.item==itemId && moved.tooltip && moved.tooltip->displayObjectId==detailBubble &&
        !read(desktopSlot,{},SlotPresentationView{}).tooltip,
        "moving an Item clears the vacated Slot and keeps its destination tooltip");
    check(f.runtime.itemTooltipChanged(Fixture::source,f.objects,f.graph,f.indices,root),
        "a changed physical anchor refreshes the tooltip even with the same input receiver");
    check(f.dispatch({Fixture::source,ObjectEventType::HoverLeave},false,false) && f.runtime.received().empty(),
        "leaving the shared input receiver releases both tooltip parts");
}
void itemTooltipPaintOrder() {
    const auto row=[](ObjectId id,DetailPaintTier tier,std::int64_t order) {
        RenderItem item;
        item.id=id;item.detailTier=tier;item.loadOrder=order;
        return item;
    };
    std::array layers{
        row(6,itemTooltipPaintTier(true,false),-900),row(3,itemTooltipPaintTier(false,true),-901),
        row(7,itemTooltipPaintTier(true,true),-901),row(8,DetailPaintTier::Overlay,-902),
        row(5,DetailPaintTier::Content,999),row(2,itemTooltipPaintTier(false,false),-900),
        row(1,DetailPaintTier::Scene,999),row(4,DetailPaintTier::Backdrop,-999)
    };
    std::ranges::sort(layers,[](const auto& left,const auto& right) { return sortingLess(left,right); });
    for (std::size_t i=0;i<layers.size();++i)
        check(layers[i].id==i+1,"tooltip tier sorts shell and caption above the scene and below its next overlay");
}
void inputAdapter() {
    InputSystem input;std::vector<ObjectEvent> events;
    const auto sink=[&](ObjectEvent event) { events.push_back(event); };
    input.setHoverPoint({2,3});input.updateHover(55,sink);
    input.setContextMenuOpen(true,true);input.requestHoverResume();input.setContextMenuOpen(false);
    check(input.hoverResumePending() && input.beginHoverResume() && !input.hoverPoint(),
        "InputSystem exposes the single owned menu-resume session");
    check(input.forgetHover(55,sink) && events.size()==2 && !input.hoveredObject(),
        "InputSystem object removal forwards the same leave transition");
    std::set<ObjectId> excluded{91};InputExclusionView view=&excluded;
    check(view && view.contains(91) && !view->contains(92) && !InputExclusionView{},
        "borrowed exclusions retain legacy set/null query semantics");
}
}
int main() {
    sessionTransitions();leaveRecheckDoesNotRearm();ordinaryReceivers();retainedReentry();admissionAndCycles();inputAdapter();
    itemTooltipUsesPresentedScene();itemTooltipPaintOrder();
    std::cout<<(failures?"FAIL":"PASS")<<": common hover, receiver lifecycle, and scene tooltip composition\n";
    std::cout<<checks<<" checks, "<<failures<<" failures\n";
    return failures?1:0;
}
