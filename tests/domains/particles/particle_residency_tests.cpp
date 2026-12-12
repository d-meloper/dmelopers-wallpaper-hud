#include "native/domains/rendering/renderer.hpp"
#include "native/domains/particles/particle_effect_runtime.hpp"
#include "native/domains/settings/fullscreen_playback.hpp"
#include <array>
#include <chrono>
#include <iostream>
#include <limits>
#include <memory>
#include <string_view>

namespace {
int failures{};
void check(bool value,std::string_view name) {
    std::cout<<(value?"PASS: ":"FAIL: ")<<name<<'\n';
    if (!value) ++failures;
}
void displayPowerChanges() {
    using namespace hud;
    DesktopPlaybackPolicy policy;
    POWERBROADCAST_SETTING notification{};
    notification.PowerSetting=GUID_SESSION_DISPLAY_STATUS;
    notification.DataLength=sizeof(DWORD);
    const auto apply=[&](DWORD value) {
        std::memcpy(notification.Data,&value,sizeof(value));
        return policy.displayPower(PBT_POWERSETTINGCHANGE,reinterpret_cast<LPARAM>(&notification));
    };
    check(apply(PowerMonitorOff) && policy.screenOff(),"display-off notification suspends presentation");
    policy.systemSuspended(true);
    policy.systemSuspended(false);
    check(policy.screenOff(),"system wake preserves a separate display-off notification");
    check(!apply(99) && policy.screenOff(),"an invalid display value leaves the policy unchanged");
    check(apply(PowerMonitorOn) && !policy.screenOff(),"display on permits presentation");
    check(apply(PowerMonitorDim) && !policy.screenOff(),"dimming keeps presentation available");
}
std::shared_ptr<hud::DecodedImage> image(unsigned side=8) {
    auto value=std::make_shared<hud::DecodedImage>();
    value->width=side;value->height=side;value->stride=side*4;
    value->pixels.assign(std::size_t(value->stride)*side,255);
    return value;
}
std::shared_ptr<hud::DecodedImage> gifAtlas() {
    auto value=std::make_shared<hud::DecodedImage>();
    value->width=value->height=8;
    value->stride=32;
    auto& page=value->atlas.emplace_back(hud::AtlasPage{16,8,64});
    page.pixels.resize(std::size_t(page.stride)*page.height,255);
    value->frames={{0,0,0,100},{0,8,0,100}};
    value->frameEndsMs={100,200};
    value->durationMs=200;
    value->loopCount=0;
    return value;
}
void checkStoppedSourceBacking(hud::Renderer& renderer,HWND host,hud::PixelRect bounds) {
    using namespace hud;
    const auto crossing=gifAtlas(),live=gifAtlas();
    const Geometry directOnA{{0,0,8,8},0,0,8,8},scaledOnB{{40,0,56,16},0,0,16,16};
    const Geometry directOnB{{56,16,64,24},0,0,8,8};
    std::array<RenderItem,4> views{{{80,crossing,directOnA},{81,crossing,scaledOnB},
        {82,live,scaledOnB},{83,live,directOnB}}};
    for (auto& view:views) {
        const bool firstMonitor=view.id==80;
        view.filterMode=ImageFilterMode::Nearest;
        view.viewport=firstMonitor?1:2;
        view.viewportClip=firstMonitor?PixelRect{0,0,40,80}:PixelRect{40,0,80,80};
    }
    const auto draw=[&](std::span<const RenderItem> items,bool stopping=false) {
        const RenderLayer layer{host,items,bounds};
        return renderer.drawLayers(std::span(&layer,1),96,nullptr,stopping)==S_OK;
    };
    const auto liveViews=std::span(views).subspan(1);
    check(draw(views) && renderer.resourceCounts().atlasPages==2,"direct views upload both GIF atlases");
    check(draw(liveViews) && renderer.resourceCounts().atlasPages==2,"Continue keeps backing for a later direct view");
    check(draw(liveViews,true) && renderer.resourceCounts().atlasPages==1 && renderer.resourceCounts().imageAssets==2,
        "Stop releases just the atlas without a live direct view and keeps both decoded owners");
    for (auto& view:liveViews) view.frame=1;
    check(draw(liveViews,true) && renderer.resourceCounts().atlasPages==1,"the live GIF rasters advance without uploading the stopped atlas");
    check(draw(views) && renderer.resourceCounts().atlasPages==2,"resuming the direct view restores its atlas");
    check(renderer.drawLayers({},96,nullptr,true)==S_OK && renderer.resourceCounts().imageAssets==0,
        "stopping all views releases both GIFs");
}
hud::ParticleCurve constant(float value,float endValue) {
    return {{{0,hud::ParticleCurveKind::Cubic,value,0,0,0}},endValue};
}
hud::ParticleClip clip() {
    hud::ParticleClip value;value.duration=0.1;
    value.tracks.push_back({constant(4,4),constant(8,8),constant(16,16),constant(1,0)});
    return value;
}
}

