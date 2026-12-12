#pragma once
#include "playback_event.hpp"
#include "third_party/nlohmann/json.hpp"
#include <windows.h>

namespace hud {
inline const char* playbackEventName(PlaybackEvent event) {
    switch (event) {
        case PlaybackEvent::Click:return "click";
        case PlaybackEvent::DetailSceneOpen:return "detailScene.open";
    }
    throw E_INVALIDARG;
}
inline PlaybackEvent jsonPlaybackEvent(const nlohmann::json& value) {
    if (value=="click") return PlaybackEvent::Click;
    if (value=="detailScene.open") return PlaybackEvent::DetailSceneOpen;
    throw E_INVALIDARG;
}
}
