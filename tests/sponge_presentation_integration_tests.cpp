#include <windows.h>
#include <objbase.h>
#include <d2d1_1helper.h>
#include "native/domains/assets/asset_library.hpp"
#include "native/profile_transaction.hpp"
#include "native/domains/persistence/state_core.hpp"
#include "native/image_assets.hpp"
#include "native/domains/scene/child_size.hpp"
#include "native/domains/scene/detail_scene_state.hpp"
#include "native/domains/rendering/scene_presentation.hpp"
#include "native/domains/scene/hover_call_runtime.hpp"
#include "native/domains/rendering/text_scene.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

namespace {
using namespace hud;
using Json=nlohmann::json;
using Path=std::filesystem::path;
using Clock=ScenePresentation::Clock;
Json report={{"scope","Actual Git Sponge source imported through the native library; component/presentation/hidden DComp fixture, not WndProc or normal-app input verification"},
    {"checks",Json::array()},{"operations",Json::array()},{"frames",Json::array()},{"benchmarks",Json::array()}};
Path reportRoot;
void check(bool value,const char* message) {
    report["checks"].push_back({{"passed",value},{"message",message}});
    if (!value) throw std::runtime_error(message);
}
void succeeded(HRESULT code,const char* message) {
    if (FAILED(code)) {std::cerr<<message<<" HRESULT="<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';throw code;}
}
void writeReport() {
    if (reportRoot.empty()) return;
    std::ofstream output(profile_detail::ioPath(reportRoot/L"result.json"),std::ios::binary|std::ios::trunc);
    output<<report.dump(2)<<'\n';
}
Json readJson(const Path& path) {
    std::ifstream input(profile_detail::ioPath(path),std::ios::binary);
    if (!input) throw std::runtime_error("read actual source manifest");
    return Json::parse(input);
}
Json sourceHashes(const Path& root,const Json& manifest) {
    Json hashes=Json::object();
    hashes["manifest.json"]=profile_detail::hash(root/L"manifest.json");
    for (const auto& script:manifest.at("scripts")) {
        const auto relative=script.at("path").get<std::string>();
        hashes[relative]=profile_detail::hash(root/profile_detail::path(relative));
    }
    for (const auto& resource:manifest.at("resources")) {
        const auto relative=resource.at("path").get<std::string>();
        hashes[relative]=profile_detail::hash(root/profile_detail::path(relative));
    }
    return hashes;
}
struct Host {
    HWND window{};
    Host() {
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",
            L"HUD isolated Sponge component fixture",WS_POPUP,0,0,1920,1080,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        check(window!=nullptr,"create one hidden native DComp fixture host");
    }
    ~Host() {if(window)DestroyWindow(window);}
};
struct Requests {
    std::uint64_t text{},childSize{},geometry{},compositions{};
    Json json() const {return {{"textPreparationRequests",text},{"childSizeAdmissionRequests",childSize},
        {"geometryQueries",geometry},{"objectCompositions",compositions}};}
};

void run(const Path& source,const Path& isolated) {
    const auto manifest=readJson(source/L"manifest.json");
    const auto originalHashes=sourceHashes(source,manifest);
    report["source"]={{"directory",profile_detail::utf8(source.wstring())},{"assetId",manifest.at("assetId")},
        {"devRevision",manifest.at("devRevision")},{"logicalHash",manifest.at("hash")},{"files",originalHashes}};
    LibraryManager library(isolated/L"profile");
    ProbeState scene;initializeSceneIdentity(scene);
    const auto command=[&](Json request) {
        auto result=library.execute(request,scene,{});
        report["operations"].push_back({{"request",request},{"hresult",static_cast<std::int32_t>(result.code)},
            {"status",result.status},{"diagnostics",result.diagnostics},{"conflicts",result.conflicts},
            {"hasScene",result.scene.has_value()},{"candidateObjects",result.scene?result.scene->objects.size():0}});
        succeeded(result.code,"native source import/open failed");
        if(result.scene){scene=std::move(*result.scene);++scene.generation;}
    };
    command({{"action","asset.importSource"},{"path",profile_detail::utf8(source.wstring())}});
    command({{"action","asset.openForEditing"},{"id",manifest.at("assetId")},{"decision","discard"}});
    const auto authoredOrder=manifest.at("objectOrder").get<std::vector<ObjectId>>();
    const std::set<ObjectId> authoredIds(authoredOrder.begin(),authoredOrder.end());
    check(!authoredIds.empty() && authoredIds.size()==authoredOrder.size(),
        "actual Sponge manifest declares a nonempty unique stable-ID set");
    report["source"]["authoredObjectCount"]=authoredIds.size();
    const auto metadata=Json::parse(scene.libraryMetadata);
    const auto detailScenes=detail_scene::readRegistry(metadata);
    const std::set<ObjectId> sceneStructure{detailScenes.root,detailScenes.backdrop};
    check(sceneStructure.size()==2 && !sceneStructure.contains(0),
        "native Sponge materialization has a distinct detail scene root and backdrop");
    check(scene.objects.size()==authoredIds.size()+sceneStructure.size(),
        "native source loader produced the authored Sponge objects and detail scene structure");
    succeeded(resolveObjectOutlines(scene),"resolve actual Sponge scalar outline styles");
    const auto mapping=metadata.at("instances").at(0).at("elements");
    check(mapping.is_object() && mapping.size()==authoredIds.size(),
        "native Sponge instance mapping has exactly the authored stable-ID set size");
    std::set<ObjectId> nativeIds,mappedIds;
    for (const auto& object:scene.objects) nativeIds.insert(object.id);
    check(nativeIds.size()==scene.objects.size(),"native Sponge scene object identities are unique");
    bool exactMapping=true;
    for (const auto stable:authoredIds) {
        const auto key=std::to_string(stable);
        if (!mapping.contains(key)) {exactMapping=false;continue;}
        exactMapping=mappedIds.insert(mapping.at(key).get<ObjectId>()).second && exactMapping;
    }
    for (const auto id:sceneStructure) exactMapping=mappedIds.insert(id).second && exactMapping;
    check(exactMapping && mappedIds==nativeIds,
        "native imported objects exactly match the authored stable ID mapping and generated detail scene structure");
    const auto runtime=[&](ObjectId stable){return mapping.at(std::to_string(stable)).get<ObjectId>();};
    const auto bubble=runtime(63),caption=runtime(64),shortSlot=runtime(47),shortItem=runtime(48),longSlot=runtime(55),longItem=runtime(56);
    const auto authored=[&](ObjectId stable) -> const SavedObject& {
        const auto id=runtime(stable);
        const auto found=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& object){return object.id==id;});
        check(found!=scene.objects.end(),"native Sponge instance preserves each authored stable identity");
        return *found;
    };
    const auto& hotbar=authored(45);
    check(hotbar.custom.objectGroup && hotbar.custom.objectGroup->hoverLayout &&
        hotbar.custom.objectGroup->hoverLayout->radius==2 && hotbar.custom.objectGroup->hoverLayout->extraSpacing==0,
        "native Sponge import keeps only the existing neighbor radius and spacing on its group");
    const TransitionProfile expectedHover{Ease::Out,0,120};
    for (const auto stable:std::array<ObjectId,9>{44,47,49,51,53,55,57,59,61}) {
        const auto& slot=authored(stable);
        check(slot.custom.slot && slot.basic.hoverFeedback && slot.componentEnabled(ComponentType::HoverFeedback),
            "each actual Sponge hotbar Slot owns its enabled mouse-emphasis component");
        const auto& feedback=*slot.basic.hoverFeedback;
        check(feedback.scaleEnabled && feedback.scale==1.25 && feedback.enter==expectedHover && feedback.exit==expectedHover,
            "native Sponge import transfers the effective legacy row scale and transition to each Slot");
        check(!feedback.outlineEnabled,"mouse-emphasis unification does not enable a Sponge outline");
        check(slot.basic.hoverSend && slot.basic.hoverSend->targetIds==std::vector<ObjectId>{runtime(1)},
            "native stable-ID remapping preserves each existing Sponge hover receiver link");
    }
    report["slotHoverLayout"]={{"groupStableId",45},{"slotCount",9},{"radius",2},{"extraSpacing",0},
        {"scale",1.25},{"transitionMs",120},{"outlineEnabled",false}};
    std::vector<SceneObject> objects;objects.reserve(scene.objects.size());
    ObjectGraph graph;
    std::map<ObjectId,std::size_t> indices;
    std::map<std::wstring,std::shared_ptr<const DecodedImage>> images;
    Requests requests;
    unsigned imageObjects{},textObjects{};
    for (const auto& saved:scene.objects) {
        auto object=restoreObject(saved);
        check(graph.add(object.id),"native source object identity is unique");
        indices.emplace(object.id,objects.size());
        if(object.basic.image && !object.basic.image->path.empty()) {
            auto& image=images[object.basic.image->path];
            if(!image)image=readImageAsset(Path(object.basic.image->path),{});
            check(bool(image),"native image resource decode succeeded");
            object.basic.image->image=image;++imageObjects;
        }
        if(object.basic.text) {
            std::wstring error;++requests.text;
            succeeded(prepareObjectText(object,error,false),"prepare actual source text/font");++textObjects;
        }
        objects.push_back(std::move(object));
    }
    for(const auto& link:scene.links)check(graph.connect(link.parent,link.child),"native source hierarchy is valid");
    check(resolveChildSizes(objects,graph),"settle source ChildSize after native text preparation");
    auto& bubbleObject=objects[indices.at(bubble)];auto& captionObject=objects[indices.at(caption)];
    check(bubbleObject.basic.childSize && bubbleObject.basic.childSize->childId==caption,
        "actual bubble ChildSize points to the actual caption");
    check(captionObject.basic.text && captionObject.basic.text->sizeMode==TextSizeMode::Automatic,
        "actual caption uses automatic text measurement");
    bubbleObject.basic.animation.emplace();bubbleObject.basic.animation->show={};
    bubbleObject.basic.animation->release={Ease::Linear,0,500};
    captionObject.basic.animation.emplace();captionObject.basic.animation->show={};captionObject.basic.animation->release={};
    const auto savedCaption=*captionObject.basic.text;
    std::vector<std::pair<double,double>> savedSizes;
    for(const auto& object:objects)savedSizes.emplace_back(object.object.width,object.object.height);
    const auto originalScene=contentSceneProjection(scene);
    const Screen screen{{0,0,1920,1080},96};
    SceneCache cache;ScenePresentation presentation;HoverCallRuntime highlights;
    std::shared_ptr<const PreparedText> activeLayout;
    std::shared_ptr<const TransformMap> world;
    auto now=Clock::now();
    const std::map<ObjectId,std::size_t> noPending;
    const auto synchronize=[&](Clock::time_point time) {
        world=cache.displayedWorld(objects,graph,screen);check(bool(world),"resolve actual scene display transforms");
        ++requests.geometry;cache.geometries(objects,graph,screen);
        presentation.synchronize(objects,graph,cache,*world,noPending,time);
    };
    const auto bindName=[&](ObjectId slot,ObjectId item,Clock::time_point time) {
        bubbleObject.object.active=captionObject.object.active=true;
        cache.invalidateObject(bubble);cache.invalidateObject(caption);
        world=cache.displayedWorld(objects,graph,screen);check(bool(world),"resolve actual hovered Slot");
        const auto& slotObject=objects[indices.at(slot)];const auto& itemObject=objects[indices.at(item)];
        check(itemObject.custom.item && !itemObject.custom.item->name.empty(),"actual source Item has a hover name");
        HoverCallContext context{slot,world->at(slot),slotObject.object.width,slotObject.object.height,itemObject.custom.item->name};
        highlights.receive(bubble,context);highlights.receive(caption,context);
        auto text=*captionObject.basic.text;text.content=*context.slotItemName;
        ++requests.text;activeLayout=highlights.hoverTextLayout(caption,text,text.width,text.height,false);
        check(bool(activeLayout),"native measured layout prepared from actual Item name");
        auto parentBinding=highlights.binding(bubble,context,HoverDisplayMode::Fixed);
        auto childBinding=highlights.binding(caption,context,HoverDisplayMode::Fixed);childBinding.textLayout=activeLayout;
        cache.setHoverCallBindings({parentBinding,childBinding});++requests.childSize;
        presentation.cancelRelease(bubble,time,true);presentation.cancelRelease(caption,time,true);
        synchronize(time);
        const auto* parent=cache.hoverPresentationObject(bubble);const auto* child=cache.hoverPresentationObject(caption);
        check(parent && child && child->preparedText==activeLayout,"runtime text projection is shared with scene geometry");
        check(parent->object.width==activeLayout->width+bubbleObject.basic.childSize->widthOffset &&
            parent->object.height==activeLayout->height+bubbleObject.basic.childSize->heightOffset,
            "actual bubble ChildSize uses the received text's measured local DIP size");
        presentation.clearChanges();
    };
    bindName(shortSlot,shortItem,now);
    const auto shortWidth=cache.hoverPresentationObject(bubble)->object.width;
    const auto shortContent=activeLayout->value.content;
    Host host;Renderer renderer;
    succeeded(renderer.initialize(host.window),"initialize hardware renderer for actual Sponge resources");
    report["runtime"]={{"objects",objects.size()},{"links",scene.links.size()},{"imageObjects",imageObjects},
        {"uniqueImages",images.size()},{"textObjects",textObjects},{"gpu",profile_detail::utf8(renderer.description())},
        {"parentStableId",63},{"captionStableId",64},{"captionRelease","Off"},{"parentReleaseMs",500},{"parentDelayMs",0}};
    std::vector<RenderItem> frame;
    std::vector<Geometry> placements;
    const auto compose=[&] {
        frame.clear();placements.clear();
        const auto& geometry=cache.geometries(objects,graph,screen);++requests.geometry;
        const auto& order=presentation.order(objects,*world,cache.orderRevision());
        const auto& slotPresentation=SlotPresentationSystem::resolve(objects,graph);
        for(const auto index:order) {
            if(!presentation.present(index))continue;
            const auto& sourceObject=objects[index];
            if(sourceObject.item() && activeItemSlot(objects,graph,indices,sourceObject.id))continue;
            const auto* projected=cache.hoverPresentationObject(sourceObject.id);
            const auto& object=projected?*projected:sourceObject;
            const auto display=presentation.transform(index,world->at(object.id));
            ++requests.compositions;
            RenderingSystem::composeObject(object,display,world->at(object.id),screen,geometry[index],
                presentation.transformed(index),presentation.opacity(index),frame,placements);
            if(!object.slot() || !object.componentEnabled(ComponentType::Slot))continue;
            const auto alias=slotPresentation.sourceSlot(object.id);const auto contentSlot=alias.value_or(object.id);
            const auto owned=activeSlotItem(objects,graph,indices,contentSlot);if(!owned)continue;
            const auto itemIndex=indices.at(*owned);if(!presentation.present(itemIndex))continue;
            const auto& item=objects[itemIndex];const auto factor=slotPresentation.itemScale(object.id);
            auto itemDisplay=presentation.transform(itemIndex,world->at(item.id));
            if(alias)itemDisplay=linkedItemSurfaceDisplay(display,world->at(contentSlot),
                presentation.localTransform(itemIndex,world->at(item.id)),factor);
            else itemDisplay.scale*=factor;
            const auto first=frame.size();++requests.compositions;
            RenderingSystem::composeObject(item,itemDisplay,itemDisplay,screen,{},true,
                presentation.opacity(index)*presentation.localOpacity(itemIndex),frame,placements,factor);
            for(auto at=first;at<frame.size();++at) {
                frame[at].sortingLayer=object.object.sortingLayer;frame[at].loadOrder=object.object.loadOrder;
                if(alias){frame[at].id=object.id;frame[at].part+=linkedSlotAliasPart;}
            }
        }
        std::stable_sort(frame.begin(),frame.end(),[](const auto& a,const auto& b){return sortingLess(a,b);});
    };
    std::vector<std::size_t> visualIndices;
    std::vector<PresentationUpdate> patches;
    std::vector<std::size_t> patchOwners;
    std::uint64_t epoch{};
    const auto admit=[&] {
        compose();const RenderLayer layer{host.window,frame,screen.pixels};
        succeeded(renderer.drawLayers(std::span(&layer,1),96),"submit actual Sponge resource compositions");
        epoch=renderer.presentationEpoch();visualIndices.clear();patches.clear();patchOwners.clear();
        for(const auto& visual:renderer.presentationVisuals())if(visual.objectId==bubble || visual.objectId==caption) {
            visualIndices.push_back(visual.index);patches.push_back({visual.index,1,{}});patchOwners.push_back(indices.at(visual.objectId));
        }
        check(visualIndices.size()>=2,"actual bubble image and caption text have retained DComp visuals");
        check(renderer.preparePresentation(epoch,visualIndices)==S_OK,"admit actual Sponge parent and caption visuals");
        presentation.clearChanges();
    };
    const auto patch=[&] {
        for(std::size_t i=0;i<patches.size();++i)patches[i].opacity=presentation.opacity(patchOwners[i]);
        check(renderer.updatePresentation(epoch,patches)==S_OK,"submit retained actual Sponge alpha patches");
    };
    const auto release=[&](Clock::time_point time) {
        check(presentation.beginRelease(bubble,bubbleObject.basic.animation->release,time),"begin parent-only 500ms release");
        check(presentation.beginRelease(caption,captionObject.basic.animation->release,time),"child Off is held by parent release");
        const auto frozenParent=presentation.transform(indices.at(bubble),world->at(bubble));
        const auto frozenChild=presentation.transform(indices.at(caption),world->at(caption));
        highlights.hold(bubble,frozenParent);highlights.hold(caption,frozenChild);
        auto parentBinding=highlights.binding(bubble,highlights.received().at(bubble),HoverDisplayMode::Fixed);
        auto childBinding=highlights.binding(caption,highlights.received().at(caption),HoverDisplayMode::Fixed);
        childBinding.textLayout=activeLayout;cache.setHoverCallBindings({parentBinding,childBinding});++requests.childSize;
        synchronize(time);
        check(world->at(bubble).scale==frozenParent.scale && world->at(caption).scale==frozenChild.scale &&
            std::abs(world->at(caption).x-frozenChild.x)<1e-9 && std::abs(world->at(caption).y-frozenChild.y)<1e-9,
            "frozen runtime text geometry applies neither parent scale nor resize pivot twice");
        check(!presentation.inputEnabled(indices.at(bubble)) && !presentation.inputEnabled(indices.at(caption)),
            "parent exit blocks input throughout the retained caption subtree");
        presentation.clearChanges();
    };
    // Independent renderer goals exercise the retained transform path on the
    // real parent image and caption resources. These samples are unpaced,
    // rather than an oracle copied from Presentation's animation matrices.
    const auto checkScaleSubmissions=[&] {
        compose();const auto fullFrame=frame;auto scaleFrame=frame;
        scaleFrame.erase(std::remove_if(scaleFrame.begin(),scaleFrame.end(),[&](const auto& item) {
            return item.id==bubble || item.id==caption;
        }),scaleFrame.end());
        std::vector<Geometry> scalePlacements;
        const auto parent=world->at(bubble);
        constexpr float initialScale=0.2f;
        for (const auto id:{bubble,caption}) {
            const auto index=indices.at(id);const auto* projected=cache.hoverPresentationObject(id);
            const auto& object=projected?*projected:objects[index];const auto logical=world->at(id);
            auto display=logical;
            display.x=parent.x+(logical.x-parent.x)*initialScale;
            display.y=parent.y+(logical.y-parent.y)*initialScale;display.scale*=initialScale;
            ++requests.compositions;
            const auto snapTarget=RenderingSystem::pixelSnapTarget(object,logical,screen);
            RenderingSystem::composeObject(object,display,logical,screen,{},true,1,scaleFrame,scalePlacements,1,snapTarget);
        }
        const auto findPart=[](const auto& items,ObjectId id,unsigned part) {
            return std::find_if(items.begin(),items.end(),[&](const auto& item) {return item.id==id && item.part==part;});
        };
        const auto image=findPart(scaleFrame,bubble,0),text=findPart(scaleFrame,caption,8);
        const auto fullImage=findPart(fullFrame,bubble,0),fullText=findPart(fullFrame,caption,8);
        check(image!=scaleFrame.end() && text!=scaleFrame.end() && fullImage!=fullFrame.end() && fullText!=fullFrame.end(),
            "actual parent image and caption exist in the independent 20 percent admission");
        check(image->image==fullImage->image && image->outlineRasterScale.x==fullImage->outlineRasterScale.x &&
            image->outlineRasterScale.y==fullImage->outlineRasterScale.y && text->text==activeLayout &&
            text->textRasterScale==fullText->textRasterScale,
            "20 percent admission retains the logical parent raster scale and shared full-resolution PreparedText");
        std::stable_sort(scaleFrame.begin(),scaleFrame.end(),[](const auto& a,const auto& b){return sortingLess(a,b);});
        const RenderLayer layer{host.window,scaleFrame,screen.pixels};
        succeeded(renderer.drawLayers(std::span(&layer,1),96),"admit actual Sponge image and text at 20 percent size");
        const auto scaleEpoch=renderer.presentationEpoch();
        std::vector<PresentationVisual> bases;std::vector<std::size_t> admitted;
        for (const auto& visual:renderer.presentationVisuals()) if(visual.objectId==bubble || visual.objectId==caption) {
            bases.push_back(visual);admitted.push_back(visual.index);
        }
        check(std::any_of(bases.begin(),bases.end(),[&](const auto& visual){return visual.objectId==bubble;}) &&
            std::any_of(bases.begin(),bases.end(),[&](const auto& visual){return visual.objectId==caption;}),
            "independent scale admission includes both parent and caption retained visuals");
        check(renderer.preparePresentation(scaleEpoch,admitted)==S_OK,"prepare actual parent and caption scale/opacity deltas");
        const auto counters=renderer.presentationCounters();const auto gpu=renderer.resourceCounts();
        const auto uploads=renderer.submissions(),draws=renderer.bitmapDrawCalls();
        const auto componentRequests=requests.json();const auto layout=cache.layoutRevision(),bounds=cache.aggregateUpdates();
        const auto point=screen.toPixels({parent.x,parent.y},parent.monitorId);
        const auto pivot=D2D1::Point2F(float(point.x-screen.pixels.left),float(point.y-screen.pixels.top));
        const std::array<float,3> goals{0.2f,0.5f,1.0f};float previousAlpha=1;
        std::vector<PresentationUpdate> finalUpdates;
        for (std::size_t sample=0;sample<goals.size();++sample) {
            std::vector<PresentationUpdate> updates;updates.reserve(bases.size());
            const auto transform=D2D1::Matrix3x2F::Scale(goals[sample]/initialScale,goals[sample]/initialScale,pivot);
            for (const auto& visual:bases) {
                const auto& base=visual.baseTransform;
                const auto matrix=D2D1::Matrix3x2F(base._11,base._12,base._21,base._22,base._31,base._32)*transform;
                updates.push_back({visual.index,previousAlpha,matrix});
            }
            const auto beforeMatrix=renderer.presentationCounters().visualUpdates;
            check(renderer.updatePresentation(scaleEpoch,updates)==S_OK,"submit independent parent/caption scale matrices");
            check(renderer.presentationCounters().visualUpdates-beforeMatrix==(sample?bases.size():0),
                "scale-only deltas change every retained parent/caption visual independently of opacity");
            for(auto& update:updates)update.opacity=goals[sample];
            const auto beforeAlpha=renderer.presentationCounters().visualUpdates;
            check(renderer.updatePresentation(scaleEpoch,updates)==S_OK,"submit opacity on the same retained scale matrices");
            check(renderer.presentationCounters().visualUpdates-beforeAlpha==bases.size(),
                "opacity-only deltas reach every parent/caption visual");
            const auto unchanged=renderer.presentationCounters().visualUpdates;
            check(renderer.updatePresentation(scaleEpoch,updates)==S_OK &&
                renderer.presentationCounters().visualUpdates==unchanged,"identical scale/opacity deltas submit no visual changes");
            const auto views=renderer.presentationVisuals();
            for(const auto& base:bases)check(std::abs(views[base.index].opacity-base.baseOpacity*goals[sample])<0.00001f,
                "retained renderer reports each parent/caption opacity once");
            report["scaleFrames"].push_back({{"sampleTimeMs",sample*100},{"scale",goals[sample]},
                {"parentAndCaptionVisuals",bases.size()},{"independentUnpacedGoals",true}});
            if (sample+1==goals.size())finalUpdates=updates;
            previousAlpha=goals[sample];
        }
        const auto after=renderer.presentationCounters();const auto afterGpu=renderer.resourceCounts();
        check(after.fullSubmissions==counters.fullSubmissions && after.registryRebuilds==counters.registryRebuilds &&
            after.effectCreations==counters.effectCreations && renderer.submissions()==uploads && renderer.bitmapDrawCalls()==draws &&
            gpu.imageAssets==afterGpu.imageAssets && gpu.swapchains==afterGpu.swapchains && gpu.atlasPages==afterGpu.atlasPages &&
            gpu.decodedBytes==afterGpu.decodedBytes,"20/50/100 percent scale and opacity deltas create no GPU resources or raster work");
        check(requests.json()==componentRequests && cache.layoutRevision()==layout && cache.aggregateUpdates()==bounds &&
            cache.hoverPresentationObject(caption)->preparedText==activeLayout,
            "scale delta interval performs no text preparation, ChildSize, geometry or composition work");
        report["scaleDeltaScope"]={{"durationMs",200},{"samples",3},{"pixelReadback",false},
            {"screenCapture",false},{"rendererTransformAndOpacityConsumption",true}};
        // Compare the endpoint submitted through retained matrices with a fresh
        // canonical full-size draw, including the image's pixel alignment.
        const RenderLayer settled{host.window,fullFrame,screen.pixels};
        succeeded(renderer.drawLayers(std::span(&settled,1),96),"draw independent canonical 100 percent settle frame");
        const auto settledVisuals=renderer.presentationVisuals();
        for(std::size_t i=0;i<bases.size();++i) {
            const auto found=std::find_if(settledVisuals.begin(),settledVisuals.end(),[&](const auto& visual) {
                return visual.objectId==bases[i].objectId && visual.part==bases[i].part;
            });
            check(found!=settledVisuals.end() && finalUpdates[i].transform.has_value(),"canonical settle retains each actual parent/caption visual");
            const auto& cached=*finalUpdates[i].transform;const auto& fresh=found->baseTransform;
            report["settleFrames"].push_back({{"objectId",bases[i].objectId},{"part",bases[i].part},
                {"cachedMinusFreshX",cached._31-fresh._31},{"cachedMinusFreshY",cached._32-fresh._32}});
            check(std::abs(cached._11-fresh._11)<0.00001f && std::abs(cached._12-fresh._12)<0.00001f &&
                std::abs(cached._21-fresh._21)<0.00001f && std::abs(cached._22-fresh._22)<0.00001f &&
                std::abs(cached._31-fresh._31)<0.002f && std::abs(cached._32-fresh._32)<0.002f,
                "retained scale endpoint equals fresh full-size placement for both parent image and caption");
        }
    };
    checkScaleSubmissions();
    admit();release(now);
    const auto beforeRequests=requests.json();const auto beforeLayout=cache.layoutRevision(),beforeBounds=cache.aggregateUpdates();
    const auto beforeRenderer=renderer.presentationCounters();
    const auto beforeUploads=renderer.submissions(),beforeDraws=renderer.bitmapDrawCalls();
    presentation.resetCounters();
    for(unsigned tick=1;tick<=15;++tick) {
        const auto time=now+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(tick)/60));
        presentation.advance(time);patch();
        report["frames"].push_back({{"tick",tick},{"timelineFps",60},{"parentOpacity",presentation.opacity(indices.at(bubble))},
            {"captionOpacity",presentation.opacity(indices.at(caption))},{"requests",requests.json()}});
        check(cache.hoverPresentationObject(caption)->preparedText==activeLayout &&
            cache.hoverPresentationObject(bubble)->object.width==shortWidth,"fade retains the last caption and bubble width");
        presentation.clearChanges();
    }
    check(std::abs(presentation.opacity(indices.at(bubble))-0.5f)<0.00001f &&
        std::abs(presentation.opacity(indices.at(caption))-0.5f)<0.00001f,"parent-only half fade gives caption the same 0.5 alpha");
    check(requests.json()==beforeRequests && cache.layoutRevision()==beforeLayout && cache.aggregateUpdates()==beforeBounds,
        "steady actual-Sponge fade requests no text preparation, ChildSize or geometry work after admission");
    const auto afterRenderer=renderer.presentationCounters();
    check(afterRenderer.fullSubmissions==beforeRenderer.fullSubmissions &&
        afterRenderer.registryRebuilds==beforeRenderer.registryRebuilds && afterRenderer.effectCreations==beforeRenderer.effectCreations &&
        renderer.submissions()==beforeUploads && renderer.bitmapDrawCalls()==beforeDraws,
        "actual-Sponge fade reuses the admitted renderer resources and registry");
    const std::weak_ptr<const PreparedText> oldText=activeLayout;
    const auto reenter=now+std::chrono::milliseconds(250);
    bindName(longSlot,longItem,reenter);
    const auto longWidth=cache.hoverPresentationObject(bubble)->object.width;
    check(activeLayout->value.content!=shortContent && longWidth>shortWidth,"same-time reentry replaces actual Item name and ChildSize width");
    check(presentation.opacity(indices.at(bubble))==1 && presentation.opacity(indices.at(caption))==1 &&
        !presentation.hasRetainedPresentation(),"same-time reentry cancels parent and caption holds without alpha squaring");
    admit();check(oldText.expired(),"reentry releases the superseded runtime caption layout");
    now+=std::chrono::seconds(1);release(now);
    presentation.advance(now+std::chrono::milliseconds(500));patch();
    check(!presentation.present(indices.at(bubble)) && !presentation.present(indices.at(caption)) &&
        !presentation.hasRetainedPresentation(),"parent completion retires the whole caption presentation subtree");
    const std::weak_ptr<const PreparedText> completedText=activeLayout;
    highlights.forget(bubble);highlights.forget(caption);cache.setHoverCallBindings({});activeLayout.reset();frame.clear();
    check(completedText.expired(),"completed release drops hover, geometry projection and frame PreparedText references");
    check(*captionObject.basic.text==savedCaption,"hover names did not overwrite the saved Text component");
    for(std::size_t i=0;i<objects.size();++i)check(objects[i].object.width==savedSizes[i].first &&
        objects[i].object.height==savedSizes[i].second,"hover sizing did not overwrite a saved object size");
    check(contentSceneProjection(scene)==originalScene,"runtime component operations did not alter imported saved scene data");

    // Matched component/backend submission workload on the native-imported
    // source. A fixed 60fps fade timeline is submitted unpaced; this is not an
    // application FPS, WndProc or GPU completion-latency measurement.
    for(unsigned repetition=1;repetition<=5;++repetition) {
        now+=std::chrono::seconds(1);bindName(longSlot,longItem,now);admit();
        release(now);
        const auto fullStarted=Clock::now();
        for(unsigned tick=1;tick<=30;++tick) {
            presentation.advance(now+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(tick)/60)));
            for(auto& item:frame)if(item.id==bubble || item.id==caption)
                item.opacity=item.baseOpacity.value_or(1.0f)*presentation.opacity(indices.at(item.id));
            const RenderLayer layer{host.window,frame,screen.pixels};
            succeeded(renderer.drawLayers(std::span(&layer,1),96),"actual-Sponge full-submission benchmark");
            presentation.clearChanges();
        }
        const auto fullMs=std::chrono::duration<double,std::milli>(Clock::now()-fullStarted).count();
        now+=std::chrono::seconds(1);bindName(longSlot,longItem,now);admit();release(now);
        const auto patchBefore=renderer.presentationCounters();const auto patchRequests=requests.json();
        const auto patchLayout=cache.layoutRevision(),patchBounds=cache.aggregateUpdates();
        const auto patchUploads=renderer.submissions(),patchDraws=renderer.bitmapDrawCalls();
        const auto patchStarted=Clock::now();
        for(unsigned tick=1;tick<=30;++tick) {
            presentation.advance(now+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(double(tick)/60)));
            for(std::size_t i=0;i<patches.size();++i)patches[i].opacity=presentation.opacity(patchOwners[i]);
            if(renderer.updatePresentation(epoch,patches)!=S_OK)throw std::runtime_error("actual-Sponge delta benchmark rejected");
            presentation.clearChanges();
        }
        const auto patchMs=std::chrono::duration<double,std::milli>(Clock::now()-patchStarted).count();
        const auto patchAfter=renderer.presentationCounters();
        check(requests.json()==patchRequests && patchAfter.registryRebuilds==patchBefore.registryRebuilds &&
            patchAfter.fullSubmissions==patchBefore.fullSubmissions && patchAfter.effectCreations==patchBefore.effectCreations &&
            cache.layoutRevision()==patchLayout && cache.aggregateUpdates()==patchBounds &&
            renderer.submissions()==patchUploads && renderer.bitmapDrawCalls()==patchDraws,
            "actual-Sponge benchmark has no post-admission component or renderer rebuild work");
        const Json row={{"repetition",repetition},{"objects",objects.size()},{"affectedObjects",2},{"affectedVisuals",patches.size()},
            {"frames",30},{"timelineFps",60},{"durationMs",500},{"unpacedSubmissionBenchmark",true},
            {"fullMilliseconds",fullMs},{"patchMilliseconds",patchMs},{"postAdmissionRequests",{
                {"text",requests.text-patchRequests.at("textPreparationRequests").get<std::uint64_t>()},
                {"childSize",requests.childSize-patchRequests.at("childSizeAdmissionRequests").get<std::uint64_t>()},
                {"geometry",requests.geometry-patchRequests.at("geometryQueries").get<std::uint64_t>()}}},
            {"layoutRevisionDelta",cache.layoutRevision()-patchLayout},{"aggregateBoundsUpdates",cache.aggregateUpdates()-patchBounds},
            {"patchRegistryRebuilds",patchAfter.registryRebuilds-patchBefore.registryRebuilds},
            {"patchEffectCreations",patchAfter.effectCreations-patchBefore.effectCreations},
            {"patchBitmapUploads",renderer.submissions()-patchUploads},{"patchBitmapDraws",renderer.bitmapDrawCalls()-patchDraws}};
        report["benchmarks"].push_back(row);std::cout<<"SPONGE_COMPONENT_BENCHMARK "<<row.dump()<<'\n';
    }
    report["requests"]=requests.json();report["engineCounters"]={{"trackVisits",presentation.counters().trackVisits},
        {"composedVisits",presentation.counters().composedVisits},{"storageGrowths",presentation.counters().storageGrowths},
        {"hierarchyRebuilds",presentation.counters().hierarchyRebuilds}};
    check(sourceHashes(source,manifest)==originalHashes,"actual Git source scripts and resources remain byte-identical");
    report["passed"]=true;
}
}

