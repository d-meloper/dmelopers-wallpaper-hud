#include "native/domains/rendering/renderer.hpp"
#include "native/domains/editor/group_outline.hpp"
#include "gpu_reference.hpp"
#include "owned_capture.hpp"
#include "third_party/nlohmann/json.hpp"
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace hud;
using nlohmann::json;
namespace {
constexpr unsigned hostWidth=640,hostHeight=400,pairOffset=320;
unsigned checks{},failures{};
void check(bool value,const char* text) {++checks;if(!value){++failures;std::cerr<<"FAIL "<<text<<'\n';}}
void hr(HRESULT value) {rect_reference::succeeded(value);}
std::shared_ptr<DecodedImage> image(unsigned w,unsigned h,const std::vector<std::uint8_t>& bytes) {
    auto value=std::make_shared<DecodedImage>();value->width=w;value->height=h;value->stride=w*4;value->pixels=bytes;return value;
}
RenderItem quad(std::uint64_t id,std::shared_ptr<const DecodedImage> source,double left,double top,
    double width,double height,double dpi=96) {
    RenderItem item{};item.id=id;item.part=5;item.image=std::move(source);item.loadOrder=0;
    item.geometry.window={0,0,int(hostWidth),int(hostHeight)};const auto factor=dpi/96;
    item.geometry.left=left/factor;item.geometry.top=top/factor;
    item.geometry.right=(left+width)/factor;item.geometry.bottom=(top+height)/factor;
    item.filterMode=ImageFilterMode::Smooth;return item;
}
void save(const std::filesystem::path& path,std::span<const std::uint8_t> bytes) {
    std::ofstream out(path,std::ios::binary);out.exceptions(std::ios::badbit|std::ios::failbit);
    out.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
}
json counters(const RectOutlineCounters& c) {return {{"bakes",c.bakes},{"uploads",c.uploads},
    {"liveSurfaces",c.liveSurfaces},{"childVisuals",c.childVisuals},{"nominalBytes",c.nominalBytes}};}
struct Case {
    const char* name;double width,height,percent,dpi,ratio,rotation,offsetX,offsetY;float opacity;
    ImageFilterMode filter;bool factory;double centerX{160};
};
void nativeGate(HWND window,const std::filesystem::path& output) {
    RenderingSystem renderer;hr(renderer.initialize(window));rect_reference::GpuReference reference;
    rect_fixture::OwnedCapture capture(window);
    const auto black=image(1,1,{0,0,0,255});
    const std::vector<Case> cases{
        {"fraction-0064",64,64,.1,96,1,0,0,0,1,ImageFilterMode::Smooth,false},
        {"fraction-0128",64,64,.2,96,1,0,0,0,1,ImageFilterMode::Nearest,false},
        {"fractional-bounds-phase",64.5,32.75,2,96,1,0,.37,.23,1,ImageFilterMode::Smooth,false},
        {"half-opacity-rotated-seams",100,50,2,96,1,17.25,.37,.23,.5f,ImageFilterMode::Smooth,false},
        {"dpi144-rotation",80,50,2,144,.8,45.5,.25,.17,1,ImageFilterMode::Smooth,true},
        {"whole-effect-scale-up",40,20,2,96,3,7.25,.31,.19,1,ImageFilterMode::Smooth,true},
        {"strong-minification",1000,500,32,96,.05,23.5,.23,.41,1,ImageFilterMode::Smooth,false},
        {"kernel-chain-past49",170,180,30,96,.6,0,.13,.29,1,ImageFilterMode::Smooth,false},
        {"bounds100x50",100,50,2,96,.75,0,0,0,1,ImageFilterMode::Smooth,true},
        {"bounds200x50",200,50,2,96,.75,0,0,0,1,ImageFilterMode::Smooth,true},
        {"body-outside-ink-visible",40,20,32,96,1,0,0,0,1,ImageFilterMode::Smooth,true,-22}
    };
    json observations=json::array();unsigned marker=0xa0;
    for(const auto& test:cases) {
        ++marker;const auto factor=test.dpi/96,stable=factor;
        const BoundsRect local{-test.width/2,-test.height/2,test.width/2,test.height/2};
        const auto width=test.width*stable,height=test.height*stable;
        const auto radius=std::min(width,height)*(test.percent/100);
        const auto cx=test.centerX+test.offsetX,cy=200+test.offsetY;
        const auto physicalLeft=local.left*stable,physicalTop=-local.bottom*stable;
        const auto phaseX=physicalLeft-std::floor(physicalLeft),phaseY=physicalTop-std::floor(physicalTop);
        const rect_reference::Box box{phaseX,phaseY,phaseX+width,phaseY+height};
        auto full=reference.draw(box,radius,0x60c0ff);
        const auto originX=cx-width*test.ratio/2-phaseX*test.ratio;
        const auto originY=cy-height*test.ratio/2-phaseY*test.ratio;
        RenderItem actual{};
        if(test.factory) {
            auto object=SceneObject::create(77);auto world=object.object;
            world.active=true;world.x=cx/factor;world.y=(hostHeight-cy)/factor;world.scale=test.ratio;world.rotation=test.rotation;
            const Screen screen{{0,0,int(hostWidth),int(hostHeight)},test.dpi};
            const auto values=rectangularMaskOutlineItems(object,world,screen,{0x60c0ff,test.percent},local,stable);
            check(values.size()==1,"staged producer preserves visible outside ink and emits one logical part");
            if(values.size()!=1)continue;
            actual=values.front();
        } else {
            actual.id=77;actual.part=1;actual.outline=OutlineStyle{0x60c0ff,test.percent};
            actual.rectMask=RectMaskDescriptor{local,stable};actual.geometry.window={0,0,int(hostWidth),int(hostHeight)};
            actual.geometry.left=(cx-width*test.ratio/2)/factor;actual.geometry.top=(cy-height*test.ratio/2)/factor;
            actual.geometry.right=(cx+width*test.ratio/2)/factor;actual.geometry.bottom=(cy+height*test.ratio/2)/factor;
            actual.geometry.rotation=test.rotation;actual.geometry.pivotPixels={cx,cy};
        }
        actual.opacity=test.opacity;actual.baseOpacity=1;actual.filterMode=test.filter;
        auto expected=quad(80,image(full.width,full.height,full.bytes),
            pairOffset+originX-double(full.padding)*test.ratio,originY-double(full.padding)*test.ratio,
            full.width*test.ratio,full.height*test.ratio,test.dpi);
        expected.geometry.rotation=test.rotation;expected.geometry.pivotPixels={cx+pairOffset,cy};
        expected.opacity=test.opacity;expected.filterMode=test.filter;
        auto background=quad(90,black,0,0,hostWidth,hostHeight,test.dpi);background.filterMode=ImageFilterMode::Nearest;
        auto code=std::vector<std::uint8_t>(8*4);
        for(unsigned bit=0;bit<8;++bit){for(unsigned c=0;c<3;++c)code[bit*4+c]=(marker&(1u<<bit))?255:0;code[bit*4+3]=255;}
        auto label=quad(91,image(8,1,code),0,0,8,4,test.dpi);label.filterMode=ImageFilterMode::Nearest;
        std::vector<RenderItem> draw{background,expected,actual,label};
        hr(renderer.drawScene(draw,{0,0,int(hostWidth),int(hostHeight)},test.dpi));
        const auto paint=renderer.rectOutlinePaint(window,77,1);
        check(paint && paint->raster && paint->pixels,"actual GPU-baked Rect paint is observable");
        unsigned compactWrong{},compactMaximum{};
        if(paint && paint->raster && paint->pixels) {
            const auto& raster=*paint->raster;const auto& pixels=*paint->pixels;
            check(raster.spec.dilation.radiusExact==radius,"staged producer computes unrotated short-axis percent once");
            check(pixels.width<=25 && pixels.height<=25,"GPU compact surface valid dimensions stay bounded");
            for(unsigned y=0;y<pixels.height;++y)for(unsigned x=0;x<pixels.width;++x) {
                const auto sx=raster.x.sampleIndices[x]+full.padding,sy=raster.y.sampleIndices[y]+full.padding;
                bool wrong=false;
                for(unsigned c=0;c<4;++c) {
                    const unsigned expectedByte=sx>=0 && sy>=0 && sx<full.width && sy<full.height?
                        full.bytes[(std::size_t(sy)*full.width+std::size_t(sx))*4+c]:0;
                    const unsigned observed=pixels.bgra[(y*25+x)*4+c];
                    const auto error=observed>expectedByte?observed-expectedByte:expectedByte-observed;
                    compactMaximum=std::max(compactMaximum,error);wrong|=error>1;
                }
                compactWrong+=wrong;
            }
            check(compactWrong==0,"compact GPU ring/color equals independent full-source GPU morphology at original samples");
            save(output/(std::string(test.name)+"-compact.bgra"),pixels.bgra);
        }
        const auto prepared=renderer.rectOutlineCounters();
        hr(renderer.drawScene(draw,{0,0,int(hostWidth),int(hostHeight)},test.dpi));
        const auto warm=renderer.rectOutlineCounters();
        check(warm.bakes==prepared.bakes && warm.uploads==prepared.uploads,
            "identical warm render reuses compact surface without new bake/upload");
        check(warm.liveSurfaces==1 && warm.childVisuals<=289 && warm.nominalBytes<=25*25*4,
            "one logical Rect has one bounded backing and bounded native children");
        hr(DwmFlush());const auto current=capture.read(marker,hostWidth,hostHeight);
        check(current,"owned offscreen WGC frame has current fixture marker");
        unsigned wrong{},maximum{},opaqueWrong{};json firstWrong=json::array();
        if(current) {
            const unsigned firstX=test.centerX<0?0:8,lastX=test.centerX<0?40:312;
            for(unsigned y=16;y<hostHeight;++y)for(unsigned x=firstX;x<lastX;++x) {
                bool mismatch=false;
                for(unsigned c=0;c<3;++c) {
                    const unsigned a=capture.pixels[(std::size_t(y)*hostWidth+x)*4+c];
                    const unsigned b=capture.pixels[(std::size_t(y)*hostWidth+x+pairOffset)*4+c];
                    const auto error=a>b?a-b:b-a;maximum=std::max(maximum,error);mismatch|=error>2;
                }
                if(capture.pixels[(std::size_t(y)*hostWidth+x)*4+3]!=255)++opaqueWrong;
                if(mismatch && firstWrong.size()<16) firstWrong.push_back({{"x",x},{"y",y},
                    {"actualB",capture.pixels[(std::size_t(y)*hostWidth+x)*4]},
                    {"referenceB",capture.pixels[(std::size_t(y)*hostWidth+x+pairOffset)*4]}});
                wrong+=mismatch;
            }
            check(wrong==0,"native compact multi-slice composition matches full reference including seams/rotation/minification");
            check(opaqueWrong==0,"WGC comparison is opaque-background BGR intensity, not direct window alpha");
            save(output/(std::string(test.name)+"-frame.bgra"),capture.pixels);
        }
        save(output/(std::string(test.name)+"-full-reference.bgra"),full.bytes);
        observations.push_back({{"case",test.name},{"width",test.width},{"height",test.height},
            {"radius",radius},{"percent",test.percent},{"syntheticRendererDpi",test.dpi},{"actualHostDpi",GetDpiForWindow(window)},
            {"ratio",test.ratio},{"rotation",test.rotation},{"opacity",test.opacity},{"filter",int(test.filter)},
            {"factory",test.factory},{"marker",marker},{"markerMatched",current},{"compactMaximumError",compactMaximum},
            {"compactWrongPixels",compactWrong},{"nativeMaximumError",maximum},{"nativeWrongPixels",wrong},
            {"firstNativeWrong",firstWrong},{"opaqueAlphaWrong",opaqueWrong},{"referenceWidth",full.width},
            {"referenceHeight",full.height},{"referencePadding",full.padding},{"warmCounters",counters(warm)}});
        // Held CPU observations must not pin a native subtree/backing after the
        // last rendered owner disappears. Other ordinary image owners remain.
        std::vector<RenderItem> empty{background,label};hr(renderer.drawScene(empty,{0,0,int(hostWidth),int(hostHeight)},test.dpi));
        const auto released=renderer.rectOutlineCounters();
        check(released.liveSurfaces==0 && released.childVisuals==0,"off/delete while CPU paint held releases final Rect native owners");
        check(!renderer.rectOutlinePaint(window,77,1),"removed owner has no stale Rect paint lookup");
    }
    const auto summary=json{{"checks",checks},{"failures",failures},{"pid",GetCurrentProcessId()},
        {"width",hostWidth},{"height",hostHeight},{"scope","staged branch and staged-unused producer; independent full GPU source; owned offscreen native WGC"},
        {"tolerances",{{"compactRawByte",1},{"nativeBgr",2}}},{"cases",observations},{"finalRectCounters",counters(renderer.rectOutlineCounters())}};
    std::ofstream report(output/"native-result.json");report.exceptions(std::ios::badbit|std::ios::failbit);report<<summary.dump(2)<<'\n';
    renderer.forgetWindow(window);
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc!=2){std::cerr<<"expected one isolated output directory\n";return 2;}
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);HWND window{};
    try {
        const std::filesystem::path output=argv[1];std::filesystem::create_directories(output);
        const int offscreen=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",
            L"owned compact Rect native verification",WS_POPUP|WS_VISIBLE,offscreen,GetSystemMetrics(SM_YVIRTUALSCREEN),
            hostWidth,hostHeight,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());
        nativeGate(window,output);
    } catch(HRESULT code) {++failures;std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';}
      catch(const winrt::hresult_error& e) {++failures;std::cerr<<"WinRT HRESULT 0x"<<std::hex<<unsigned(e.code().value)<<std::dec<<'\n';}
      catch(const std::exception& e) {++failures;std::cerr<<e.what()<<'\n';}
    if(window)DestroyWindow(window);winrt::uninit_apartment();
    std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
