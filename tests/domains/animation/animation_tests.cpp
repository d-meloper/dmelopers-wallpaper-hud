#include "native/image.hpp"
#include "native/image_assets.hpp"
#include "native/domains/rendering/renderer.hpp"
#include "native/playback_driver.hpp"
#include "native/domains/persistence/state_resources.hpp"

#include <array>
#include <cstring>
#include <iterator>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {
int failures{};
void check(bool value, std::string_view name) {
    if (!value) { std::cerr << "FAIL: " << name << '\n'; ++failures; }
}
struct Frame {
    unsigned x{}, y{}, width{}, height{}, delay{}, disposal{1};
    std::vector<unsigned char> pixels;
};

// Independent, minimal GIF89a fixture writer. Clearing the LZW dictionary before
// every pixel keeps 3-bit codes and makes the expected composited pixels explicit.
void gif(const std::filesystem::path& path, unsigned width, unsigned height,
         const std::vector<Frame>& frames, int repeat = 0) {
    std::ofstream out(path, std::ios::binary);
    auto byte = [&](unsigned value) { out.put(static_cast<char>(value)); };
    auto word = [&](unsigned value) { byte(value & 255); byte(value >> 8); };
    out.write("GIF89a", 6); word(width); word(height); byte(0x81); byte(0); byte(0);
    constexpr unsigned char palette[]{0,0,0, 255,0,0, 0,255,0, 0,0,255};
    out.write(reinterpret_cast<const char*>(palette), sizeof(palette));
    if (repeat >= 0) {
        byte(0x21); byte(0xff); byte(11); out.write("NETSCAPE2.0", 11);
        byte(3); byte(1); word(static_cast<unsigned>(repeat)); byte(0);
    }
    for (const auto& frame : frames) {
        byte(0x21); byte(0xf9); byte(4); byte((frame.disposal << 2) | 1);
        word(frame.delay); byte(0); byte(0);
        byte(0x2c); word(frame.x); word(frame.y); word(frame.width); word(frame.height); byte(0);
        byte(2);
        std::vector<unsigned char> compressed;
        unsigned bits{}, held{};
        auto code = [&](unsigned value) {
            held |= value << bits; bits += 3;
            while (bits >= 8) { compressed.push_back(static_cast<unsigned char>(held)); held >>= 8; bits -= 8; }
        };
        for (auto value : frame.pixels) { code(4); code(value); }
        code(5);
        if (bits) compressed.push_back(static_cast<unsigned char>(held));
        for (std::size_t first = 0; first < compressed.size();) {
            const auto count = std::min<std::size_t>(255, compressed.size() - first);
            byte(static_cast<unsigned>(count));
            out.write(reinterpret_cast<const char*>(compressed.data() + first), count);
            first += count;
        }
        byte(0);
    }
    byte(0x3b);
}

unsigned pixel(const hud::DecodedImage& image, unsigned frame, unsigned x, unsigned y) {
    const auto& cell = image.frames.at(frame);
    const auto& page = image.atlas.at(cell.page);
    const auto* p = page.pixels.data() + std::size_t(cell.y + y) * page.stride + (cell.x + x) * 4;
    return (unsigned(p[3]) << 24) | (unsigned(p[2]) << 16) | (unsigned(p[1]) << 8) | p[0];
}
}

