#include "production_support.hpp"
#include <set>
using namespace rect_production;
namespace {
RenderItem largeGroup(double w,double h,double ratio,double x,std::uint32_t color,double percent=-1) {
    auto object=SceneObject::create(77);object.custom.objectGroup.emplace();auto& group=*object.custom.objectGroup;
    group.countX=20;group.countY=1;group.cellWidth=w/20;group.cellHeight=h;group.templateId=900;
    group.cells[{0,0}]=901;object.basic.outline.emplace();object.basic.outline->enabled=true;
    const OutlineStyle style{color,percent<0?100/h:percent};auto world=object.object;world.active=true;world.scale=ratio;world.x=x;world.y=200;
    const auto result=slotGroupOutlineItems(object,world,Screen{{0,0,int(width),int(height)},96},style,{},1);
    check(result.size()==1,"normal large production Group emits its single output");if(result.size()!=1)throw E_UNEXPECTED;
    return result.front();
}
void draw(RenderingSystem& renderer,std::span<const RenderItem> items,unsigned marker) {
    std::vector<RenderItem> list{background()};list.insert(list.end(),items.begin(),items.end());list.push_back(label(marker));
    hr(renderer.drawScene(list,{0,0,int(width),int(height)},96));
}
RectOutlinePaint get(RenderingSystem& renderer,HWND window,std::uint64_t id,unsigned part) {
    auto value=renderer.rectOutlinePaint(window,id,part);check(bool(value),"normal large frame is published");if(!value)throw E_UNEXPECTED;return *value;
}
void run(HWND window,const std::filesystem::path& output,bool denseOnly) {
    json phases=json::array();
    if(!denseOnly){
        RenderingSystem renderer(nullptr,true);hr(renderer.initialize(window));
        auto capture=std::make_unique<rect_fixture::OwnedCapture>(window);
        const auto item=largeGroup(20000,50,.025,172,0xffffff);draw(renderer,std::span(&item,1),0xf3);
        const auto paint=get(renderer,window,77,1);const auto before=renderer.rectOutlineCounters();
        check(paint.fullWidth==20006 && paint.fullHeight==56 && paint.fullPixels &&
            paint.fullPixels->bgra.size()==paint.fullWidth*paint.fullHeight*4,"virtual normal large output retains exact full extent and actual GPU update readback");
        unsigned wrong{},maximum{};const auto& bytes=paint.fullPixels->bgra;
        // Independent exact reference for this integer geometry, white source and n=1.
        // No helper span expansion and no CPU value is reported as GPU observation.
        for(std::uint64_t y=0;y<paint.fullHeight;++y)for(std::uint64_t x=0;x<paint.fullWidth;++x){
            const auto ix=std::int64_t(x)+paint.domainFirstX,iy=std::int64_t(y)+paint.domainFirstY;
            const bool expanded=ix>=-1 && ix<20001 && iy>=-1 && iy<51;
            const bool source=ix>=0 && ix<20000 && iy>=0 && iy<50;const unsigned expected=expanded&&!source?255:0;
            for(unsigned c=0;c<4;++c){const unsigned error=unsigned(std::abs(int(bytes[(y*paint.fullWidth+x)*4+c])-int(expected)));
                maximum=std::max(maximum,error);wrong+=error>1;}
        }
        check(wrong==0,"actual populated virtual GPU pixels match independent integer max-dilation ring within1");
        hr(DwmFlush());check(capture->read(0xf3,width,height),"virtual large native marker is fresh");
        unsigned colored{};for(unsigned y=16;y<height;++y)for(unsigned x=0;x<width;++x)
            colored+=capture->pixels[(std::size_t(y)*width+x)*4]!=0;
        check(colored>0,"normal large outline has actually visible ink, without device-axis skip");
        save(output/"large-virtual-native.bgra",capture->pixels);save(output/"large-virtual-full.bgra",bytes);
        draw(renderer,std::span(&item,1),0xf4);check(samePreparation(before,renderer.rectOutlineCounters()),"virtual stable raster is reused without prepare/upload");
        phases.push_back({{"phase","virtual-normal-large"},{"localWH",{20000,50}},{"percent",2},{"radius",1},{"presentationRatio",.025},
            {"nativeBodyLeft",159.5},{"fullWH",{paint.fullWidth,paint.fullHeight}},{"domainFirst",{paint.domainFirstX,paint.domainFirstY}},
            {"actualGpuWrongRgbaBytes",wrong},{"actualGpuMaximumRgbaError",maximum},{"visibleColoredPixels",colored},
            {"before",counters(before)},{"afterWarm",counters(renderer.rectOutlineCounters())},
            {"physicalSparseResidencyMeasured",false},{"oracle","independent integer n1 white full-field ring; native visible support, not analytic AA byte equality"}});
        draw(renderer,{},0xf5);check(renderer.rectOutlineCounters().liveSurfaces==0,"virtual last owner releases its native output");
        capture.reset();renderer.forgetWindow(window);
    }
    {
        RenderingSystem renderer;hr(renderer.initialize(window));auto capture=std::make_unique<rect_fixture::OwnedCapture>(window);
        const auto primary=largeGroup(16000,1100,1,440,0xffffff,.1);auto alias=primary;alias.id=78;alias.part=17;
        alias.geometry.left+=320;alias.geometry.right+=320;alias.geometry.pivotPixels.x+=320;
        std::array<RenderItem,2> shared{primary,alias};draw(renderer,shared,0xf6);
        const auto a=get(renderer,window,77,1),b=get(renderer,window,78,17);const auto sharedCounts=renderer.rectOutlineCounters();
        const std::uint64_t oneBytes=a.fullWidth*a.fullHeight*4;
        check(a.fullWidth==16008 && a.fullHeight==1108 && oneBytes>64ull*1024*1024,"normal dense output crosses only the soft cache allowance");
        check(a.frameGeneration==b.frameGeneration && sharedCounts.liveSurfaces==1 && sharedCounts.fullNominalBytes==oneBytes,
            "same FullSpec active primary and alias count the full output once");
        check(!a.fullPixels && !b.fullPixels && sharedCounts.cpuReadbackBytes==0,"large default path has no full CPU readback");
        auto colored=primary;colored.outline->color=0x80ff40;const std::array<RenderItem,2> cow{colored,alias};draw(renderer,cow,0xf7);
        const auto newPrimary=get(renderer,window,77,1),oldAlias=get(renderer,window,78,17);const auto peak=renderer.rectOutlineCounters();
        const std::set<std::uint64_t> unique{newPrimary.frameGeneration,oldAlias.frameGeneration};
        check(unique.size()==2 && oldAlias.frameGeneration==b.frameGeneration && peak.liveSurfaces==2 &&
            peak.fullNominalBytes==2*oneBytes,"active COW above soft budget retains two exact unique outputs without skip/downscale");
        hr(DwmFlush());check(capture->read(0xf7,width,height),"large active COW native frame is fresh");
        const auto at=[&](unsigned x,unsigned y,unsigned c){return capture->pixels[(std::size_t(y)*width+x)*4+c];};
        check(std::abs(int(at(39,200,0))-64)<=2 && std::abs(int(at(39,200,1))-255)<=2 && std::abs(int(at(39,200,2))-128)<=2 &&
            at(359,200,0)>=253 && at(359,200,1)>=253 && at(359,200,2)>=253,
            "both active large style versions remain visible with original color and opaque ink");
        save(output/"large-active-cow.bgra",capture->pixels);
        const auto warm=renderer.rectOutlineCounters();draw(renderer,cow,0xf8);
        check(samePreparation(warm,renderer.rectOutlineCounters()),"steady large COW display bakes/uploads no new output");
        phases.push_back({{"phase","dense-active-soft-budget-COW"},{"localWH",{16000,1100}},{"fullWH",{a.fullWidth,a.fullHeight}},
            {"percent",.1},{"radius",1.1},{"oneOutputLogicalRgbaBytes",oneBytes},{"uniqueActive",unique.size()},
            {"shared",counters(sharedCounts)},{"activePeakObserved",counters(peak)},{"warm",counters(renderer.rectOutlineCounters())},
            {"physicalGpuOrDwmPeakMeasured",false},{"logicalBytesNotPhysicalSparseAllocation",true}});
        draw(renderer,{},0xf9);check(renderer.rectOutlineCounters().liveSurfaces==0 && renderer.rectOutlineCounters().nominalBytes==0,
            "last large owner releases active and idle full sources");capture.reset();renderer.forgetWindow(window);
    }
    report(output/"production-large-result.json",{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},
        {"phases",phases},{"scope","actual public production normal-large virtual population and dense active soft-budget/COW; logical API/accounting, not Windows physical memory/performance or extreme-size guarantee"}});
}
}
int wmain(int argc,wchar_t** argv){if(argc!=2 && argc!=3)return 2;const bool denseOnly=argc==3 && std::wstring_view(argv[2])==L"dense";
    return program(2,argv,L"owned production normal large",[&](HWND window,const auto& output){run(window,output,denseOnly);});}
