#pragma once
#include "native/domains/rendering/renderer.hpp"
#include "native/domains/editor/group_outline.hpp"
#include "owned_capture.hpp"
#include "third_party/nlohmann/json.hpp"
#include <dwmapi.h>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace rect_production {
using namespace hud;
using nlohmann::json;
inline constexpr unsigned width=960,height=400,swapOffset=320,surfaceOffset=640;
inline unsigned checks{},failures{};
inline void check(bool condition,const char* text) {
    ++checks;if(!condition){++failures;std::cerr<<"FAIL "<<text<<'\n';}
}
inline void hr(HRESULT value) {if(FAILED(value))throw value;}
inline void save(const std::filesystem::path& path,std::span<const std::uint8_t> bytes) {
    std::ofstream stream(path,std::ios::binary);stream.exceptions(std::ios::badbit|std::ios::failbit);
    stream.write(reinterpret_cast<const char*>(bytes.data()),std::streamsize(bytes.size()));
}
inline void report(const std::filesystem::path& path,const json& value) {
    std::ofstream stream(path);stream.exceptions(std::ios::badbit|std::ios::failbit);stream<<value.dump(2)<<'\n';
}
inline std::shared_ptr<DecodedImage> image(unsigned w,unsigned h,const std::vector<std::uint8_t>& pixels,bool atlas=false) {
    auto value=std::make_shared<DecodedImage>();value->width=w;value->height=h;value->stride=w*4;
    if(atlas){value->atlas.push_back({w,h,w*4,pixels});value->frames.push_back({0,0,0,0});}
    else value->pixels=pixels;
    return value;
}
inline RenderItem quad(std::uint64_t id,std::shared_ptr<const DecodedImage> source,
    double x,double y,double w,double h,double dpi=96) {
    RenderItem item{};item.id=id;item.part=5;item.image=std::move(source);
    item.geometry.window={0,0,int(width),int(height)};const auto factor=dpi/96;
    item.geometry.left=x/factor;item.geometry.top=y/factor;
    item.geometry.right=(x+w)/factor;item.geometry.bottom=(y+h)/factor;
    return item;
}
inline RenderItem label(unsigned marker,double dpi=96) {
    std::vector<std::uint8_t> code(32);
    for(unsigned bit=0;bit<8;++bit){for(unsigned c=0;c<3;++c)code[bit*4+c]=(marker&(1u<<bit))?255:0;code[bit*4+3]=255;}
    auto item=quad(91,image(8,1,code),0,0,8,4,dpi);item.filterMode=ImageFilterMode::Nearest;return item;
}
inline RenderItem background(double dpi=96) {
    auto item=quad(90,image(1,1,{0,0,0,255}),0,0,width,height,dpi);item.filterMode=ImageFilterMode::Nearest;return item;
}
inline json counters(const RectOutlineCounters& c) {
    return {{"auxBakes",c.bakes},{"uploads",c.uploads},{"fullBakes",c.fullBakes},
        {"surfaceCreates",c.surfaceCreates},{"spanBlits",c.spanBlits},{"uniqueFullSurfaces",c.liveSurfaces},
        {"extraNativePatches",c.childVisuals},{"nominalBytes",c.nominalBytes},
        {"fullNominalBytes",c.fullNominalBytes},{"auxNominalBytes",c.auxNominalBytes},
        {"workspaceNominalBytes",c.workspaceNominalBytes},{"diagnosticCpuReadbackBytes",c.cpuReadbackBytes},
        {"idleFullBytes",c.idleFullBytes}};
}
inline bool samePreparation(const RectOutlineCounters& a,const RectOutlineCounters& b) {
    return a.bakes==b.bakes && a.uploads==b.uploads && a.fullBakes==b.fullBakes &&
        a.surfaceCreates==b.surfaceCreates && a.spanBlits==b.spanBlits;
}
inline json compare(const std::vector<std::uint8_t>& pixels,unsigned first,unsigned second,
    unsigned firstX=8,unsigned lastX=312) {
    unsigned maximum{},wrong{};json examples=json::array();
    // Original native gate coordinates are preserved, including its marker band.
    for(unsigned y=16;y<height;++y)for(unsigned x=firstX;x<lastX;++x){
        unsigned error{};for(unsigned c=0;c<3;++c)error=std::max(error,unsigned(std::abs(
            int(pixels[(std::size_t(y)*width+x+first)*4+c])-int(pixels[(std::size_t(y)*width+x+second)*4+c]))));
        maximum=std::max(maximum,error);if(error>2){++wrong;if(examples.size()<16)examples.push_back({{"x",x},{"y",y},{"error",error}});}
    }
    return {{"maximumBgrError",maximum},{"wrongPixels",wrong},{"firstWrong",examples}};
}
template<class Run> int program(int argc,wchar_t** argv,const wchar_t* title,Run run) {
    if(argc!=2)return 2;SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);HWND window{};
    try{
        const std::filesystem::path output=argv[1];std::filesystem::create_directories(output);
        const auto right=GetSystemMetrics(SM_XVIRTUALSCREEN)+GetSystemMetrics(SM_CXVIRTUALSCREEN)+128;
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW|WS_EX_NOACTIVATE,L"STATIC",title,
            WS_POPUP|WS_VISIBLE,right,GetSystemMetrics(SM_YVIRTUALSCREEN),width,height,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(!window)throw HRESULT_FROM_WIN32(GetLastError());run(window,output);
    }catch(HRESULT value){++failures;std::cerr<<"HRESULT 0x"<<std::hex<<unsigned(value)<<std::dec<<'\n';}
     catch(const winrt::hresult_error& value){++failures;std::cerr<<"WinRT 0x"<<std::hex<<unsigned(value.code().value)<<std::dec<<'\n';}
     catch(const std::exception& value){++failures;std::cerr<<value.what()<<'\n';}
    if(window)check(DestroyWindow(window)!=FALSE,"owned HWND DestroyWindow returns success");
    winrt::uninit_apartment();std::cout<<"CHECKS "<<checks<<" FAILURES "<<failures<<'\n';return failures?1:0;
}
}
