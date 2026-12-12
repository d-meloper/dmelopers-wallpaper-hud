#include "native/domains/rendering/renderer.hpp"
#include "native/domains/rendering/rectangle.hpp"
#include "native/domains/rendering/text_runtime.hpp"
#include "owned_capture.hpp"
#include "third_party/nlohmann/json.hpp"
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <iostream>
using namespace hud;
namespace {
constexpr unsigned width=960,height=400;
void hr(HRESULT value){if(FAILED(value))throw value;}
RenderItem placed(std::uint64_t id,std::shared_ptr<const DecodedImage> source,double x,double y,double w,double h) {
    RenderItem r{};r.id=id;r.image=std::move(source);r.geometry.window={0,0,960,400};
    r.geometry.left=x;r.geometry.top=y;r.geometry.right=x+w;r.geometry.bottom=y+h;return r;
}
std::shared_ptr<DecodedImage> sprite() {
    auto image=std::make_shared<DecodedImage>();image->width=image->height=24;image->stride=96;image->pixels.resize(24*24*4);
    for(unsigned y=0;y<24;++y)for(unsigned x=0;x<24;++x){
        const unsigned a=(x<2 || y<2 || x>21 || y>21)?0:((x+y)%7==0?96:255);
        auto* p=image->pixels.data()+(y*24+x)*4;p[0]=std::uint8_t(a*3/4);p[1]=std::uint8_t(a/2);p[2]=std::uint8_t(a/4);p[3]=std::uint8_t(a);
    }return image;
}
std::shared_ptr<DecodedImage> animatedAtlas() {
    auto image=std::make_shared<DecodedImage>();image->width=image->height=24;image->stride=96;
    AtlasPage page{48,24,48*4,{}};page.pixels.resize(48*24*4);
    for(unsigned y=0;y<24;++y)for(unsigned x=0;x<48;++x){const unsigned phase=x/24;
        const unsigned a=(x%24>2 && x%24<21 && y>2 && y<21)?255:0;
        auto* p=page.pixels.data()+(y*48+x)*4;p[0]=std::uint8_t(phase?a:a/4);p[1]=std::uint8_t(a/2);p[2]=std::uint8_t(phase?a/4:a);p[3]=std::uint8_t(a);}
    image->atlas.push_back(std::move(page));image->frames.push_back({0,0,0,80});image->frames.push_back({0,24,0,80});
    return image;
}
void run(HWND window,const std::filesystem::path& out) {
    RenderingSystem renderer;hr(renderer.initialize(window));rect_fixture::OwnedCapture capture(window);
    auto body=sprite(),gif=animatedAtlas();
    auto black=std::make_shared<DecodedImage>();black->width=black->height=1;black->stride=4;black->pixels={0,0,0,255};
    auto backdrop=placed(90,black,0,0,960,400);backdrop.part=5;backdrop.filterMode=ImageFilterMode::Nearest;
    auto original=placed(1,body,48.37,48.19,90,90);original.outline=OutlineStyle{0xffc060,2};original.outlineRasterScale={3.75,3.75};
    original.geometry.rotation=13.25;original.geometry.pivotPixels={93.37,93.19};
    auto shadow=original;shadow.part=32;shadow.outline.reset();shadow.shadow.enabled=true;shadow.shadow.opacity=.6;
    shadow.shadow.color=0x303060;shadow.shadow.blur=2.3;shadow.shadow.spread=.7;shadow.shadow.distance=3;shadow.shadow.angle=40;shadow.shadowRasterScale=1;
    auto nine=placed(2,body,220.23,52.41,160,80);nine.outline=OutlineStyle{0x70ffa0,2};
    nine.nineSlice={true,3,3,3,3,1.5};nine.outlineRasterScale={160.0/24,80.0/24};nine.shadowRasterScale=1;
    nine.cropLeft=.15;nine.cropBottom=.1;nine.flipX=true;
    auto animated=placed(3,gif,44.17,246.29,120,84);animated.outline=OutlineStyle{0xe0d0ff,1.25};
    animated.outlineRasterScale={5,3.5};animated.cropRight=.1;animated.flipY=true;
    auto rectangle=SceneObject::create(4);rectangle.basic.rectangle=RectangleComponent{110,50,0x60a0d0,.7,false};
    rectangle.object.width=110;rectangle.object.height=50;auto world=rectangle.object;world.x=300.31;world.y=110.43;world.rotation=-9.5;
    const Screen screen{{0,0,960,400},96};const auto fill=rectangleRenderItem(rectangle,world,screen,.8f);
    if(!fill)throw E_FAIL;
    TextComponent text;text.content=L"HUD 한글";text.fontSize=26;text.width=190;text.height=62;text.opacity=.85;
    text.sizeMode=TextSizeMode::Fixed;text.outline={true,1.3,.8,0x40e040};text.shadow.enabled=true;
    text.shadow.opacity=.35;text.shadow.blur=1.5;text.shadow.distance=2;text.shadow.spread=.4;
    std::shared_ptr<const PreparedText> prepared;std::wstring warning;hr(prepareText(text,prepared,warning));
    RenderItem glyph{};glyph.id=5;glyph.part=8;glyph.text=prepared;glyph.textRasterScale=1.25;
    glyph.geometry.window={0,0,960,400};glyph.geometry.left=414.21;glyph.geometry.top=164.37;
    glyph.geometry.right=glyph.geometry.left+prepared->width*1.25;glyph.geometry.bottom=glyph.geometry.top+prepared->height*1.25;
    glyph.geometry.rotation=7.25;glyph.geometry.pivotPixels={glyph.geometry.left,glyph.geometry.top};
    nlohmann::json observations=nlohmann::json::array();
    for(unsigned phase=0;phase<2;++phase){const unsigned marker=0xd0+phase;
        auto code=std::make_shared<DecodedImage>();code->width=8;code->height=1;code->stride=32;code->pixels.resize(32);
        for(unsigned bit=0;bit<8;++bit){for(unsigned c=0;c<3;++c)code->pixels[bit*4+c]=(marker&(1u<<bit))?255:0;code->pixels[bit*4+3]=255;}
        auto label=placed(91,code,0,0,8,4);label.part=5;label.filterMode=ImageFilterMode::Nearest;
        animated.frame=phase;
        auto alias=original;alias.id=11;alias.part=16;alias.geometry.left+=560;alias.geometry.right+=560;alias.geometry.pivotPixels.x+=560;
        auto aliasShadow=shadow;aliasShadow.id=11;aliasShadow.part=48;aliasShadow.geometry.left+=560;aliasShadow.geometry.right+=560;aliasShadow.geometry.pivotPixels.x+=560;
        auto glyphAlias=glyph;glyphAlias.id=15;glyphAlias.part=24;glyphAlias.geometry.left+=300;glyphAlias.geometry.right+=300;glyphAlias.geometry.pivotPixels.x+=300;
        std::vector<RenderItem> draw{backdrop,shadow,aliasShadow,original,alias,nine,animated,*fill,glyph,glyphAlias,label};
        hr(renderer.drawScene(draw,{0,0,960,400},96));hr(DwmFlush());const bool current=capture.read(marker,width,height);
        if(!current)throw HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        const auto path=out/(L"existing-"+std::to_wstring(phase)+L".bgra");std::ofstream raw(path,std::ios::binary);
        raw.exceptions(std::ios::badbit|std::ios::failbit);raw.write(reinterpret_cast<const char*>(capture.pixels.data()),std::streamsize(capture.pixels.size()));
        const auto counts=renderer.resourceCounts();observations.push_back({{"phase",phase},{"marker",marker},{"markerMatched",current},
            {"bitmapDrawCalls",renderer.bitmapDrawCalls()},{"submissions",renderer.submissions()},{"commits",renderer.compositionCommits()},
            {"images",counts.imageAssets},{"swapchains",counts.swapchains},{"atlasPages",counts.atlasPages}});
    }
    hr(renderer.drawScene({}, {0,0,960,400},96));renderer.forgetWindow(window);
    std::ofstream report(out/"existing-result.json");report.exceptions(std::ios::badbit|std::ios::failbit);
    report<<nlohmann::json{{"pid",GetCurrentProcessId()},{"frames",observations},{"fontFamily","Segoe UI"},
        {"preparedTextSize",{prepared->width,prepared->height}},
        {"scope","same workload fresh before/current ABI comparison: image original+outline/shadow/crop/NineSlice/atlas-frame rendering/glyph-outline/fill; no GIF decoder, full Probe or performance pass"}}.dump(2)<<'\n';
}
}
int wmain(int argc,wchar_t** argv){
    if(argc!=2)return 2;SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);HWND window{};int result{};
    try{std::filesystem::path out=argv[1];std::filesystem::create_directories(out);
        const auto offscreen=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",L"owned existing render comparison",
            WS_POPUP|WS_VISIBLE,offscreen,GetSystemMetrics(SM_YVIRTUALSCREEN),960,400,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());run(window,out);}
    catch(HRESULT code){result=1;std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(code)<<std::dec<<'\n';}
    catch(const winrt::hresult_error& e){result=1;std::cerr<<"WinRT HRESULT 0x"<<std::hex<<unsigned(e.code().value)<<std::dec<<'\n';}
    catch(const std::exception& e){result=1;std::cerr<<e.what()<<'\n';}
    if(window)DestroyWindow(window);winrt::uninit_apartment();return result;
}
