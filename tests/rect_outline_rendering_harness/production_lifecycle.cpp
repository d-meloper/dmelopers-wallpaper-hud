#include "production_support.hpp"
#include "native/domains/animation/animation_loop_clip.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include "native/domains/rendering/rectangle.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include <set>

using namespace rect_production;
namespace {
SceneObject groupObject(std::uint64_t id) {
    auto object=SceneObject::create(id);object.custom.objectGroup.emplace();
    auto& group=*object.custom.objectGroup;group.countX=2;group.countY=1;
    group.cellWidth=50;group.cellHeight=50;group.templateId=900;
    group.cells[{0,0}]=901;group.cells[{1,0}]=902;
    object.basic.outline.emplace();object.basic.outline->enabled=true;object.basic.outline->resolved={0xa0d0ff,2};
    return object;
}
Object worldFor(const SceneObject& object,double x=160) {
    auto world=object.object;world.active=true;world.scale=1;world.x=x;world.y=200;world.rotation=0;return world;
}
RenderItem groupItem(const SceneObject& object,const Object& world) {
    const Screen screen{{0,0,640,400},96};
    const auto items=slotGroupOutlineItems(object,world,screen,object.basic.outline->resolved,{},1);
    check(items.size()==1,"live group producer emits exactly one Rect part1");
    if(items.size()!=1)throw E_UNEXPECTED;return items.front();
}
std::vector<PresentationVisual> views(RenderingSystem& renderer) {
    const auto value=renderer.presentationVisuals();return {value.begin(),value.end()};
}
std::size_t indexOf(const std::vector<PresentationVisual>& values,std::uint64_t id,unsigned part) {
    const auto it=std::find_if(values.begin(),values.end(),[&](const auto& v){return v.objectId==id && v.part==part;});
    if(it==values.end())throw E_UNEXPECTED;return it->index;
}
RectOutlinePaint paint(RenderingSystem& renderer,HWND window,std::uint64_t id,unsigned part) {
    const auto value=renderer.rectOutlinePaint(window,id,part);check(value.has_value(),"rendered Rect has a current published paint");
    if(!value)throw E_UNEXPECTED;return *value;
}
void scene(RenderingSystem& renderer,std::span<const RenderItem> body,unsigned marker=0xf0) {
    std::vector<RenderItem> all{background()};all.insert(all.end(),body.begin(),body.end());all.push_back(label(marker));
    hr(renderer.drawScene(all,{0,0,int(width),int(height)},96));
}
void factoryContracts() {
    auto object=groupObject(77);auto world=worldFor(object);const Screen screen{{0,0,640,400},96};
    const auto style=object.basic.outline->resolved;
    check(slotGroupOutlineItems(object,world,screen,style).size()==1,"authored group outline admission remains enabled");
    auto inactive=world;inactive.active=false;check(slotGroupOutlineItems(object,inactive,screen,style).empty(),"inactive group is omitted");
    auto missing=object;missing.custom.objectGroup->templateId=0;
    check(slotGroupOutlineItems(missing,world,screen,style).empty(),"group requires its template");
    missing=object;missing.custom.objectGroup->cells.clear();
    check(slotGroupOutlineItems(missing,world,screen,style).empty(),"group requires populated cells");
    missing=object;missing.disabledComponents.insert(ComponentType::ObjectGroup);
    check(slotGroupOutlineItems(missing,world,screen,style).empty(),"disabled group component is omitted");
    missing=object;missing.disabledComponents.insert(ComponentType::Outline);
    check(slotGroupOutlineItems(missing,world,screen,style).empty(),"authored disabled Outline remains omitted without override");
    check(slotGroupOutlineItems(object,world,screen,style,false).empty(),"explicit outline override false remains authoritative");
    auto signedGroup=object;signedGroup.custom.objectGroup->spaceX=-80;
    const auto signedBounds=objectGroupCellBounds(*signedGroup.custom.objectGroup);
    const auto signedItems=slotGroupOutlineItems(signedGroup,world,screen,style,{},1.5);
    check(signedBounds && signedItems.size()==1 && signedItems[0].rectMask &&
        signedItems[0].rectMask->unclippedLocalBounds==*signedBounds && signedItems[0].rectMask->stablePixelsPerLocalUnit==1.5,
        "signed cell ordering, unclipped bounds and explicit stable scale survive production factory");
}
void defaultNative(RenderingSystem& renderer,HWND window,rect_fixture::OwnedCapture& capture,
    const std::filesystem::path& referencePath,const std::filesystem::path& output,json& phases) {
    std::ifstream stream(referencePath,std::ios::binary);stream.exceptions(std::ios::failbit|std::ios::badbit);
    constexpr unsigned rw=1324,rh=824,pad=162;std::vector<std::uint8_t> bytes(std::size_t(rw)*rh*4);
    if(std::filesystem::file_size(referencePath)!=bytes.size())throw E_INVALIDARG;
    stream.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    const double cx=160.23,cy=200.41,ratio=.05,left=cx-25,top=cy-12.5;
    RenderItem actual{};actual.id=77;actual.part=1;actual.rectMask=RectMaskDescriptor{{-500,-250,500,250},1};
    actual.outline=OutlineStyle{0x60c0ff,32};actual.geometry.window={0,0,640,400};
    actual.geometry.left=left;actual.geometry.top=top;actual.geometry.right=cx+25;actual.geometry.bottom=cy+12.5;
    actual.geometry.rotation=23.5;actual.geometry.pivotPixels={cx,cy};
    auto swap=quad(80,image(rw,rh,bytes),swapOffset+left-pad*ratio,top-pad*ratio,rw*ratio,rh*ratio);
    auto surface=quad(81,image(rw,rh,bytes,true),surfaceOffset+left-pad*ratio,top-pad*ratio,rw*ratio,rh*ratio);
    for(auto* item:{&swap,&surface}){item->geometry.rotation=23.5;
        item->geometry.pivotPixels={cx+(item==&swap?swapOffset:surfaceOffset),cy};}
    const std::array<RenderItem,5> draw{background(),swap,surface,actual,label(0xf0)};
    hr(renderer.drawScene(draw,{0,0,int(width),int(height)},96));const auto observed=paint(renderer,window,77,1);
    const auto countersBefore=renderer.rectOutlineCounters();
    check(!observed.fullPixels && countersBefore.cpuReadbackBytes==0,"default production mode does not allocate or retain a full CPU readback");
    hr(DwmFlush());const bool current=capture.read(0xf0,width,height);check(current,"default observer-off strong frame is fresh");
    json a,b;if(current){a=compare(capture.pixels,0,swapOffset);b=compare(capture.pixels,0,surfaceOffset);
        check(a["wrongPixels"]==0 && b["wrongPixels"]==0,"default observer-off native Surface and original Swap preserve tolerance2");
        save(output/"default-off-strong.bgra",capture.pixels);}
    phases.push_back({{"phase","default-off-strong"},{"markerMatched",current},{"swap",a},{"surface",b},{"counters",counters(countersBefore)}});
    scene(renderer,{});check(renderer.rectOutlineCounters().liveSurfaces==0,"default strong scene removal releases its full backing");
}
void composedFeedback(RenderingSystem& renderer,HWND window,json& phases) {
    const Screen screen{{0,0,640,400},96};
    auto rectangle=SceneObject::create(177);rectangle.basic.rectangle=RectangleComponent{100,50,0x6080a0,.7,false};
    rectangle.object.width=100;rectangle.object.height=50;rectangle.basic.hoverFeedback.emplace();
    rectangle.basic.hoverFeedback->outlineStyle={0x80ff40,2};auto logical=worldFor(rectangle),display=logical;
    display.scale=1.5;display.rotation=13.25;
    std::vector<RenderItem> rectItems;std::vector<Geometry> placements;
    RenderingSystem::composeObject(rectangle,display,logical,screen,{},true,.6f,rectItems,placements,1,{},true);
    check(std::count_if(rectItems.begin(),rectItems.end(),[](const auto& item){return item.part==1 && bool(item.rectMask);})==1 &&
        std::count_if(rectItems.begin(),rectItems.end(),[](const auto& item){return item.part==5 && bool(item.image);})==1,
        "actual Rectangle feedback composition preserves its fill5 and adds one shared Rect1");
    for(const auto& item:rectItems)if(item.rectMask)
        check(item.rectMask->stablePixelsPerLocalUnit==1 && item.baseOpacity==1 && item.opacity==.6f,
            "feedback raster scale stays logical while display scale and one opacity factor remain presentation");
    auto text=SceneObject::create(178);text.basic.text.emplace();text.basic.text->content=L"HUD 한글";
    text.basic.text->fontSize=24;text.basic.text->width=160;text.basic.text->height=60;
    text.basic.text->sizeMode=TextSizeMode::Fixed;text.basic.text->outline={true,1.3,.8,0x40e040};
    text.object.width=160;text.object.height=60;text.basic.hoverFeedback.emplace();
    text.basic.hoverFeedback->outlineStyle={0xff8040,2};std::wstring warning;
    hr(prepareText(*text.basic.text,text.preparedText,warning));auto textWorld=worldFor(text,480);
    std::vector<RenderItem> textItems;
    RenderingSystem::composeObject(text,textWorld,textWorld,screen,{},false,1,textItems,placements,1,{},true);
    check(std::count_if(textItems.begin(),textItems.end(),[](const auto& item){return item.part==1 && bool(item.rectMask);})==1 &&
        std::count_if(textItems.begin(),textItems.end(),[](const auto& item){return item.part==8 && bool(item.text);})==1,
        "actual Text feedback composition preserves glyph8 and its glyph Outline while adding one shared Rect1");
    std::vector<RenderItem> all=rectItems;all.insert(all.end(),textItems.begin(),textItems.end());scene(renderer,all,0xf1);
    for(const auto& item:all)if(item.rectMask){const auto p=paint(renderer,window,item.id,item.part);
        check(p.raster->spec.mask==*item.rectMask && !p.fullPixels,"composed feedback publishes matching frame/ink source without dense CPU copy");}
    phases.push_back({{"phase","actual-Rectangle-Text-feedback"},{"rectItems",rectItems.size()},{"textItems",textItems.size()},
        {"counters",counters(renderer.rectOutlineCounters())}});scene(renderer,{});
}
void ownedRegion(const RenderItem& item,const RectOutlinePaint& value,HWND window) {
    ImageRegions regions;std::vector<PixelRect> runs;regions.append(item,{0,0,int(width),int(height)},96,runs,&value);
    check(!runs.empty(),"actual current GPU ink source produces native display regions");
    HRGN mask=CreateRectRgn(0,0,16,8);if(!mask)throw E_OUTOFMEMORY;
    for(const auto& run:runs){HRGN next=CreateRectRgn(run.left,run.top,run.right,run.bottom);if(!next){DeleteObject(mask);throw E_OUTOFMEMORY;}
        const auto merged=CombineRgn(mask,mask,next,RGN_OR);DeleteObject(next);if(merged==ERROR){DeleteObject(mask);throw E_FAIL;}}
    const auto& g=item.geometry;const int x=int(g.window.left+(g.left+g.right)/2),y=int(g.window.top+(g.top+g.bottom)/2);
    check(!PtInRegion(mask,x,y),"border-only native display region keeps the rectangle centre transparent");
    const auto accepted=SetWindowRgn(window,mask,FALSE);if(!accepted){DeleteObject(mask);throw HRESULT_FROM_WIN32(GetLastError());}
    HRGN observed=CreateRectRgn(0,0,0,0);if(!observed)throw E_OUTOFMEMORY;
    check(GetWindowRgn(window,observed)!=ERROR && !PtInRegion(observed,x,y),"own HWND consumes actual border-only HRGN without filling the centre");
    DeleteObject(observed);check(SetWindowRgn(window,nullptr,FALSE)!=0,"own HWND display clip is restored after isolated region check");
}
void heldPose(RenderingSystem& renderer,HWND window,rect_fixture::OwnedCapture& capture,const RenderItem& original,
    const std::filesystem::path& output,json& phases) {
    std::vector<RenderItem> draw{background(),original};
    const auto white=image(1,1,{255,255,255,255});
    for(unsigned bit=0;bit<8;++bit){auto value=quad(1000+bit,white,bit,0,1,4);value.opacity=1;value.baseOpacity=1;draw.push_back(value);}
    hr(renderer.drawScene(draw,{0,0,int(width),int(height)},96));const auto epoch=renderer.presentationEpoch();const auto all=views(renderer);
    std::vector<std::size_t> admitted;for(const auto& v:all)if(v.objectId==original.id || v.objectId>=1000)admitted.push_back(v.index);
    hr(renderer.preparePresentation(epoch,admitted));const auto before=renderer.rectOutlineCounters();const auto published=paint(renderer,window,original.id,1);
    hr(DwmFlush());check(capture.read(0xff,width,height),"held baseline marker is fresh");const auto baseline=capture.pixels;
    const auto primaryIndex=indexOf(all,original.id,1);const auto primary=std::find_if(all.begin(),all.end(),[&](const auto& v){return v.index==primaryIndex;})->baseTransform;
    const auto patch=[&](unsigned marker,bool offscreen){std::vector<PresentationUpdate> updates;
        for(const auto& v:all){if(v.objectId==original.id){auto matrix=primary;if(offscreen)matrix._31+=10000;
                updates.push_back({v.index,1,matrix});}
            else if(v.objectId>=1000 && v.objectId<1008)updates.push_back({v.index,(marker&(1u<<(v.objectId-1000)))?1.0f:0.0f,{}});}
        hr(renderer.updatePresentation(epoch,updates));hr(renderer.flushComposition());hr(DwmFlush());
        check(capture.read(marker,width,height),"held pose and marker change are observed from the same presentation batch");};
    patch(0xfe,true);unsigned colored{};for(unsigned y=16;y<height;++y)for(unsigned x=0;x<width;++x)
        colored+=capture.pixels[(std::size_t(y)*width+x)*4]!=0 || capture.pixels[(std::size_t(y)*width+x)*4+1]!=0 || capture.pixels[(std::size_t(y)*width+x)*4+2]!=0;
    check(colored==0,"offscreen held native pose leaves no old outline ghost");save(output/"held-offscreen.bgra",capture.pixels);
    patch(0xfc,false);unsigned wrong{};for(unsigned y=16;y<height;++y)for(unsigned x=0;x<width;++x)for(unsigned c=0;c<3;++c)
        wrong+=capture.pixels[(std::size_t(y)*width+x)*4+c]!=baseline[(std::size_t(y)*width+x)*4+c];
    check(wrong==0,"held reentry restores the same native pixels without old pose state");
    const auto after=renderer.rectOutlineCounters();check(samePreparation(before,after) &&
        paint(renderer,window,original.id,1).frameGeneration==published.frameGeneration,"held offscreen/reentry prepares or uploads no new raster");
    save(output/"held-reentry.bgra",capture.pixels);phases.push_back({{"phase","held-offscreen-reentry"},{"ghostPixels",colored},
        {"reentryDifferentBgrBytes",wrong},{"before",counters(before)},{"after",counters(after)}});scene(renderer,{});
}
void run(HWND window,const std::filesystem::path& output,const std::filesystem::path& reference) {
    factoryContracts();json phases=json::array();RenderingSystem renderer;std::uint64_t previousDevice{},previousLoop{};
    for(unsigned cycle=0;cycle<2;++cycle){
        hr(renderer.initialize(window));auto capture=std::make_unique<rect_fixture::OwnedCapture>(window);
        if(!cycle){defaultNative(renderer,window,*capture,reference,output,phases);composedFeedback(renderer,window,phases);}
        auto object=groupObject(77);auto world=worldFor(object);auto primary=groupItem(object,world);
        auto alias=primary;alias.id=78;alias.part=17;alias.geometry.left+=320;alias.geometry.right+=320;alias.geometry.pivotPixels.x+=320;
        std::array<RenderItem,2> both{primary,alias};scene(renderer,both);
        const auto first=paint(renderer,window,77,1),other=paint(renderer,window,78,17);const auto initial=renderer.rectOutlineCounters();
        check(first.frameGeneration==other.frameGeneration && first.auxGeneration==other.auxGeneration && initial.liveSurfaces==1,
            "primary1 and linked alias17 share one immutable FullSpec output counted once");
        check(!first.fullPixels && initial.cpuReadbackBytes==0 && initial.childVisuals==0,"normal default mode has no dense readback and no compact native patches");
        check(!previousDevice || previousDevice!=first.deviceGeneration,"actual renderer reinitialization changes Rect device generation");previousDevice=first.deviceGeneration;
        const auto epoch=renderer.presentationEpoch();const auto all=views(renderer);std::vector<std::size_t> indices;
        for(const auto& v:all)if(v.objectId==77 || v.objectId==78)indices.push_back(v.index);hr(renderer.preparePresentation(epoch,indices));
        const auto beforePatch=renderer.rectOutlineCounters();std::vector<PresentationUpdate> updates;
        for(const auto& v:all)if(v.objectId==77 || v.objectId==78){auto matrix=v.baseTransform;matrix._31+=.37f;matrix._32-=.23f;updates.push_back({v.index,.5f,matrix});}
        hr(renderer.updatePresentation(epoch,updates));check(samePreparation(beforePatch,renderer.rectOutlineCounters()),"native parent pose/opacity update bakes or uploads no raster");
        hr(DwmFlush());const auto clock=renderer.opacityLoopClock();check(clock.has_value(),"production renderer provides native opacity clock");
        if(!clock)throw E_UNEXPECTED;check(!previousLoop || previousLoop!=clock->rendererGeneration,"native clock generation changes at device recreation");previousLoop=clock->rendererGeneration;
        AnimationEffect effect;effect.kind=AnimationEffectKind::Opacity;effect.from=.25;effect.to=.75;effect.transition={Ease::Linear,0,120};
        AnimationClip authored;authored.effects.push_back(effect);const auto clip=prepareOpacityLoopClip(authored);if(!clip)throw E_UNEXPECTED;
        const auto primaryIndex=indexOf(all,77,1);const LoopNativeToken token{{"rect-production",cycle+1,77,1,1},clock->rendererGeneration,1};
        hr(renderer.bindOpacityLoop(epoch,primaryIndex,token,*clip,0,*clock,.5f));check(renderer.opacityLoopBindings().size()==1,"one Rect container owns one native opacity lease");
        const auto nativePaint=paint(renderer,window,77,1);const auto beforeFailure=renderer.rectOutlineCounters();auto invalid=primary;invalid.rectMask->stablePixelsPerLocalUnit=0;
        const std::array<RenderItem,2> invalidBody{invalid,alias};std::vector<RenderItem> invalidScene{background(),invalid,alias,label(0xf2)};
        const auto rejected=renderer.drawScene(invalidScene,{0,0,int(width),int(height)},96);
        check(rejected==E_INVALIDARG && renderer.presentationEpoch()==epoch && renderer.opacityLoopBindings().size()==1 &&
            renderer.opacityLoopBindings().front().token()==token,"failed bounded Rect preflight preserves old native binding and epoch");
        const auto afterFailure=paint(renderer,window,77,1);
        check(afterFailure.frameGeneration==nativePaint.frameGeneration && afterFailure.auxGeneration==nativePaint.auxGeneration &&
            afterFailure.raster->spec==nativePaint.raster->spec && samePreparation(beforeFailure,renderer.rectOutlineCounters()),
            "failed candidate leaves the old frame, FullSpec and ink generation consistent without preparation side effects");
        check(renderer.updatePresentation(epoch,updates)==S_FALSE,"CPU opacity patch refuses a native-owned lease");
        hr(renderer.clearOpacityLoop(epoch,primaryIndex,token,.5f));check(renderer.opacityLoopBindings().empty(),"pause/takeover removes native binding before CPU ownership resumes");
        check(renderer.updatePresentation(epoch,updates)==S_OK,"paused native lease admits the current CPU presentation batch");auto resumed=token;resumed.preparationGeneration=2;
        check(renderer.bindOpacityLoop(epoch,primaryIndex,resumed,*clip,60,*clock,.5f)==S_OK,"resume binds the current native lease");
        check(renderer.opacityLoopBindings().size()==1 && renderer.clearOpacityLoop(epoch,primaryIndex,token,.5f)==S_FALSE,
            "resume uses one current preparation token and rejects the old token");
        scene(renderer,both);check(renderer.opacityLoopBindings().empty() && renderer.updatePresentation(epoch,updates)==S_FALSE,
            "valid scene sync revokes the old native lease and old presentation epoch");
        const auto oldAlias=paint(renderer,window,78,17);auto largerObject=object;largerObject.custom.objectGroup->countX=4;
        auto larger=groupItem(largerObject,world);const std::array<RenderItem,2> changed{larger,alias};const auto beforeExtent=renderer.rectOutlineCounters();
        scene(renderer,changed);const auto changedPrimary=paint(renderer,window,77,1),heldAlias=paint(renderer,window,78,17);
        check(changedPrimary.frameGeneration!=oldAlias.frameGeneration && heldAlias.frameGeneration==oldAlias.frameGeneration &&
            changedPrimary.auxGeneration==oldAlias.auxGeneration,"different full extent prepares a new output, reuses its aux recipe and preserves the active alias");
        check(renderer.rectOutlineCounters().fullBakes==beforeExtent.fullBakes+1,"real extent change prepares exactly one new full output");
        auto recolored=larger;recolored.outline->color=0x40ff80;const std::array<RenderItem,2> styled{recolored,alias};scene(renderer,styled);
        check(paint(renderer,window,77,1).frameGeneration!=changedPrimary.frameGeneration &&
            paint(renderer,window,78,17).frameGeneration==heldAlias.frameGeneration,"style COW does not mutate an alias's old output");
        scene(renderer,std::span(&alias,1));check(!renderer.rectOutlinePaint(window,77,1) && renderer.rectOutlinePaint(window,78,17).has_value(),"deleting the primary keeps the alias and removes stale lookup");
        scene(renderer,{});check(renderer.rectOutlineCounters().liveSurfaces==0 && renderer.rectOutlineCounters().childVisuals==0 &&
            renderer.opacityLoopBindings().empty(),"last owner/scene removal clears native output, patches and execution leases");
        if(!cycle){
            scene(renderer,std::span(&primary,1));const auto p=paint(renderer,window,77,1);ownedRegion(primary,p,window);
            heldPose(renderer,window,*capture,primary,output,phases);
            auto solid=primary;solid.rectMask.reset();solid.outline.reset();solid.image=image(1,1,{40,120,220,255});
            auto expected=solid;expected.id=81;expected.part=5;expected.geometry.left+=320;expected.geometry.right+=320;expected.geometry.pivotPixels.x+=320;
            scene(renderer,std::span(&primary,1));const std::array<RenderItem,2> switched{solid,expected};scene(renderer,switched,0xfb);
            hr(DwmFlush());check(capture->read(0xfb,width,height),"source-kind switch produces a fresh native frame");const auto imageResult=compare(capture->pixels,0,320);
            check(imageResult["wrongPixels"]==0 && !renderer.rectOutlinePaint(window,77,1),"Rect-to-image resets static domain transform/clip and releases Rect paint");
            scene(renderer,std::span(&primary,1));check(renderer.rectOutlinePaint(window,77,1).has_value(),"image-to-Rect restores one full-output source");scene(renderer,{});
        }
        phases.push_back({{"phase","device-cycle"},{"cycle",cycle},{"initial",counters(initial)},
            {"afterExtent",counters(renderer.rectOutlineCounters())},{"deviceGeneration",first.deviceGeneration},{"loopGeneration",clock->rendererGeneration},
            {"failedPrepareHresult",std::int64_t(rejected)}});
        capture.reset();renderer.forgetWindow(window);check(renderer.presentationVisuals().empty(),"host retirement clears logical presentation registry");
    }
    report(output/"production-lifecycle-result.json",{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},
        {"fullReadbackDefault",false},{"phases",phases},{"scope","actual public composition/renderer/owned HRGN/native leases; renderer reinitialize, not physical OS device-loss injection; no full Probe/Hotbar/input-event automation"}});
}
}
int wmain(int argc,wchar_t** argv){if(argc!=3)return 2;const std::filesystem::path reference=argv[2];
    return program(2,argv,L"owned production Rect lifetime",[&](HWND window,const auto& output){run(window,output,reference);});}
