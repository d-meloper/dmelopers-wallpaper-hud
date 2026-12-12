#pragma once

#include "object.hpp"
#include <optional>
#include <set>
#include <string_view>

namespace hud {

enum class FullscreenPlayback { Continue, Pause, Stop };
inline constexpr char fullscreenPlaybackField[]="fullscreenPlayback";
inline constexpr char fullscreenPlaybackDefaultValue[]="pause";

inline constexpr std::optional<FullscreenPlayback> parseFullscreenPlayback(std::string_view value) {
    if (value=="continue") return FullscreenPlayback::Continue;
    if (value=="pause") return FullscreenPlayback::Pause;
    if (value=="stop") return FullscreenPlayback::Stop;
    return {};
}

inline constexpr auto fullscreenPlaybackDefault=*parseFullscreenPlayback(fullscreenPlaybackDefaultValue);

using PlaybackMonitors=std::set<std::wstring,std::less<>>;

inline std::optional<PixelRect> playbackIntersection(const PixelRect& a,const PixelRect& b) {
    const PixelRect intersection{(std::max)(a.left,b.left),(std::max)(a.top,b.top),
        (std::min)(a.right,b.right),(std::min)(a.bottom,b.bottom)};
    return intersection.width()>0 && intersection.height()>0?std::optional(intersection):std::nullopt;
}

// Both inputs have already been resolved to virtual desktop pixels.
inline PlaybackMonitors playbackMonitorCoverage(const Screen& screen,const PixelRect& frame,
    std::optional<PixelRect> client,bool maximized) {
    if (maximized) {
        const MonitorViewport* target=nullptr;
        std::int64_t area{};
        for (const auto& monitor:screen.monitors) if (const auto overlap=playbackIntersection(frame,monitor.pixels)) {
            const auto pixels=std::int64_t(overlap->width())*overlap->height();
            if (pixels>area) { area=pixels;target=&monitor; }
        }
        return target?PlaybackMonitors{target->id}:PlaybackMonitors{};
    }
    PlaybackMonitors result;
    if (!client) return result;
    constexpr int tolerance=2;
    for (const auto& monitor:screen.monitors) {
        const auto& target=monitor.pixels;
        if (client->left<=target.left+tolerance && client->right>=target.right-tolerance &&
            client->top<=target.top+tolerance && client->bottom>=target.bottom-tolerance) result.insert(monitor.id);
    }
    return result;
}

} // namespace hud
