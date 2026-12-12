// Reuse the frozen gate's own fixture helpers without running or changing its
// original 11 cases/assertions. This executable adds one matched-backing control.
#define wmain original_native_gate_entry
#include "native.cpp"
#undef wmain

namespace {
struct Comparison {unsigned wrong{},maximum{};json first=json::array();};
Comparison compare(const std::vector<std::uint8_t>& pixels,unsigned shiftA,unsigned shiftB) {
    Comparison value;
    // Covers the entire rotated strong-case ink plus empty margin. The middle
    // reference column cannot overlap this actual region or the other reference.
    for(unsigned y=144;y<256;++y)for(unsigned x=96;x<224;++x) {
        bool wrong=false;
        for(unsigned c=0;c<3;++c){const unsigned a=pixels[(std::size_t(y)*hostWidth+x+shiftA)*4+c];
            const unsigned b=pixels[(std::size_t(y)*hostWidth+x+shiftB)*4+c];
            const auto error=a>b?a-b:b-a;value.maximum=std::max(value.maximum,error);wrong|=error>2;}
        if(wrong && value.first.size()<32)value.first.push_back({{"x",x},{"y",y},
            {"aB",pixels[(std::size_t(y)*hostWidth+x+shiftA)*4]},
            {"bB",pixels[(std::size_t(y)*hostWidth+x+shiftB)*4]}});
        value.wrong+=wrong;
    }
    return value;
}
json asJson(const Comparison& x){return{{"wrongPixels",x.wrong},{"maximumBgrError",x.maximum},{"firstWrong",x.first}};}
void control(HWND window,const std::filesystem::path& output,const std::filesystem::path& referencePath) {
    constexpr unsigned rw=1324,rh=824,padding=162,preMarker=0xc3,marker=0xc4;
    std::ifstream input(referencePath,std::ios::binary);input.exceptions(std::ios::failbit|std::ios::badbit);
    std::vector<std::uint8_t> bytes(std::size_t(rw)*rh*4);input.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size()));
    RenderingSystem renderer;hr(renderer.initialize(window));rect_fixture::OwnedCapture capture(window);
    const double cx=160+.23,cy=200+.41,width=1000,height=500,ratio=.05;
    const auto left=cx-width*ratio/2,top=cy-height*ratio/2;
    auto background=quad(90,image(1,1,{0,0,0,255}),0,0,hostWidth,hostHeight);background.filterMode=ImageFilterMode::Nearest;
    auto actual=RenderItem{};actual.id=77;actual.part=1;actual.outline=OutlineStyle{0x60c0ff,32};
    actual.rectMask=RectMaskDescriptor{{-500,-250,500,250},1};actual.geometry.window={0,0,640,400};
    actual.geometry.left=left;actual.geometry.top=top;actual.geometry.right=cx+width*ratio/2;actual.geometry.bottom=cy+height*ratio/2;
    actual.geometry.rotation=23.5;actual.geometry.pivotPixels={cx,cy};actual.filterMode=ImageFilterMode::Smooth;
    const auto swapImage=image(rw,rh,bytes);
    auto atlasImage=std::make_shared<DecodedImage>();atlasImage->width=rw;atlasImage->height=rh;atlasImage->stride=rw*4;
    atlasImage->atlas.push_back({rw,rh,rw*4,bytes});atlasImage->frames.push_back({0,0,0,0});
    // Preserve the original SwapChain reference at +320. The extra Surface
    // control occupies +160 and uses the same exact full-GPU byte buffer.
    auto swap=quad(80,swapImage,320+left-padding*ratio,top-padding*ratio,rw*ratio,rh*ratio);
    swap.geometry.rotation=23.5;swap.geometry.pivotPixels={cx+320,cy};
    auto surface=quad(81,atlasImage,160+left-padding*ratio,top-padding*ratio,rw*ratio,rh*ratio);
    surface.geometry.rotation=23.5;surface.geometry.pivotPixels={cx+160,cy};
    std::vector<std::uint8_t> code(32);
    for(unsigned bit=0;bit<8;++bit){for(unsigned c=0;c<3;++c)code[bit*4+c]=(preMarker&(1u<<bit))?255:0;code[bit*4+3]=255;}
    auto label=quad(91,image(8,1,code),0,0,8,4);label.filterMode=ImageFilterMode::Nearest;
    std::vector<RenderItem> draw{background,swap,surface,actual,label};
    hr(renderer.drawScene(draw,{0,0,640,400},96));
    // Admit exactly one fresh opaque Rect through the existing method. A
    // failed precondition never touches a possibly animated/existing group.
    const auto beforePresentation=renderer.presentationCounters();
    const auto beforeRect=renderer.rectOutlineCounters();
    const auto beforePaint=renderer.rectOutlinePaint(window,77,1);
    const auto beforeCommits=renderer.compositionCommits();
    const auto beforeViews=std::vector<PresentationVisual>(renderer.presentationVisuals().begin(),renderer.presentationVisuals().end());
    std::optional<std::size_t> candidate;
    unsigned matches{};
    for(const auto& view:beforeViews)if(view.objectId==77 && view.part==1){candidate=view.index;++matches;}
    const bool freshAbsent=beforePresentation.effectCreations==0 && renderer.opacityLoopBindings().empty() &&
        !renderer.particleEffectActive() && beforePaint && beforePaint->raster && beforePaint->pixels && matches==1 && candidate &&
        beforeViews[*candidate].opacity==1 && beforeViews[*candidate].baseOpacity==1;
    const bool opaqueDraw=std::all_of(draw.begin(),draw.end(),[](const auto& item){return item.opacity==1;});
    check(freshAbsent && opaqueDraw,"fresh opaque Rect has no EffectGroup/native binding before admission");
    if(!freshAbsent || !opaqueDraw)throw E_UNEXPECTED;
    const auto epoch=renderer.presentationEpoch();
    const auto installation=renderer.preparePresentation(epoch,std::span(&*candidate,1));
    const auto installed=renderer.presentationCounters();
    const auto installationCommits=renderer.compositionCommits();
    const bool installedOnce=installation==S_OK && installed.effectCreations==beforePresentation.effectCreations+1;
    check(installedOnce,"existing preparePresentation installs exactly one absent EffectGroup");
    if(!installedOnce)throw E_UNEXPECTED;
    check(renderer.opacityLoopBindings().empty(),"EffectGroup control does not create native opacity animation");
    // A distinct post-install marker prevents accepting the first pre-install
    // frame already queued by WGC. Warm synchronization must keep this group,
    // all shape/recipe/pose data and the current opacity unchanged.
    auto postCode=std::vector<std::uint8_t>(8*4);
    for(unsigned bit=0;bit<8;++bit){for(unsigned c=0;c<3;++c)postCode[bit*4+c]=(marker&(1u<<bit))?255:0;postCode[bit*4+3]=255;}
    label.image=image(8,1,postCode);draw.back()=label;
    hr(renderer.drawScene(draw,{0,0,640,400},96));
    const auto afterWarm=renderer.presentationCounters();
    const auto afterRect=renderer.rectOutlineCounters();
    const auto afterPaint=renderer.rectOutlinePaint(window,77,1);
    const auto afterViews=renderer.presentationVisuals();
    const auto sameTransform=[](const auto& a,const auto& b){return a._11==b._11 && a._12==b._12 && a._21==b._21 && a._22==b._22 && a._31==b._31 && a._32==b._32;};
    bool samePose=beforeViews.size()==afterViews.size();
    for(std::size_t i=0;samePose && i<beforeViews.size();++i)
        samePose=beforeViews[i].objectId==afterViews[i].objectId && beforeViews[i].part==afterViews[i].part &&
            beforeViews[i].opacity==afterViews[i].opacity && beforeViews[i].baseOpacity==afterViews[i].baseOpacity &&
            sameTransform(beforeViews[i].baseTransform,afterViews[i].baseTransform);
    check(afterWarm.effectCreations==installed.effectCreations && renderer.opacityLoopBindings().empty(),
        "warm marker synchronization preserves the installed group without another effect/native animation");
    const bool sameRecipe=afterPaint && afterPaint->raster && beforePaint->raster->recipe==afterPaint->raster->recipe;
    check(samePose && sameRecipe && beforeRect.bakes==afterRect.bakes && beforeRect.uploads==afterRect.uploads &&
        beforeRect.liveSurfaces==afterRect.liveSurfaces && beforeRect.childVisuals==afterRect.childVisuals &&
        beforeRect.nominalBytes==afterRect.nominalBytes,"group admission leaves original pose, compact bake/uploads and native Rect resources unchanged");
    const json groupObservation{{"preconditionFreshAbsent",freshAbsent},{"opaqueDraw",opaqueDraw},
        {"objectId",77},{"part",1},{"visualIndex",*candidate},{"prepareCalls",1},{"prepareHresult",std::int64_t(installation)},
        {"effectCreationsBefore",beforePresentation.effectCreations},{"effectCreationsInstalled",installed.effectCreations},
        {"effectCreationsAfterWarm",afterWarm.effectCreations},{"commitsBefore",beforeCommits},{"commitsAfterInstall",installationCommits},
        {"preMarker",preMarker},{"postMarker",marker},{"shapePoseUnchanged",samePose},{"recipeUnchanged",sameRecipe},
        {"nativeBindings",renderer.opacityLoopBindings().size()},
        {"physicalFlattenOrDwmAllocationObserved",false}};
    const auto paint=renderer.rectOutlinePaint(window,77,1);check(paint && paint->raster && paint->pixels,"matched control reaches actual compact GPU bake");
    unsigned compactMaximum{},compactWrong{};
    if(paint && paint->raster && paint->pixels) {
        for(unsigned y=0;y<paint->pixels->height;++y)for(unsigned x=0;x<paint->pixels->width;++x) {
            const auto sx=paint->raster->x.sampleIndices[x]+padding,sy=paint->raster->y.sampleIndices[y]+padding;
            bool mismatch=false;
            for(unsigned c=0;c<4;++c){const unsigned expected=sx>=0 && sy>=0 && sx<rw && sy<rh?
                bytes[(std::size_t(sy)*rw+std::size_t(sx))*4+c]:0;
                const unsigned actualByte=paint->pixels->bgra[(y*25+x)*4+c];
                const auto error=actualByte>expected?actualByte-expected:expected-actualByte;
                compactMaximum=std::max(compactMaximum,error);mismatch|=error>1;}
            compactWrong+=mismatch;
        }
        save(output/"compact.bgra",paint->pixels->bgra);
    }
    check(compactWrong==0,"compact raw GPU values preserve independent original full-GPU reference");
    hr(DwmFlush());const bool current=capture.read(marker,640,400);check(current,"current same-frame marker observed");
    Comparison actualSwap,actualSurface,surfaceSwap;
    if(current){actualSwap=compare(capture.pixels,0,320);actualSurface=compare(capture.pixels,0,160);
        surfaceSwap=compare(capture.pixels,160,320);save(output/"three-column-frame.bgra",capture.pixels);}
    check(current && actualSurface.wrong==0,"same-backing full-Surface reference matches compact native output at original tolerance2");
    json matrices=json::array();for(const auto& view:renderer.presentationVisuals()) {
        const auto& m=view.baseTransform;matrices.push_back({{"id",view.objectId},{"part",view.part},
            {"matrix",{m._11,m._12,m._21,m._22,m._31,m._32}}});
    }
    const auto live=renderer.rectOutlineCounters();hr(renderer.drawScene({}, {0,0,640,400},96));const auto retired=renderer.rectOutlineCounters();
    check(retired.liveSurfaces==0 && retired.childVisuals==0,"matched control releases last native Rect owners");
    const auto utf8Path=referencePath.u8string();const std::string pathText(reinterpret_cast<const char*>(utf8Path.data()),utf8Path.size());
    json report{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},{"marker",marker},{"markerMatched",current},
        {"effectGroupAdmission",groupObservation},{"referencePath",pathText},{"referenceWidth",rw},{"referenceHeight",rh},{"referencePadding",padding},
        {"width",640},{"height",400},{"actualCenter",{160.23,200.41}},{"surfaceCenter",{320.23,200.41}},{"swapCenter",{480.23,200.41}},
        {"radius",160},{"ratio",.05},{"rotation",23.5},{"opacity",1},{"filter","LINEAR"},
        {"rawCompactMaximumError",compactMaximum},{"rawCompactWrong",compactWrong},
        {"submittedBody",{actual.geometry.left,actual.geometry.top,actual.geometry.right,actual.geometry.bottom}},
        {"submittedPresentationMatrices",matrices},
        {"actualVsSwapChain",asJson(actualSwap)},{"actualVsSurface",asJson(actualSurface)},{"surfaceVsSwapChain",asJson(surfaceSwap)},
        {"liveRectCounters",counters(live)},{"retiredRectCounters",counters(retired)},
        {"scope","one existing preparePresentation EffectGroup control; original11/126-1 and matched-backing5-1 remain preserved; no feature/native gate promotion"}};
    std::ofstream stream(output/"effect-group-control-result.json");stream.exceptions(std::ios::badbit|std::ios::failbit);stream<<report.dump(2)<<'\n';
    renderer.forgetWindow(window);
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=3)return 2;SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);HWND window{};
    try{const std::filesystem::path output=argv[1];std::filesystem::create_directories(output);
        const auto offscreen=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"owned Rect existing EffectGroup control",
            WS_POPUP|WS_VISIBLE,offscreen,GetSystemMetrics(SM_YVIRTUALSCREEN),640,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());control(window,output,argv[2]);}
    catch(HRESULT code){++failures;std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';}
    catch(const winrt::hresult_error& e){++failures;std::cerr<<"WinRT HRESULT 0x"<<std::hex<<unsigned(e.code().value)<<std::dec<<'\n';}
    catch(const std::exception& e){++failures;std::cerr<<e.what()<<'\n';}
    if(window)DestroyWindow(window);winrt::uninit_apartment();std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
