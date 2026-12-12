#pragma once
#include "core/playback.hpp"
#include "core/fullscreen_playback.hpp"
#include "json_wire_unsigned.hpp"
#include "logging_system.hpp"
#include <windows.h>
#include "third_party/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string>
#include <string_view>

namespace hud {
inline constexpr char objectEditorGalleryFavoritesField[]="objectEditorGalleryFavorites";
inline constexpr char editModePanelPositionField[]="editModePanelPosition";

inline bool hasCurrentEnvironmentVersion(const nlohmann::json& environment) {
    if (!environment.is_object()) return false;
    const auto version=environment.find("version");
    return version!=environment.end() && version->is_number_integer() && *version==1;
}

inline bool validEditModePanelPosition(const nlohmann::json& value) {
    if (!value.is_object() || value.size()!=3) return false;
    const auto monitor=value.find("monitorId");
    if (monitor==value.end() || !monitor->is_string()) return false;
    const auto& id=monitor->get_ref<const std::string&>();
    if (id.size()>512 || id.find('\0')!=id.npos) return false;
    for (const auto* axis:{"x","y"}) {
        const auto coordinate=value.find(axis);
        if (coordinate==value.end() || !coordinate->is_number()) return false;
        const auto dip=coordinate->get<double>();
        if (!std::isfinite(dip) || dip<0 || dip>std::numeric_limits<int>::max()) return false;
    }
    return true;
}

inline bool validObjectEditorGalleryFavorites(const nlohmann::json& value) {
    if (!value.is_array() || value.size()>4096) return false;
    std::set<std::string_view> keys;
    std::size_t bytes=0;
    for (const auto& item:value) {
        const auto* key=item.get_ptr<const std::string*>();
        if (!key || key->empty() || key->size()>2048 ||
            std::any_of(key->begin(),key->end(),[](unsigned char ch){return ch<32 || ch=='"' || ch=='\\';}) ||
            !keys.emplace(*key).second) return false;
        bytes+=key->size();
        if (bytes>256*1024) return false;
    }
    return true;
}

// Shared native conversion/validation for UI and worker settings patches.
inline HRESULT validateSettingField(const std::string& field,nlohmann::json& value) {
    try {
        if (field=="debugLogging") return developmentLoggingAvailable && value.is_boolean()?S_OK:E_INVALIDARG;
        if (field=="fps") {
            if (value.is_string()) {
                const auto raw=value.get<std::string>(); std::size_t end{};
                const auto number=std::stoll(raw,&end); if (end!=raw.size()) return E_INVALIDARG;
                value=number;
            }
            return value.is_number_integer() && PlaybackSettings::valid(stateUnsigned(value))?S_OK:E_INVALIDARG;
        }
        if (field==fullscreenPlaybackField) return value.is_string() &&
            parseFullscreenPlayback(value.get_ref<const std::string&>())?S_OK:E_INVALIDARG;
        if (field=="language") return value=="system" || value=="ko-KR" || value=="en-US"?S_OK:E_INVALIDARG;
        if (field=="appearance") return value=="system" || value=="light" || value=="dark"?S_OK:E_INVALIDARG;
        if (field==objectEditorGalleryFavoritesField) return validObjectEditorGalleryFavorites(value)?S_OK:E_INVALIDARG;
        if (field==editModePanelPositionField) return validEditModePanelPosition(value)?S_OK:E_INVALIDARG;
    } catch (...) {}
    return E_INVALIDARG;
}
}
