#pragma once

#include "native/domains/rendering/image_pixel_placement.hpp"
#include "native/domains/settings/fullscreen_playback.hpp"

namespace hud {

// One immutable set of draw commands per paused monitor. GPU backing stays
// owned by the normal renderer and can be shared with an adjacent live view.
template<std::size_t SurfaceCount>
class MonitorPlaybackFrames {
public:
    using Layers=std::array<std::vector<RenderItem>,SurfaceCount>;

    void reconcile(const DesktopPlaybackPolicy& policy,const Screen& screen) {
        std::erase_if(frozen_,[&](const auto& entry) {
            const auto& [id,frame]=entry;
            const auto* monitor=screen.monitor(id);
            return !monitor || monitor->id!=id || monitor->pixels!=frame.bounds ||
                policy.mode(id)!=FullscreenPlayback::Pause;
        });
    }

    bool needsSample(const DesktopPlaybackPolicy& policy,const Screen& screen) const {
        return std::ranges::any_of(screen.monitors,[&](const auto& monitor) {
            return policy.mode(monitor.id)==FullscreenPlayback::Pause && !frozen_.contains(monitor.id);
        });
    }

    Layers project(const DesktopPlaybackPolicy& policy,const Screen& screen,const Layers& source) {
        Layers result;
        unsigned viewport=0;
        const auto screenBounds=screen.desktopBounds();
        for (const auto& monitor:screen.monitors) {
            ++viewport;
            const auto mode=policy.mode(monitor.id);
            if (mode==FullscreenPlayback::Stop) continue;
            if (mode==FullscreenPlayback::Pause) {
                auto [it,capture]=frozen_.try_emplace(monitor.id,Frame{monitor.pixels,{}});
                if (capture) for (unsigned surface=0;surface<SurfaceCount;++surface) {
                    for (const auto& item:source[surface]) {
                        if (overlaps(item,monitor.pixels,screenBounds,screen.dpi)) it->second.items[surface].push_back(item);
                    }
                }
                for (unsigned surface=0;surface<SurfaceCount;++surface)
                    for (const auto& item:it->second.items[surface]) append(result[surface],item,monitor.pixels,viewport,true);
            } else for (unsigned surface=0;surface<SurfaceCount;++surface) {
                for (const auto& item:source[surface]) if (overlaps(item,monitor.pixels,screenBounds,screen.dpi))
                    append(result[surface],item,monitor.pixels,viewport,false);
            }
        }
        for (auto& layer:result) std::stable_sort(layer.begin(),layer.end(),[](const auto& a,const auto& b) { return sortingLess(a,b); });
        return result;
    }

private:
    struct Frame { PixelRect bounds;Layers items; };
    static bool overlaps(const RenderItem& item,const PixelRect& clip,const PixelRect& screen,double dpi) {
        if (playbackIntersection(item.geometry.window,clip)) return true;
        const auto paint=shadowImagePart(item.part)?imageShadowPaintBounds(item,screen,dpi):
            imagePixelPaintBounds(item,screen,dpi);
        return paint && playbackIntersection(*paint,clip).has_value();
    }
    static void append(std::vector<RenderItem>& out,const RenderItem& item,PixelRect clip,unsigned viewport,bool frozen) {
        auto& copy=out.emplace_back(item);
        copy.viewport=viewport;copy.viewportClip=clip;copy.frozenViewport=frozen;
    }
    std::map<std::wstring,Frame,std::less<>> frozen_;
};

} // namespace hud
