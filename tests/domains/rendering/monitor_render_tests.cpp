#include "native/domains/rendering/renderer.hpp"
#include "native/domains/rendering/image_regions.hpp"
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace { std::atomic<std::uint64_t> cppAllocations{}; }
void* operator new(std::size_t size) {
    if (auto* value=std::malloc(size?size:1)) {++cppAllocations;return value;}
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) {return ::operator new(size);}
void operator delete(void* value) noexcept {std::free(value);}
void operator delete[](void* value) noexcept {std::free(value);}
void operator delete(void* value,std::size_t) noexcept {std::free(value);}
void operator delete[](void* value,std::size_t) noexcept {std::free(value);}

namespace {
void require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void succeeded(HRESULT code,const char* message) {
    if (FAILED(code)) {
        std::cerr<<message<<": HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';
        throw std::runtime_error(message);
    }
}
struct Host {
    HWND window{};
    explicit Host(const wchar_t* title) {
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",title,
            WS_POPUP,0,0,512,384,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(window!=nullptr,"hidden composition host creation failed");
    }
    ~Host() { if (window) DestroyWindow(window); }
};
std::shared_ptr<const hud::DecodedImage> bitmap() {
    auto result=std::make_shared<hud::DecodedImage>();
    result->width=result->height=16; result->stride=64; result->pixels.resize(16*16*4);
    for (unsigned y=1;y<15;++y) for (unsigned x=1;x<15;++x) {
        auto* pixel=result->pixels.data()+y*result->stride+x*4;
        pixel[0]=0x77; pixel[1]=0xaa; pixel[2]=0x33; pixel[3]=255;
    }
    return result;
}

void checkMergedStaticImageRegions() {
    using namespace hud;
    const auto owned=[](HRGN handle) {
        return std::unique_ptr<std::remove_pointer_t<HRGN>,decltype(&DeleteObject)>(handle,DeleteObject);
    };
    std::vector<PixelRect> fixed;
    for (int y=-5;y<5;++y) {
        fixed.insert(fixed.end(),{{29,y,36,y+1},{0,y,11,y+1},{6,y,15,y+1},{15,y,20,y+1},
            {20,y,20,y+1},{30,y,32,y+1}});
    }
    const std::array changing{PixelRect{8,-7,12,7}};
    CachedImageRegions cache;
    const auto compare=[&](std::span<const PixelRect> moving) {
        const auto expected=owned(ImageRegions::create(fixed));
        const auto added=owned(ImageRegions::create(moving));
        const auto actual=owned(cache.create(fixed,moving));
        const auto difference=owned(CreateRectRgn(0,0,0,0));
        require(expected && added && actual && difference,"image regions were created");
        require(CombineRgn(expected.get(),expected.get(),added.get(),RGN_OR)!=ERROR &&
            CombineRgn(difference.get(),expected.get(),actual.get(),RGN_XOR)==NULLREGION,
            "merged static and changing image regions have identical coverage");
        require(PtInRegion(actual.get(),15,0) && !PtInRegion(actual.get(),20,0) &&
            !PtInRegion(actual.get(),27,0) && PtInRegion(actual.get(),29,0),
            "row merging preserves touching edges, empty runs and transparent gaps");
    };
    compare({});
    compare(changing); // Only the changing region is rebuilt.
    fixed.push_back({12,-1,4,1});
    compare(changing); // Mixed winding remains on the original polygon path.

    const std::vector<PixelRect> empty(40,{3,0,3,10});
    const auto emptyRegion=owned(cache.create(empty,{}));
    RECT bounds{};
    require(emptyRegion && GetRgnBox(emptyRegion.get(),&bounds)==NULLREGION,
        "compacting only empty rectangles still produces an empty region");
}

void checkSlotHighlightRasterReuse() {
    using namespace hud;
    Host host(L"HUD isolated slot highlight raster");
    Renderer renderer;
    succeeded(renderer.initialize(host.window),"initialize isolated slot highlight renderer");

    auto skin=std::make_shared<DecodedImage>();
    skin->width=242;skin->height=240;skin->stride=skin->width*4;
    skin->pixels.resize(skin->stride*skin->height,255);
    const auto highlight=std::make_shared<DecodedImage>(*skin);
    const PixelRect bounds{0,0,512,384};
    const auto body=[&](std::uint64_t id,double left,double width,double height,double borderScale) {
        RenderItem item{};
        item.id=id;
        item.image=skin;
        item.geometry.window=bounds;
        item.geometry.left=left;item.geometry.right=left+width;
        item.geometry.top=100;item.geometry.bottom=100+height;
        item.outlineRasterScale={width/skin->width,height/skin->height};
        item.shadowRasterScale=borderScale;
        item.nineSlice={true,120,119,120,119,1,ImageNineSliceBorderMode::FitShorterAxis};
        return item;
    };
    std::array items{body(1,50,242*.37*.85,240*.37*.85,.37*.85),
        body(2,200,360*.37,356*.37,.37),RenderItem{}};
    const auto draw=[&](const RenderItem* source) {
        if (source) {
            items[2]=*source;
            items[2].id=3;items[2].part=slotHoverImagePart;items[2].image=highlight;
        }
        const auto before=renderer.submissions();
        succeeded(renderer.drawScene(std::span(items).first(source?3:2),bounds,96),"draw slot highlight size fixture");
        return renderer.submissions()-before;
    };
    require(draw(nullptr)==2,"visible Slot bodies upload their distinct rasters");
    require(draw(&items[0])==1 && draw(&items[1])==1,"each first-use highlight uploads exactly once");
    require(draw(&items[0])==0,"returning from the standalone Slot reuses the warmed row highlight");
    require(draw(&items[1])==0,"returning from the row reuses the warmed standalone highlight");
    require(draw(nullptr)==0 && draw(&items[0])==0,"crossing an empty gap retains the warmed row highlight");
}

void checkClosedDetailRasterReuse() {
    using namespace hud;
    Host host(L"HUD isolated closed detail raster");
    Renderer renderer;
    succeeded(renderer.initialize(host.window),"initialize isolated detail raster renderer");
    const Screen canvas{{0,0,512,384},96};
    RenderItem image{};
    image.id=1;
    image.image=bitmap();
    image.geometry=*pixelGeometry(30,40,94,104,canvas);
    image.outline=OutlineStyle{0xffffff,2};
    image.detailSceneOwned=true;
    auto shadow=image;
    shadow.part=imageShadowPart;
    shadow.shadow.enabled=true;
    shadow.shadow.opacity=1;
    shadow.shadow.blur=2;
    shadow.shadowRasterScale=1;
    const std::array items{shadow,image};
    using Context=RenderingSystem::DetailRasterReuseContext;
    const auto draw=[&](std::uint64_t detail,std::optional<Context> context,bool transition) {
        renderer.setSceneRasterContext(std::nullopt,{context?context->epoch:1,detail},context,transition);
        const auto before=renderer.submissions();
        const auto paint=detail==1?std::span<const RenderItem>(items):std::span<const RenderItem>{};
        succeeded(renderer.drawScene(paint,canvas.pixels,96),"draw isolated detail raster fixture");
        return renderer.submissions()-before;
    };
    const Context accepted{1,10,true};
    require(draw(1,accepted,true)==2,"cold entry bakes the outlined image and shadow");
    require(draw(0,accepted,true)==0 && draw(0,accepted,false)==0 && draw(1,accepted,true)==0,
        "returning to the root and repainting keeps the same detail rasters available in edit mode");
    require(draw(0,accepted,true)==0 && draw(2,accepted,true)==0 && draw(1,accepted,true)==2,
        "opening another detail expires the last closed detail");
    const Context changed{1,11,true};
    require(draw(0,accepted,true)==0 && draw(0,changed,false)==0 && draw(1,changed,true)==2,
        "a different accepted generation expires the last closed detail");
    require(draw(0,changed,true)==0 && draw(0,std::nullopt,false)==0 && draw(1,changed,true)==2,
        "a transient presentation cannot preserve closed detail rasters");
}
}