int main() {
    using namespace hud;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    const auto directory = std::filesystem::temp_directory_path() /
        (L"WallpaperHUD-animation-" + std::to_wstring(GetCurrentProcessId()) + L"-한글 😶");
    std::filesystem::create_directories(directory);
    try {
        const auto path = directory / L"원본.gif";
        gif(path, 3, 2, {
            {0,0,3,2,3,1,{1,1,1,1,1,1}},
            {1,0,1,1,7,2,{2}},
            {0,1,1,1,11,3,{3}},
            {2,1,1,1,5,1,{2}}
        });
        ImageCache cache;
        auto image = cache.load(path.wstring());
        check(image->width == 3 && image->height == 2 && image->frames.size() == 4 &&
              image->frameEndsMs == std::vector<double>({30,100,210,260}), "original resolution, variable delays, no repeated cells");
        check(image->loopCount == 0 && image->pixels.empty(), "infinite loop metadata and single atlas pixel store");
        check(pixel(*image,0,0,0) == 0xffff0000 && pixel(*image,1,1,0) == 0xff00ff00 &&
              pixel(*image,1,0,0) == 0xffff0000, "partial frame preserves previous pixels");
        check(pixel(*image,2,1,0) == 0 && pixel(*image,2,0,1) == 0xff0000ff,
              "disposal 2 restores transparent background");
        check(pixel(*image,3,0,1) == 0xffff0000 && pixel(*image,3,2,1) == 0xff00ff00,
              "disposal 3 restores previous canvas");
        const auto copyPath = directory / L"사본.gif";
        std::filesystem::copy_file(path, copyPath);
        auto shared = cache.load(copyPath.wstring());
        check(shared == image && cache.load(path.wstring()) == image, "same GIF shares across paths");

        Playback normal, fast;
        fast.speed = 2;
        normal.advance(50, image->durationMs, 0); fast.advance(50, image->durationMs, 0);
        check(normal.frame(image->frameEndsMs) == 1 && fast.frame(image->frameEndsMs) == 2,
              "independent object playback speed with shared pixels");
        normal.speed = 0; normal.advance(1000, image->durationMs, 0);
        check(normal.positionMs == 50, "pause retains phase");
        normal.speed = .5; normal.advance(100, image->durationMs, 0);
        check(normal.positionMs == 100, "speed change keeps phase");
        Playback finite;
        finite.advance(1000, image->durationMs, 2);
        check(finite.finished && finite.frame(image->frameEndsMs) == 3, "finite loops hold last frame");
        const std::array<double, 4> ends{0,30,30,100};
        check(Playback{}.frame(ends) == 1, "zero-delay intermediate frame is not stretched");
        for (unsigned fps : {15u, 24u, 30u, 60u, 144u}) {
            Playback sampled;
            const double delta = 1000.0 / fps;
            for (unsigned tick = 0; tick < fps; ++tick) sampled.advance(delta, 5000, 0);
            check(std::abs(sampled.positionMs - 1000) < 1e-7, "project FPS preserves one second of playback");
        }
        check(!Playback::validSpeed(-1) && !Playback::validSpeed(std::numeric_limits<double>::infinity()) &&
              Playback::validSpeed(0) && PlaybackSettings::valid(60), "invalid playback settings rejected");
        check(!PlaybackSettings::valid(14) && PlaybackSettings::valid(15) && PlaybackSettings::valid(144) &&
            !PlaybackSettings::valid(145) && PlaybackSettings{}.framesPerSecond==60,"new FPS limits and default");
        check(PlaybackSettings::normalizeSavedFps(1)==15 && PlaybackSettings::normalizeSavedFps(240)==144 &&
            PlaybackSettings::normalizeSavedFps(60)==60 && !PlaybackSettings::normalizeSavedFps(0) &&
            !PlaybackSettings::normalizeSavedFps(241),"old FPS bounds normalize without admitting corrupt saved values");

        PlaybackDriver driver;
        driver.configure(PlaybackSettings::maximumFps, true);
        check(WaitForSingleObject(driver.handle(), 1000) == WAIT_OBJECT_0, "project waitable playback clock fires");
        driver.configure(30, false);
        check(WaitForSingleObject(driver.handle(), 50) == WAIT_TIMEOUT, "idle playback clock stays stopped");

        HWND window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW, L"STATIC", L"HUD animation test",
            WS_POPUP, 0,0,80,80, nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        check(window != nullptr, "native composition host");
        {
            Renderer renderer;
            check(SUCCEEDED(renderer.initialize(window)), "GPU renderer initialization");
            const Geometry geometry{{0,0,60,40},0,0,60,40};
            std::array<RenderItem,2> items{{{1,image,geometry,0},{2,shared,geometry,2}}};
            check(SUCCEEDED(renderer.drawScene(items,{0,0,60,40},96)), "same atlas, different frames draw together");
            const auto uploads = renderer.submissions(), draws = renderer.bitmapDrawCalls();
            check(renderer.resourceCounts().imageAssets == 1 && renderer.resourceCounts().atlasPages == 0,
                  "two scaled GIF objects share one decoded image without uploading its atlas");
            for (unsigned tick = 0; tick < 120; ++tick) {
                items[0].frame = tick % image->frames.size();
                items[1].frame = (tick + 1) % image->frames.size();
                check(SUCCEEDED(renderer.drawScene(items,{0,0,60,40},96)), "cached atlas frame transition");
            }
            // The first pass creates one canonical raster for each frame. The
            // initial draw already visited frames 0 and 2; playback visits 1 and 3.
            const auto warmedUploads = renderer.submissions(), warmedDraws = renderer.bitmapDrawCalls();
            check(warmedUploads == uploads + image->frames.size() - 2 &&
                  warmedDraws == draws + image->frames.size() - 2,
                  "first visit creates each remaining frame raster exactly once");
            for (unsigned tick = 0; tick < 120; ++tick) {
                items[0].frame = tick % image->frames.size();
                items[1].frame = (tick + 1) % image->frames.size();
                const int offset = static_cast<int>(tick % 4);
                items[0].geometry.window = {offset,0,60+offset,40};
                items[1].geometry.window = {3-offset,0,63-offset,40};
                check(SUCCEEDED(renderer.drawScene(items,{0,0,64,40},96)),
                      "cached atlas frames move without regenerating rasters");
            }
            check(renderer.submissions() == warmedUploads && renderer.bitmapDrawCalls() == warmedDraws,
                  "repeated playback and position changes reuse cached frame rasters");
            const auto second=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",L"second placement layer",WS_POPUP,0,0,80,80,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            check(second!=nullptr,"second native placement host");
            std::array<RenderLayer,2> layers{{{window,std::span(items.data(),1),{0,0,60,40}},
                {second,std::span(items.data()+1,1),{0,0,60,40}}}};
            check(SUCCEEDED(renderer.drawLayers(layers,96)) && renderer.resourceCounts().d3dDevices==1 &&
                  renderer.resourceCounts().imageAssets==1 && renderer.submissions()==warmedUploads &&
                  renderer.bitmapDrawCalls()==warmedDraws,
                  "placement layers share the decoded GIF and cached frame rasters");
            check(SUCCEEDED(renderer.drawScene(items,{0,0,64,40},96)) &&
                  renderer.submissions()==warmedUploads && renderer.bitmapDrawCalls()==warmedDraws,
                  "moving objects back releases the unused composition target without raster regeneration");
            layers={}; DestroyWindow(second);
            std::weak_ptr<const DecodedImage> lifetime = image;
            image.reset(); shared.reset();
            items = {};
            check(!lifetime.expired(), "renderer retains in-use asset");
            check(SUCCEEDED(renderer.drawScene({}, {0,0,1,1},96)), "remove final object");
            check(lifetime.expired() && cache.liveBytes() == 0 && renderer.resourceCounts().atlasPages == 0 &&
                  renderer.resourceCounts().imageAssets == 0, "last object releases CPU and GPU atlas; cache has no strong owner");
            // Repeat the complete lifecycle to catch accidental retention.
            for (unsigned repeat = 0; repeat < 20; ++repeat) {
                auto reloaded = cache.load(path.wstring());
                std::weak_ptr<const DecodedImage> weak = reloaded;
                const RenderItem item{1,reloaded,geometry,1};
                check(SUCCEEDED(renderer.drawScene(std::span(&item,1),{0,0,60,40},96)), "reload atlas lifecycle");
                reloaded.reset();
                check(SUCCEEDED(renderer.drawScene({}, {0,0,1,1},96)), "clear reloaded GPU atlas");
                // item still owns CPU pixels until the end of this iteration.
                check(renderer.resourceCounts().imageAssets == 0, "GPU asset count returns to zero each cycle");
            }
            check(cache.liveBytes() == 0, "all lifecycle CPU allocations released");
        }
        DestroyWindow(window);

        gif(path,512,512,{{0,0,512,512,1,1,std::vector<unsigned char>(512*512,1)},
                          {0,0,512,512,2,1,std::vector<unsigned char>(512*512,2)}},1);
        image = cache.load(path.wstring());
        check(image->width == 512 && image->height == 512 && image->frames.size() == 2 &&
              image->frames[0].delayMs == 10 && image->frames[1].delayMs == 20 && image->loopCount == 2,
              "512px original resolution and short delays preserved");
        const auto changed = cache.load(copyPath.wstring());
        check(changed != image && changed->width == 3, "replaced file never changes another object's asset");
        std::stop_source stop; stop.request_stop();
        bool stopped = false;
        try { cache.load(path.wstring(), stop.get_token()); } catch (const std::wstring&) { stopped = true; }
        check(stopped, "canceled image request does not decode or retain pixels");
        image.reset();

        const auto poolRoot=directory/L"managed",external=directory/L"import.gif",alias=directory/L"alias.gif";
        std::filesystem::copy_file(path,external); std::filesystem::copy_file(path,alias);
        // This isolated store has no durable scene/catalog references. Register
        // both readable domains before asking the conservative profile GC to run.
        registerProfileResources(directory,"scene",{},0,true);
        registerProfileResources(directory,"library",{},0,true);
        ImageCache pool(poolRoot);
        auto owned=pool.load(external.wstring());
        auto sharedOwned=pool.load(alias.wstring());
        const auto stored=std::filesystem::path(owned->storagePath);
        const auto packedBytes=std::filesystem::file_size(stored);
        check(owned==sharedOwned && stored.parent_path()==poolRoot && packedBytes<owned->decodedBytes()/4,
              "lossless compressed atlas stored once by original content hash");
        std::cout << "Managed fixture: " << owned->decodedBytes() << " decoded bytes -> " << packedBytes << " stored bytes (including timing metadata)\n";
        pool.collect({});
        check(std::filesystem::exists(stored), "live image lease prevents disk GC");
        owned.reset(); sharedOwned.reset();
        const std::array<std::wstring,1> pin{stored.wstring()};
        pool.collect(pin);
        check(pool.liveBytes()==0 && std::filesystem::exists(stored), "saved scene pins disk asset without retaining CPU pixels");
        std::filesystem::remove(external); std::filesystem::remove(alias);
        {
            ImageCache cold(poolRoot);
            auto restored=cold.load(stored.wstring());
            check(restored->width==512 && restored->frames[0].delayMs==10 && restored->frames[1].delayMs==20 &&
                  pixel(*restored,0,0,0)==0xffff0000 && pixel(*restored,1,511,511)==0xff00ff00,
                  "restart restores original pixels and timing after external GIF files are removed");
        }
        {
            std::fstream file(stored,std::ios::binary|std::ios::in|std::ios::out);
            file.seekg(-1,std::ios::end); char byte{}; file.get(byte);
            file.seekp(-1,std::ios::end); file.put(byte^0x40);
        }
        bool corruptRejected=false;
        try { ImageCache cold(poolRoot); cold.load(stored.wstring()); } catch (...) { corruptRejected=true; }
        check(corruptRejected, "corrupt compressed atlas fails integrity validation");
        auto repaired=pool.load(path.wstring());
        check(pixel(*repaired,1,0,0)==0xff00ff00, "selecting original repairs a damaged internal asset");
        repaired.reset();
        const auto foreign=poolRoot/L"keep.txt";
        { std::ofstream file(foreign); file<<"foreign data"; }
        const auto liveTemporary=poolRoot/(L".pending-DHUDIMG1-"+std::to_wstring(GetCurrentProcessId())+L"-999999");
        const auto abandonedTemporary=poolRoot/L".pending-DHUDIMG1-4294967295-999999";
        { std::ofstream file(liveTemporary); file<<"live import"; }
        { std::ofstream file(abandonedTemporary); file<<"abandoned import"; }
        pool.collect({});
        check(!std::filesystem::exists(stored) && std::filesystem::exists(foreign),
              "unreferenced source and atlas file removed; unrelated files preserved");
        check(std::filesystem::exists(liveTemporary) && std::filesystem::exists(abandonedTemporary),
              "GC preserves unknown legacy pending files regardless of the filename's claimed process ID");

        const auto bitmapPath=directory/L"original.bmp";
        {
            BITMAPFILEHEADER file{}; file.bfType=0x4d42; file.bfOffBits=sizeof(file)+sizeof(BITMAPINFOHEADER);
            file.bfSize=file.bfOffBits+64*64*4;
            BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=info.biHeight=64;
            info.biPlanes=1; info.biBitCount=32;
            const std::vector<DWORD> pixels(64*64,0xff2468ac);
            std::ofstream output(bitmapPath,std::ios::binary);
            output.write(reinterpret_cast<const char*>(&file),sizeof(file));
            output.write(reinterpret_cast<const char*>(&info),sizeof(info));
            output.write(reinterpret_cast<const char*>(pixels.data()),pixels.size()*sizeof(DWORD));
        }
        auto bitmap=pool.load(bitmapPath.wstring());
        const auto staticHost=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"static normal layer",WS_POPUP,0,0,64,64,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        const auto staticTop=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP,L"STATIC",L"static top layer",WS_POPUP,0,0,64,64,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        {
            Renderer renderer; check(SUCCEEDED(renderer.initialize(staticHost)),"static placement renderer");
            const std::array<RenderItem,2> items{{{1,bitmap,{{0,0,64,64},0,0,64,64},0},{2,bitmap,{{0,0,64,64},0,0,64,64},0}}};
            const std::array<RenderLayer,2> layers{{{staticHost,std::span(items.data(),1),{0,0,64,64}},
                {staticTop,std::span(items.data()+1,1),{0,0,64,64}}}};
            check(SUCCEEDED(renderer.drawLayers(layers,96)) && renderer.resourceCounts().swapchains==1 && renderer.resourceCounts().imageAssets==1 && renderer.bitmapDrawCalls()==1,
                  "static images across different placement windows share one swapchain and pixel upload");
            check(SUCCEEDED(renderer.drawLayers({},96)) && renderer.resourceCounts().swapchains==0,"removing all placement windows releases the static GPU asset");
        }
        DestroyWindow(staticTop); DestroyWindow(staticHost);
        const auto bitmapStored=std::filesystem::path(bitmap->storagePath);
        const auto expectedBitmap=bitmap->pixels;
        check(std::filesystem::file_size(bitmapStored)<std::filesystem::file_size(bitmapPath), "static BMP internal copy is compressed");
        bitmap.reset(); std::filesystem::remove(bitmapPath);
        {
            ImageCache cold(poolRoot);
            const auto restored=cold.load(bitmapStored.wstring());
            check(restored->pixels==expectedBitmap && restored->width==64 && restored->height==64,
                  "static image original resolution and exact pixels survive internal reload");
        }
        {
            const auto currentSource=readImageAssetSource(bitmapStored);
            check(currentSource && !currentSource->bytes.empty(),"current static container exposes its exact source");
            std::ifstream current(bitmapStored,std::ios::binary);
            std::vector<char> oldBytes((std::istreambuf_iterator<char>(current)),std::istreambuf_iterator<char>());
            constexpr std::size_t nameSizeOffset=8+32, digestSize=32;
            unsigned nameUnits{};
            if (oldBytes.size()<=nameSizeOffset+sizeof(nameUnits)) throw std::runtime_error("Missing managed image name header");
            std::memcpy(&nameUnits,oldBytes.data()+nameSizeOffset,sizeof(nameUnits));
            const auto digestOffset=nameSizeOffset+sizeof(nameUnits)+nameUnits*sizeof(wchar_t)+5*sizeof(unsigned);
            if (oldBytes.size()<=digestOffset+digestSize) throw std::runtime_error("Missing managed image digest and source");
            oldBytes[7]='1';
            oldBytes.erase(oldBytes.begin()+digestOffset,oldBytes.begin()+digestOffset+digestSize);
            const auto previous=directory/L"obsolete-container"/bitmapStored.filename();
            std::filesystem::create_directories(previous.parent_path());
            {
                std::ofstream output(previous,std::ios::binary);
                output.write(oldBytes.data(),oldBytes.size());
            }
            bool rejected=false,sourceRejected=false;
            try {readImageAsset(previous,{});} catch (const std::wstring&) {rejected=true;}
            try {readImageAssetSource(previous);} catch (const std::wstring&) {sourceRejected=true;}
            check(rejected && sourceRejected,"v1 payload is rejected by both current managed image readers");
        }
        pool.collect({});
        check(!std::filesystem::exists(bitmapStored), "static internal copy follows the same reference cleanup");

        const auto zeroPath = directory / L"zero.gif";
        gif(zeroPath,1,1,{{0,0,1,1,0,1,{1}},{0,0,1,1,3,1,{2}}},-1);
        const auto zero = cache.load(zeroPath.wstring());
        check(zero->frameEndsMs == std::vector<double>({0,30}) && zero->loopCount == 1 &&
              Playback{}.frame(zero->frameEndsMs) == 1, "decoded zero delay and absent loop metadata preserved");
        const auto onePath = directory / L"single.gif";
        gif(onePath,1,1,{{0,0,1,1,4,1,{3}}});
        check(!cache.load(onePath.wstring())->animated(), "single-frame GIF does not schedule playback");

        const auto manyPath = directory / L"pages.gif";
        std::vector<Frame> many;
        for (unsigned index = 0; index < 65; ++index)
            many.push_back({0,0,512,512,1,1,std::vector<unsigned char>(512*512,static_cast<unsigned char>(1+index%3))});
        gif(manyPath,512,512,many);
        many.clear();
        auto pages = cache.load(manyPath.wstring());
        check(pages->width == 512 && pages->frames.size() == 65 && pages->atlas.size() == 2 &&
              pages->frames[64].page == 1 && pixel(*pages,64,511,511) == 0xff00ff00,
              "large original-resolution GIF packs multiple atlas pages");
        pages.reset();

        const auto workerWindow = CreateWindowExW(0,L"STATIC",L"loader test",0,0,0,0,0,
            HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
        check(workerWindow != nullptr, "loader notification window");
        constexpr UINT ready = WM_APP + 50, stoppedMessage = WM_APP + 51;
        auto waitMessage = [&](UINT message) {
            const auto deadline = GetTickCount64() + 3000;
            MSG next{};
            while (GetTickCount64() < deadline) {
                if (PeekMessageW(&next,workerWindow,message,message,PM_REMOVE)) return true;
                MsgWaitForMultipleObjectsEx(0,nullptr,10,QS_POSTMESSAGE,MWMO_INPUTAVAILABLE);
            }
            return false;
        };
        {
            ImageLoader loader(workerWindow,ready,stoppedMessage);
            loader.request(1,path.wstring());
            check(waitMessage(ready), "async GIF conversion completes");
            auto loaded = loader.take();
            check(loaded && loaded->image, "async GIF result");
            std::weak_ptr<const DecodedImage> weak = loaded ? loaded->image : nullptr;
            loader.request(2,path.wstring());
            check(waitMessage(ready), "second async shared request completes");
            loader.cancel();
            loaded.reset();
            check(!loader.take() && weak.expired(), "cancel clears completed result and its final shared atlas owner");
            loader.request(3,manyPath.wstring());
            loader.cancel();
            loader.request(4,onePath.wstring());
            check(waitMessage(ready), "replacement request supersedes canceled GIF");
            const auto replacement = loader.take();
            check(replacement && replacement->generation == 4 && replacement->image && replacement->image->width == 1,
                  "canceled generation cannot publish into replacement object");
            loader.stop();
            check(waitMessage(stoppedMessage), "worker acknowledges stop before notification window is destroyed");
        }
        {
            const auto profile=directory/L"startup restore 😶";
            const auto imageRoot=profile/L"images";
            std::filesystem::create_directories(profile);
            ImageCache initial(imageRoot);
            auto prepared=initial.load(onePath.wstring());
            const auto startupStored=std::filesystem::path(prepared->storagePath);
            prepared.reset();
            registerProfileResources(profile,"scene",{startupStored.wstring()},1,true);
            registerProfileResources(profile,"library",{},1,true);
            ImageLoader loader(workerWindow,ready,stoppedMessage,nullptr,imageRoot);
            loader.collectAssets({startupStored.wstring()});
            bool restoredAll=true;
            for (std::uint64_t generation=1; generation<=16; ++generation) {
                loader.request(generation,startupStored.wstring());
                restoredAll=waitMessage(ready) && restoredAll;
                const auto result=loader.take();
                restoredAll=result && result->generation==generation && result->image &&
                    result->image->width==1 && restoredAll;
            }
            check(restoredAll && std::filesystem::exists(startupStored),
                  "startup restores serial managed images without losing the final scene pin");
            loader.stop();
            check(waitMessage(stoppedMessage), "startup restore worker stops before its notification window");
        }
        {
            ImageLoader loader(workerWindow,ready,stoppedMessage,nullptr,directory/L"canceled-assets");
            loader.collectAssets({});
            loader.request(1,path.wstring());
            check(waitMessage(ready), "managed asynchronous import completes");
            auto loaded=loader.take();
            const auto canceledStored=loaded && loaded->image?std::filesystem::path(loaded->image->storagePath):std::filesystem::path{};
            std::weak_ptr<const DecodedImage> weak=loaded?loaded->image:nullptr;
            check(!canceledStored.empty() && std::filesystem::exists(canceledStored), "managed result owns an internal asset lease");
            loader.request(2,path.wstring());
            check(waitMessage(ready), "managed shared result awaits UI consumption");
            loaded.reset();
            loader.cancel();
            const auto deadline=GetTickCount64()+3000;
            while (!canceledStored.empty() && std::filesystem::exists(canceledStored) && GetTickCount64()<deadline)
                MsgWaitForMultipleObjectsEx(0,nullptr,10,QS_POSTMESSAGE,MWMO_INPUTAVAILABLE);
            check(!canceledStored.empty() && weak.expired() && !std::filesystem::exists(canceledStored),
                  "canceling a completed result releases CPU data and removes its orphan disk asset without another request");
            loader.stop();
            check(waitMessage(stoppedMessage), "managed cleanup worker stops before its notification window");
        }
        {
            const auto imageRoot=directory/L"stopped-assets 😶";
            ImageLoader loader(workerWindow,ready,stoppedMessage,nullptr,imageRoot);
            loader.collectAssets({});
            loader.request(1,path.wstring());
            check(waitMessage(ready), "unconsumed managed result completes before stop");
            std::filesystem::path abandoned;
            for (const auto& entry:std::filesystem::directory_iterator(imageRoot))
                if (entry.path().extension()==L".whasset") abandoned=entry.path();
            check(!abandoned.empty() && std::filesystem::exists(abandoned),
                  "unconsumed result owns its managed file before stop");
            loader.stop();
            check(waitMessage(stoppedMessage), "unconsumed result cleanup finishes before stop notification");
            check(!loader.take() && !abandoned.empty() && !std::filesystem::exists(abandoned),
                  "stop releases an unconsumed result and collects its orphan managed file");
        }
        {
            const auto profile=directory/L"stopped pinned 😶";
            const auto imageRoot=profile/L"images";
            std::filesystem::create_directories(profile);
            ImageCache initial(imageRoot);
            auto prepared=initial.load(path.wstring());
            const auto pinned=std::filesystem::path(prepared->storagePath);
            prepared.reset();
            registerProfileResources(profile,"scene",{pinned.wstring()},1,true);
            registerProfileResources(profile,"library",{},1,true);
            ImageLoader loader(workerWindow,ready,stoppedMessage,nullptr,imageRoot);
            loader.collectAssets({pinned.wstring()});
            loader.request(1,pinned.wstring());
            check(waitMessage(ready), "pinned managed result completes before stop");
            loader.stop();
            check(waitMessage(stoppedMessage), "pinned result cleanup finishes before stop notification");
            check(!loader.take() && std::filesystem::exists(pinned),
                  "stop preserves a scene-pinned file after discarding its result lease");
        }
        DestroyWindow(workerWindow);
    } catch (HRESULT error) {
        std::cerr << "Native failure: 0x" << std::hex << static_cast<unsigned long>(error) << '\n'; ++failures;
    } catch (const std::wstring& error) {
        std::wcerr << error << '\n'; ++failures;
    } catch (...) { std::cerr << "Unexpected animation test failure\n"; ++failures; }
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored); // task-owned fixture directory only
    CoUninitialize();
    if (!failures) std::cout << "GIF composition, timing, sharing, GPU reuse and cleanup checks passed\n";
    return failures ? 1 : 0;
}
