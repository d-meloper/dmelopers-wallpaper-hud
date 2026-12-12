#include "native/domains/rendering/renderer.hpp"
#include "native/domains/animation/animation_loop_clip.hpp"
#include "third_party/nlohmann/json.hpp"
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace hud;
namespace {
unsigned checks{},failures{};
void check(bool value,const char* text){++checks;if(!value){++failures;std::cerr<<"FAIL "<<text<<'\n';}}
void hr(HRESULT value){if(FAILED(value))throw value;}
RenderItem rectangle(std::uint64_t id,unsigned part,double center) {
    RenderItem r{};r.id=id;r.part=part;r.rectMask=RectMaskDescriptor{{-50,-25,50,25},1};
    r.outline=OutlineStyle{0xa0d0ff,2};r.geometry.window={0,0,640,400};
    r.geometry.left=center-50;r.geometry.right=center+50;r.geometry.top=175;r.geometry.bottom=225;
    r.geometry.pivotPixels={center,200};r.opacity=1;r.baseOpacity=1;return r;
}
nlohmann::json snapshot(const RectOutlineCounters& c){return{{"bakes",c.bakes},{"uploads",c.uploads},
    {"surfaces",c.liveSurfaces},{"children",c.childVisuals},{"nominalBytes",c.nominalBytes}};}
void run(HWND window,const std::filesystem::path& out) {
    nlohmann::json phases=nlohmann::json::array();std::uint64_t oldGeneration{};
    for(unsigned device=0;device<2;++device) {
        RenderingSystem renderer;hr(renderer.initialize(window));
        const auto primary=rectangle(77,1,160),alias=rectangle(78,17,480);
        const std::array<RenderItem,2> both{primary,alias};hr(renderer.drawScene(both,{0,0,640,400},96));
        const auto paint1=renderer.rectOutlinePaint(window,77,1),paint17=renderer.rectOutlinePaint(window,78,17);
        const auto initial=renderer.rectOutlineCounters();
        check(paint1 && paint17 && paint1->pixels==paint17->pixels,"alias17 and primary share one finished recipe backing");
        check(initial.liveSurfaces==1 && initial.childVisuals<=578,"two logical owners have one backing and bounded real child count");
        const auto epoch=renderer.presentationEpoch();const auto views=renderer.presentationVisuals();
        check(views.size()==2,"internal pieces expose exactly two logical Presentation visuals");
        std::vector<std::size_t> admissions;for(const auto& view:views)admissions.push_back(view.index);
        hr(renderer.preparePresentation(epoch,admissions));
        std::vector<PresentationUpdate> updates;
        for(const auto& view:views){auto transform=view.baseTransform;transform._31+=.37f;transform._32-=.23f;
            updates.push_back({view.index,.5f,transform});}
        check(renderer.updatePresentation(epoch,updates)==S_OK,"press/click-style matrix and opacity patch accepts Rect containers");
        const auto patched=renderer.rectOutlineCounters();
        check(patched.bakes==initial.bakes && patched.uploads==initial.uploads && patched.childVisuals==initial.childVisuals,
            "stable Presentation updates allocate no Rect surface/child and submit no bake/upload");
        hr(DwmFlush());const auto clock=renderer.opacityLoopClock();check(clock.has_value(),"actual renderer supplies native opacity-loop clock");
        if(clock && !views.empty()) {
            check(!oldGeneration || oldGeneration!=clock->rendererGeneration,"device recreation gets a fresh renderer generation");
            oldGeneration=clock->rendererGeneration;
            AnimationEffect effect;effect.kind=AnimationEffectKind::Opacity;effect.from=.25;effect.to=.75;
            effect.transition={Ease::Linear,0,120};AnimationClip authored;authored.effects.push_back(effect);
            const auto clip=prepareOpacityLoopClip(authored);check(bool(clip),"existing opacity compiler admits representative Idle clip");
            if(clip) {
                const LoopNativeToken token{{"rect-fixture",device+1,77,1,1},clock->rendererGeneration,1};
                hr(renderer.bindOpacityLoop(epoch,views.front().index,token,*clip,0,*clock,.5f));
                check(renderer.opacityLoopBindings().size()==1,"Rect container owns one native opacity binding");
                check(renderer.updatePresentation(epoch,updates)==S_FALSE,"CPU patch refuses a still-native-owned opacity binding");
                hr(renderer.clearOpacityLoop(epoch,views.front().index,token,.5f));
                check(renderer.opacityLoopBindings().empty(),"pause/takeover clears the native binding before CPU patch");
                check(renderer.updatePresentation(epoch,updates)==S_OK,"CPU patch resumes after native release");
            }
        }
        hr(renderer.drawScene(std::span(&alias,1),{0,0,640,400},96));
        check(renderer.rectOutlineCounters().liveSurfaces==1 && !renderer.rectOutlinePaint(window,77,1),
            "deleting primary preserves remaining alias owner without a stale primary lookup");
        hr(renderer.drawScene({}, {0,0,640,400},96));
        const auto removed=renderer.rectOutlineCounters();
        check(removed.liveSurfaces==0 && removed.childVisuals==0,"last owner removal releases native backing and children with CPU snapshots held");
        check(renderer.opacityLoopBindings().empty(),"empty scene leaves no opacity binding");
        check(renderer.updatePresentation(epoch,updates)==S_FALSE,"obsolete scene epoch cannot patch removed visuals");
        phases.push_back({{"deviceCycle",device},{"initial",snapshot(initial)},{"afterPresentation",snapshot(patched)},
            {"afterLastOwner",snapshot(removed)}});
        renderer.forgetWindow(window);check(renderer.presentationVisuals().empty(),"host release clears retained visual registry");
    }
    std::ofstream stream(out/"lifetime-result.json");stream.exceptions(std::ios::badbit|std::ios::failbit);
    stream<<nlohmann::json{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},
        {"scope","actual RenderingSystem direct lifecycle; no full Probe/OS device-loss injection"},{"phases",phases}}.dump(2)<<'\n';
}
}
int wmain(int argc,wchar_t** argv){
    if(argc!=2)return 2;const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(com))return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);HWND window{};
    try{std::filesystem::path out=argv[1];std::filesystem::create_directories(out);
        const auto offscreen=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"owned Rect lifetime fixture",
            WS_POPUP|WS_VISIBLE,offscreen,GetSystemMetrics(SM_YVIRTUALSCREEN),640,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());run(window,out);}
    catch(HRESULT code){++failures;std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';}
    catch(const std::exception& e){++failures;std::cerr<<e.what()<<'\n';}
    if(window)DestroyWindow(window);CoUninitialize();std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
