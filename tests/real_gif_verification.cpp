#include "native/image.hpp"
#include "core/playback.hpp"
#include "native/domains/rendering/renderer.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>

namespace {
void require(bool value,const char* reason) { if (!value) throw std::runtime_error(reason); }
std::vector<std::uint8_t> framePixels(const hud::DecodedImage& image,std::size_t index) {
    const auto& frame=image.frames.at(index);
    const auto& page=image.atlas.at(frame.page);
    std::vector<std::uint8_t> result(std::size_t(image.stride)*image.height);
    for (unsigned y=0;y<image.height;++y)
        std::copy_n(page.pixels.data()+std::size_t(frame.y+y)*page.stride+frame.x*4,image.stride,
                    result.data()+std::size_t(y)*image.stride);
    return result;
}
std::vector<std::uint8_t> read(const std::filesystem::path& path) {
    std::ifstream input(path,std::ios::binary);
    require(static_cast<bool>(input),"reference file missing");
    return {std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
}
}
int wmain(int argc,wchar_t** argv) {
    using namespace hud;
    if (argc!=4) return 1;
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 1;
    int exitCode{};
    HWND window{};
    try {
        const auto evidence=std::filesystem::absolute(argv[3]);
        const auto root=evidence/L"native-assets";
        std::filesystem::create_directories(root);
        std::ofstream report(evidence/L"native.json",std::ios::binary);
        report<<"{\n  \"cases\": [\n";
        window=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",L"Real GIF verification",
            WS_POPUP,0,0,512,512,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        require(window!=nullptr,"create composition window");
        Renderer renderer;
        require(SUCCEEDED(renderer.initialize(window)),"initialize GPU renderer");
        ImageCache originals,managed(root);
        std::vector<RenderItem> items;
        std::vector<std::wstring> storedPaths;
        std::vector<std::vector<std::vector<std::uint8_t>>> expected;
        for (unsigned index=0;index<2;++index) {
            const auto source=std::filesystem::absolute(argv[index+1]);
            const auto original=originals.load(source.wstring());
            const auto asset=managed.load(source.wstring());
            require(original->width==asset->width && original->height==asset->height &&
                original->frames.size()==asset->frames.size() && original->frameEndsMs==asset->frameEndsMs &&
                original->loopCount==asset->loopCount,"internal atlas differs from original GIF metadata");
            require(managed.load(source.wstring())==asset,"identical GIF did not share cached pixels");
            expected.emplace_back();
            const auto timing=read(evidence/(std::to_wstring(index)+L"-delays.bin"));
            require(timing.size()==asset->frames.size()*4,"reference frame count differs");
            for (std::size_t frame=0;frame<asset->frames.size();++frame) {
                const auto name=std::to_wstring(index)+L"-"+std::to_wstring(frame)+L".bgra";
                const auto reference=read(evidence/name);
                const auto pixels=framePixels(*asset,frame);
                require(pixels==reference && framePixels(*original,frame)==reference,
                        "composited GIF pixels differ from independent Pillow reference");
                unsigned delay{}; std::memcpy(&delay,timing.data()+frame*4,4);
                require(asset->frames[frame].delayMs==delay,"frame delay differs from independent reference");
                std::ofstream output(evidence/(L"actual-"+name),std::ios::binary);
                output.write(reinterpret_cast<const char*>(pixels.data()),pixels.size());
                expected.back().push_back(pixels);
            }
            storedPaths.push_back(asset->storagePath);
            const double left=index*160.0;
            const Geometry geometry{{static_cast<int>(left),0,static_cast<int>(left)+128,128},left,0,left+128,128};
            items.push_back({index*2+1,asset,geometry,0});
            items.push_back({index*2+2,asset,geometry,asset->frames.size()-1});
            if (index) report<<",\n";
            report<<"    {\"index\":"<<index<<",\"width\":"<<asset->width<<",\"height\":"<<asset->height
                <<",\"frames\":"<<asset->frames.size()<<",\"durationMs\":"<<asset->durationMs
                <<",\"sourceBytes\":"<<std::filesystem::file_size(source)
                <<",\"decodedBytes\":"<<asset->decodedBytes()
                <<",\"storedBytes\":"<<std::filesystem::file_size(asset->storagePath)
                <<",\"exactPixelsAndTiming\":true}";
        }
        require(SUCCEEDED(renderer.drawScene(items,{0,0,512,256},96)),"draw real GIF scene");
        const auto uploads=renderer.submissions(),draws=renderer.bitmapDrawCalls();
        require(renderer.resourceCounts().imageAssets==2,"two distinct GIFs should share across four objects");
        for (unsigned fps:{24u,60u,144u}) {
            std::array<Playback,4> playback;
            playback[1].speed=2; playback[3].speed=.5;
            for (unsigned tick=0;tick<fps*2;++tick) {
                for (unsigned index=0;index<4;++index) {
                    playback[index].advance(1000.0/fps,items[index].image->durationMs,0);
                    items[index].frame=playback[index].frame(items[index].image->frameEndsMs);
                }
                require(SUCCEEDED(renderer.drawScene(items,{0,0,512,256},96)),"real GIF frame transition failed");
            }
        }
        require(renderer.submissions()==uploads && renderer.bitmapDrawCalls()==draws,
                "real GIF playback performed pixel upload/redraw");
        items.clear();
        require(SUCCEEDED(renderer.drawScene({}, {0,0,1,1},96)),"clear real GIF scene");
        managed.collect(storedPaths);
        require(managed.liveBytes()==0,"real GIF CPU images retained after scene removal");
        for (unsigned index=0;index<2;++index) {
            ImageCache cold(root);
            const auto reloaded=cold.load(storedPaths[index]);
            for (std::size_t frame=0;frame<reloaded->frames.size();++frame)
                require(framePixels(*reloaded,frame)==expected[index][frame],"cold compressed atlas pixel mismatch");
        }
        managed.collect({});
        for (const auto& path:storedPaths) require(!std::filesystem::exists(path),"unreferenced real GIF disk asset retained");
        report<<"\n  ],\n  \"gpuAssetsShared\":true,\n  \"noPlaybackPixelUploads\":true,\n  \"coldReloadVerified\":true,\n  \"cpuGpuDiskCleanupVerified\":true\n}\n";
        std::cout<<"Both real GIFs match independent pixels/timing; sharing, playback, cold reload and cleanup passed\n";
    } catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; exitCode=1; }
      catch (const std::wstring& error) { std::wcerr<<error<<'\n'; exitCode=1; }
      catch (HRESULT error) { std::cerr<<"HRESULT 0x"<<std::hex<<static_cast<unsigned long>(error)<<'\n'; exitCode=1; }
    if (window) DestroyWindow(window);
    CoUninitialize();
    return exitCode;
}