int main(int argc,char** argv) {
    using namespace hud;
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) { std::cerr<<"FAIL: renderer test COM initialization failed\n"; return 1; }
    struct Com { ~Com() { CoUninitialize(); } } lifetime;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        bool benchmark=false;
        unsigned objectCount=256,affected=32,frames=100,repetitions=5;
        for (int i=1;i<argc;++i) {
            const std::string_view argument(argv[i]);
            if (argument=="--presentation-benchmark") {benchmark=true;continue;}
            unsigned* value=argument=="--object-count"?&objectCount:argument=="--affected-count"?&affected:
                argument=="--frames"?&frames:argument=="--repetitions"?&repetitions:nullptr;
            require(value && ++i<argc,"invalid benchmark argument");
            const std::string_view number(argv[i]);
            const auto parsed=std::from_chars(number.data(),number.data()+number.size(),*value);
            require(parsed.ec==std::errc{} && parsed.ptr==number.data()+number.size(),"invalid benchmark number");
        }
        require(objectCount>=2 && objectCount<=4096 && affected>0 && affected<=objectCount &&
            frames>0 && frames<=10000 && repetitions>0 && repetitions<=20,"benchmark limits exceeded");
        Host normal(L"HUD isolated monitor render A"),topmost(L"HUD isolated monitor render B");
        DiagnosticsStore diagnostics;
        Renderer renderer(&diagnostics);
        succeeded(renderer.initialize(normal.window),"hardware GPU/DirectComposition initialization failed");
        const auto shared=bitmap();
        constexpr double commonDpi=144;
        const Screen canvas{{0,0,512,384},commonDpi};
        std::array<RenderItem,2> items{};
        for (unsigned index=0;index<items.size();++index) {
            auto& item=items[index]; item.id=index+1; item.image=shared;
            item.outline=OutlineStyle{0xffffff,2};
            item.outlineRasterScale=index?Point{1.75,1.75}:Point{1.25,1.25};
        }
        const auto place=[&](unsigned step) {
            const double offset=step*.25;
            for (unsigned index=0;index<items.size();++index) {
                auto& item=items[index];
                const double x=index?220.25-offset:80.25+offset;
                const double y=index?180.125+offset:80.125+offset*.5;
                const auto geometry=pixelGeometry(x,y,x+shared->width*item.outlineRasterScale.x,
                    y+shared->height*item.outlineRasterScale.y,canvas);
                require(geometry.has_value(),"monitor render fixture geometry is invalid"); item.geometry=*geometry;
            }
        };
        place(0);
        const std::array<RenderLayer,2> layers{{
            {normal.window,std::span(items.data(),1),canvas.pixels},
            {topmost.window,std::span(items.data()+1,1),canvas.pixels}
        }};
        succeeded(renderer.drawLayers(layers,commonDpi),"initial mixed-DPI outline submission failed");
        const auto resources=renderer.resourceCounts();
        require(resources.d3dDevices==1 && resources.imageAssets==1 && resources.swapchains==0 && resources.atlasPages==0,
            "raster-only placements did not share one decoded image without uploading its source");
        const auto uploads=renderer.submissions(),draws=renderer.bitmapDrawCalls(),commits=renderer.compositionCommits();
        require(uploads==2 && draws==2,"initial draw did not prepare exactly two canonical outline rasters");
        const auto before=diagnostics.snapshot();
        const auto snappedPositions=[&] {
            std::array<std::array<int,2>,2> result{};
            for (unsigned index=0;index<items.size();++index) {
                const auto& g=items[index].geometry;
                const auto x=g.window.left+g.left*commonDpi/96;
                const auto y=g.window.top+g.top*commonDpi/96;
                result[index]={static_cast<int>(std::floor(x+0.5)),static_cast<int>(std::floor(y+0.5))};
            }
            return result;
        };
        auto previousPositions=snappedPositions();
        unsigned effectiveMoves{};
        for (unsigned step=1;step<=100;++step) {
            place(step);
            const auto positions=snappedPositions();
            if (positions!=previousPositions) ++effectiveMoves;
            previousPositions=positions;
            succeeded(renderer.drawLayers(layers,commonDpi),"cached mixed-DPI placement movement failed");
        }
        const auto after=diagnostics.snapshot();
        const auto movedResources=renderer.resourceCounts();
        require(renderer.submissions()==uploads && renderer.bitmapDrawCalls()==draws,
            "position-only movement regenerated bitmap pixels or cached outline surfaces");
        require(effectiveMoves>0 && effectiveMoves<100 && renderer.compositionCommits()==commits+effectiveMoves,
            "pixel-aligned position changes did not produce exactly one compositor commit each");
        require(movedResources.d3dDevices==resources.d3dDevices && movedResources.imageAssets==resources.imageAssets &&
            movedResources.swapchains==resources.swapchains && movedResources.atlasPages==resources.atlasPages &&
            movedResources.decodedBytes==resources.decodedBytes,"position-only movement changed shared GPU asset ownership");
        for (const auto event:{DiagnosticEvent::DrawBitmap,DiagnosticEvent::ImageRedraw,DiagnosticEvent::Present,
            DiagnosticEvent::DeviceCreate,DiagnosticEvent::SwapchainCreate,DiagnosticEvent::ResizeBuffers}) {
            const auto index=static_cast<unsigned>(event);
            require(after.operations[index].calls==before.operations[index].calls &&
                after.operations[index].succeeded==before.operations[index].succeeded,
                "position-only movement performed a pixel redraw, upload, device creation or buffer resize");
        }
        // The first host needs an original for the first time, then the second
        // host rejects its duplicate key. Only a successful retry may publish it.
        items[0].outline.reset();items[0].outlineRasterScale={1,1};
        place(100);
        const std::array duplicateItems{items[1],items[1]};
        auto rejectedLayers=layers;
        rejectedLayers[1].items=duplicateItems;
        const auto beforeSourceUpload=renderer.submissions(),beforeSourceCommit=renderer.compositionCommits();
        require(renderer.drawLayers(rejectedLayers,commonDpi)==E_INVALIDARG &&
            renderer.submissions()==beforeSourceUpload+1 && renderer.resourceCounts().swapchains==0 &&
            renderer.compositionCommits()==beforeSourceCommit,
            "later host rejection published the new direct image backing");
        succeeded(renderer.drawLayers(layers,commonDpi),"direct image retry failed");
        require(renderer.submissions()==beforeSourceUpload+2 && renderer.resourceCounts().swapchains==1 &&
            renderer.compositionCommits()==beforeSourceCommit+1,
            "retry did not publish one direct image backing");

        // A plain reduced image uses the bar's display clip: changing its
        // fraction updates the DirectComposition visual, not the source raster.
        items[0].outlineRasterScale={0.5,0.5};
        place(100);
        succeeded(renderer.drawLayers(layers,commonDpi),"plain reduced image warm-up failed");
        const auto cropUploads=renderer.submissions(),cropDraws=renderer.bitmapDrawCalls();
        const auto cropCommits=renderer.compositionCommits();
        for (const auto fraction:{0.2,0.4,0.6,0.0}) {
            items[0].displayCropRight=fraction;
            succeeded(renderer.drawLayers(layers,commonDpi),"display crop transition failed");
        }
        require(renderer.submissions()==cropUploads && renderer.bitmapDrawCalls()==cropDraws &&
            renderer.compositionCommits()==cropCommits+4,
            "display crop transition regenerated image pixels or skipped a visual update");

        items[0].baseOpacity=0.4f;items[0].opacity=0;
        items[1].baseOpacity=1.0f;items[1].opacity=1;
        succeeded(renderer.drawLayers(layers,commonDpi),"presentation admission warm-up failed");
        const auto epoch=renderer.presentationEpoch();
        const std::array<std::size_t,2> admitted{{0,1}};
        require(renderer.presentationVisuals().size()==2,"presentation registry lost a placement layer");
        require(renderer.preparePresentation(epoch,admitted)==S_OK,"presentation effects were not admitted");
        const auto fadeCounters=renderer.presentationCounters();
        const auto fadeUploads=renderer.submissions(),fadeDraws=renderer.bitmapDrawCalls();
        const auto fadeCommits=renderer.compositionCommits();
        std::array<PresentationUpdate,2> updates{{{0,0,{}},{1,1,{}}}};
        const auto allocationsBefore=cppAllocations.load();
        for (unsigned step=1;step<=100;++step) {
            const auto factor=static_cast<float>(step)/100;
            updates[0].opacity=factor;updates[1].opacity=1-factor;
            require(renderer.updatePresentation(epoch,updates)==S_OK,"admitted alpha patch was rejected");
        }
        const auto allocationsAfter=cppAllocations.load();
        const auto fadedCounters=renderer.presentationCounters();
        require(allocationsAfter==allocationsBefore,"stable alpha patch allocated C++ heap memory");
        require(fadedCounters.fullSubmissions==fadeCounters.fullSubmissions &&
            fadedCounters.registryRebuilds==fadeCounters.registryRebuilds &&
            fadedCounters.effectCreations==fadeCounters.effectCreations &&
            renderer.submissions()==fadeUploads && renderer.bitmapDrawCalls()==fadeDraws,
            "stable fade rebuilt a full layer, visual registry, effect or raster resource");
        require(renderer.compositionCommits()==fadeCommits+100,
            "a multi-layer alpha patch did not use exactly one commit per changed batch");
        require(renderer.presentationVisuals()[0].opacity==0.4f && renderer.presentationVisuals()[1].opacity==0,
            "retained local alpha was squared or zero alpha could not be reached");
        const auto beforeRejectedCommit=renderer.compositionCommits();
        updates[0].opacity=0.25f;updates[1].index=2;
        require(renderer.updatePresentation(epoch,updates)==S_FALSE &&
            renderer.compositionCommits()==beforeRejectedCommit && renderer.presentationVisuals()[0].opacity==0.4f,
            "out-of-range late patch applied an earlier update before preflight completed");
        updates[1].index=0;
        require(renderer.updatePresentation(epoch,updates)==E_INVALIDARG,"duplicate visual patch was accepted");
        updates[1].index=1;updates[1].opacity=std::numeric_limits<float>::quiet_NaN();
        require(renderer.updatePresentation(epoch,updates)==E_INVALIDARG &&
            renderer.compositionCommits()==beforeRejectedCommit,"non-finite alpha mutated the batch");
        updates[1].opacity=0.5f;
        require(renderer.updatePresentation(epoch-1,updates)==S_FALSE,"stale presentation epoch was accepted");
        updates[0].transform=renderer.presentationVisuals()[0].baseTransform;
        updates[0].transform->_31+=1;
        require(renderer.updatePresentation(epoch,updates)==S_OK &&
            renderer.compositionCommits()==beforeRejectedCommit+1,
            "existing visual transform and alpha patch did not share one commit");
        updates[0].transform->_31=std::numeric_limits<float>::infinity();
        const auto beforeInvalidMatrix=renderer.compositionCommits();
        require(renderer.updatePresentation(epoch,updates)==E_INVALIDARG &&
            renderer.compositionCommits()==beforeInvalidMatrix,"non-finite transform reached DirectComposition");

        if (benchmark) {
            std::vector<RenderItem> benchmarkItems;benchmarkItems.reserve(objectCount);
            for (unsigned i=0;i<objectCount;++i) {
                auto item=items[i%2];item.id=1000+i;item.opacity=1;item.baseOpacity=1.0f;
                item.outline.reset();item.displayCropRight=0;item.outlineRasterScale={1,1};
                const auto x=double((i%25)*18),y=double(((i/25)%20)*18);
                item.geometry=*pixelGeometry(x,y,x+16,y+16,canvas);
                benchmarkItems.push_back(std::move(item));
            }
            const std::array<RenderLayer,2> benchmarkLayers{{
                {normal.window,std::span(benchmarkItems.data(),objectCount/2),canvas.pixels},
                {topmost.window,std::span(benchmarkItems.data()+objectCount/2,objectCount-objectCount/2),canvas.pixels}
            }};
            succeeded(renderer.drawLayers(benchmarkLayers,commonDpi),"renderer benchmark warm-up failed");
            std::vector<std::size_t> benchmarkAdmission(affected);
            std::vector<PresentationUpdate> benchmarkUpdates(affected);
            for (unsigned i=0;i<affected;++i) {benchmarkAdmission[i]=i;benchmarkUpdates[i].index=i;}
            for (unsigned repetition=1;repetition<=repetitions;++repetition) {
            for (unsigned i=0;i<affected;++i) benchmarkItems[i].opacity=1;
            succeeded(renderer.drawLayers(benchmarkLayers,commonDpi),"full benchmark pre-admission failed");
            require(renderer.preparePresentation(renderer.presentationEpoch(),benchmarkAdmission)==S_OK,
                "full benchmark opacity admission failed");
            const auto baselineCounters=renderer.presentationCounters();
            const auto baselineAllocations=cppAllocations.load();
            const auto baselineStarted=std::chrono::steady_clock::now();
            for (unsigned step=0;step<frames;++step) {
                const auto factor=1-static_cast<float>(step+1)/frames;
                for (unsigned i=0;i<affected;++i) benchmarkItems[i].opacity=factor;
                succeeded(renderer.drawLayers(benchmarkLayers,commonDpi),"full-submission benchmark failed");
            }
            const auto baselineElapsed=std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-baselineStarted).count();
            const auto baselineAllocated=cppAllocations.load()-baselineAllocations;
            const auto baselineAfter=renderer.presentationCounters();
            for (unsigned i=0;i<affected;++i) benchmarkItems[i].opacity=1;
            succeeded(renderer.drawLayers(benchmarkLayers,commonDpi),"patch benchmark matched pre-admission failed");
            const auto benchmarkEpoch=renderer.presentationEpoch();
            require(renderer.preparePresentation(benchmarkEpoch,benchmarkAdmission)==S_OK,"benchmark admission failed");
            const auto patchCounters=renderer.presentationCounters();
            const auto patchUploads=renderer.submissions(),patchDraws=renderer.bitmapDrawCalls();
            const auto patchAllocatedBefore=cppAllocations.load();
            const auto patchStarted=std::chrono::steady_clock::now();
            for (unsigned step=0;step<frames;++step) {
                const auto factor=1-static_cast<float>(step+1)/frames;
                for (auto& update:benchmarkUpdates) update.opacity=factor;
                require(renderer.updatePresentation(benchmarkEpoch,benchmarkUpdates)==S_OK,"patch benchmark failed");
            }
            const auto patchElapsed=std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-patchStarted).count();
            const auto patchAllocated=cppAllocations.load()-patchAllocatedBefore;
            const auto patchAfter=renderer.presentationCounters();
            require(patchAllocated==0 && patchAfter.fullSubmissions==patchCounters.fullSubmissions &&
                patchAfter.registryRebuilds==patchCounters.registryRebuilds &&
                patchAfter.effectCreations==patchCounters.effectCreations &&
                renderer.submissions()==patchUploads && renderer.bitmapDrawCalls()==patchDraws,
                "stable renderer benchmark performed allocation, rebuild or raster work");
            std::cout<<"PRESENTATION_BENCHMARK {\"repetition\":"<<repetition<<",\"objects\":"<<objectCount<<",\"affected\":"<<affected
                <<",\"frames\":"<<frames<<",\"fullMilliseconds\":"<<baselineElapsed
                <<",\"patchMilliseconds\":"<<patchElapsed<<",\"fullCppAllocations\":"<<baselineAllocated
                <<",\"patchCppAllocations\":"<<patchAllocated<<",\"fullRegistryRebuilds\":"
                <<baselineAfter.registryRebuilds-baselineCounters.registryRebuilds
                <<",\"patchRegistryRebuilds\":"<<patchAfter.registryRebuilds-patchCounters.registryRebuilds
                <<",\"timelineFps\":60,\"unpacedSubmissionBenchmark\":true}\n";
            }
        }
        const auto retiredEpoch=renderer.presentationEpoch();
        renderer.forgetWindow(normal.window);
        require(renderer.updatePresentation(retiredEpoch,{})==S_FALSE,"retired HWND retained live visual tokens");
        checkMergedStaticImageRegions();
        checkSlotHighlightRasterReuse();
        checkClosedDetailRasterReuse();
        std::cout<<"PASS: 100 mixed-DPI position updates, one shared bitmap/device, zero pixel uploads or outline regeneration\n";
        std::cout<<"PASS: 100 admitted alpha batches, zero C++ allocations/raster work/registry rebuilds, guarded epoch and atomic preflight\n";
        return 0;
    } catch (const std::exception& error) { std::cerr<<"FAIL: "<<error.what()<<'\n'; }
      catch (...) { std::cerr<<"FAIL: unexpected hardware renderer test failure\n"; }
    return 1;
}