int wmain(int argc,wchar_t** argv) {
    const auto initialized=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(initialized))return 2;
    struct Com {~Com(){CoUninitialize();}} com;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        check(argc==3,"pass actual source directory and fresh isolated output root");
        const auto source=std::filesystem::canonical(Path(argv[1]));
        const auto isolated=std::filesystem::absolute(Path(argv[2])).lexically_normal();
        auto repository=source;for(unsigned i=0;i<5;++i)repository=repository.parent_path();
        check(source.filename()==L"r1.dev.40" && source.parent_path().parent_path().filename()==L"sponge-hud",
            "fixture reads the actual fixed-head Sponge source");
        check((profile_detail::within(repository/L".cache",isolated) || profile_detail::within(repository/L"out",isolated)) &&
            isolated!=repository/L".cache" && isolated!=repository/L"out" && !std::filesystem::exists(isolated),
            "fixture output is a fresh isolated descendant of the real Unicode workspace");
        std::filesystem::create_directories(profile_detail::ioPath(isolated));reportRoot=isolated;
        run(source,isolated);writeReport();std::cout<<"PASS: actual Sponge source, inherited fade, ChildSize, lifetime and retained renderer integration\n";return 0;
    } catch(HRESULT code) {report["passed"]=false;report["hresult"]=static_cast<std::int32_t>(code);}
      catch(const std::exception& error) {report["passed"]=false;report["error"]=error.what();}
      catch(const std::wstring& error) {report["passed"]=false;report["error"]=profile_detail::utf8(error);}
      catch(...) {report["passed"]=false;report["error"]="unexpected native component fixture failure";}
    writeReport();std::cerr<<"FAIL: "<<report.dump()<<'\n';return 1;
}