int main() {
    using namespace hud;
    using namespace std::chrono_literals;
    displayPowerChanges();
    const auto com=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if (FAILED(com)) { std::cerr<<"COM initialization failed\n";return 2; }
    const auto host=CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP|WS_EX_TOOLWINDOW,L"STATIC",
        L"Particle residency regression",WS_POPUP,0,0,80,80,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    if (!host) { CoUninitialize();return 2; }
    {
        ParticleEffectRuntime runtime;
        const auto now=ParticleEffectRuntime::Clock::now();
        check(!runtime.active() && !runtime.nextDeadline(),"idle runtime has no deadline");
        check(runtime.start(1.5,now),"finite runtime admission");
        check(runtime.nextDeadline()==now+1500ms,"only final deadline is scheduled");
        check(!runtime.expired(now+1499ms) && runtime.expired(now+1500ms),"exact final expiry boundary");
        check(!runtime.start(0.5,now),"duplicate admission rejected while active");
        runtime.pause(now+500ms);
        check(runtime.paused() && !runtime.nextDeadline() && !runtime.expired(now+3s) &&
            runtime.elapsed(now+3s)==0.5,"display pause freezes the phase and disarms the end deadline");
        runtime.resume(now+3s);
        check(!runtime.paused() && runtime.nextDeadline()==now+4s && runtime.elapsed(now+3s)==0.5,
            "particle resume consumes only the time remaining in the clip");
        runtime.cancel();
        check(!runtime.active() && !runtime.nextDeadline(),"cancel removes final deadline");
        check(!runtime.start(0,now) && !runtime.start(std::numeric_limits<double>::max(),now) &&
            !runtime.start(std::numeric_limits<double>::infinity(),now),"unbounded runtime rejected");
        check(runtime.start(0.1,now),"runtime can restart after cancel");
        runtime.cancel();

        Renderer renderer;
        const auto initialized=renderer.initialize(host);
        check(SUCCEEDED(initialized),"real hardware compositor initializes");
        if (SUCCEEDED(initialized)) {
            const PixelRect bounds{0,0,80,80};
            check(SUCCEEDED(renderer.drawScene({},bounds,96)),"empty scene prepares particle host");
            const auto baseline=renderer.resourceCounts();
            const auto motion=clip();
            auto source=image();
            std::weak_ptr<const DecodedImage> old=source;
            check(renderer.prepareParticleEffect(host,source,bounds,64)==S_OK,"64-slot pool admission");
            check(renderer.particleEffectImage()==source.get(),"borrowed image identity is current backing");
            LARGE_INTEGER begin{};QueryPerformanceCounter(&begin);
            check(renderer.playParticleClip(motion,begin)==S_OK,"saved curve binding plays");
            check(renderer.freezeParticleClip(motion,0.1)==S_OK && renderer.flushComposition()==S_OK &&
                renderer.particleEffectActive(),"paused particles retain static compositor visuals");
            QueryPerformanceCounter(&begin);
            check(renderer.playParticleClip(motion,begin)==S_OK,"paused particle bindings can resume");
            source.reset();
            check(!old.expired(),"active pool owns image after caller release");
            check(renderer.clearParticleEffect()==S_OK && !renderer.particleEffectActive(),"clear detaches active subtree");
            check(!old.expired(),"clear retains intentional reusable backing");

            auto replacement=image(12);
            std::weak_ptr<const DecodedImage> next=replacement;
            check(renderer.prepareParticleEffect(host,replacement,bounds,4)==S_OK,"replacement reuses bounded pool");
            check(old.expired(),"replacement releases every old image content binding");
            QueryPerformanceCounter(&begin);
            check(renderer.playParticleClip(motion,begin)==S_OK,"cleared animations can restart");
            replacement.reset();
            check(renderer.releaseParticleEffect()==S_OK,"unused pool release");
            const auto released=renderer.resourceCounts();
            check(!renderer.particleEffectActive() && renderer.particleEffectImage()==nullptr &&
                next.expired(),"unused image strong owners are released");
            check(released.imageAssets==baseline.imageAssets && released.swapchains==baseline.swapchains &&
                released.decodedBytes==baseline.decodedBytes,"image backing counters return to baseline");

            for (int cycle=0;cycle<8;++cycle) {
                auto repeated=image(4+cycle);
                std::weak_ptr<const DecodedImage> observer=repeated;
                const auto admitted=renderer.prepareParticleEffect(host,repeated,bounds,4);
                repeated.reset();
                const auto discarded=renderer.releaseParticleEffect();
                check(admitted==S_OK && discarded==S_OK && observer.expired(),"repeated replace/remove releases backing");
            }

            auto shared=image();
            std::weak_ptr<const DecodedImage> sharedObserver=shared;
            const Geometry geometry{{0,0,16,16},0,0,16,16};
            std::array<RenderItem,1> items{{{1,shared,geometry}}};
            check(SUCCEEDED(renderer.drawScene(items,bounds,96)) && renderer.resourceCounts().swapchains==0,
                "scaled scene raster needs no source swapchain");
            check(renderer.prepareParticleEffect(host,shared,bounds,4)==S_OK &&
                renderer.resourceCounts().imageAssets==1 && renderer.resourceCounts().swapchains==1,
                "particle shares the decoded image and accounts for its own source swapchain");
            shared.reset();
            check(renderer.releaseParticleEffect()==S_OK && !sharedObserver.expired(),"pool cleanup preserves live scene image");
            {
                auto liveImage=image(8),pausedImage=image(12);
                const Geometry seam{{24,0,56,32},0,0,32,32};
                std::array<RenderItem,2> views{{{77,liveImage,seam},{77,pausedImage,seam}}};
                views[0].viewport=1; views[0].viewportClip=PixelRect{0,0,40,80};
                views[1].viewport=2; views[1].viewportClip=PixelRect{40,0,80,80};
                views[1].frozenViewport=true;
                RenderLayer layer{host,views,bounds};
                check(renderer.drawLayers(std::span(&layer,1),96)==S_OK &&
                    renderer.presentationVisuals().size()==1 && renderer.resourceCounts().imageAssets==2,
                    "cross-screen copies render together and register only the live copy for animation");
                layer.items=std::span(views).first(1);
                check(renderer.drawLayers(std::span(&layer,1),96,nullptr,true)==S_OK &&
                    renderer.resourceCounts().imageAssets==1,
                    "stopping one view frees its private backing and preserves the live view");
            }
            items[0].image.reset();
            check(SUCCEEDED(renderer.drawScene({},bounds,96)) && sharedObserver.expired(),
                "last scene owner removal releases shared image");
            checkStoppedSourceBacking(renderer,host,bounds);
        }
    }
    DestroyWindow(host);
    CoUninitialize();
    std::cout<<"failures="<<failures<<'\n';
    return failures?1:0;
}
