#pragma once

#include <windows.h>
#include <algorithm>
#include <climits>

namespace hud::settings_window_geometry {

inline constexpr UINT referenceDpi=96;
inline constexpr int editorWidthDip=432,editorMinHeightDip=380,editorMaxHeightDip=680;

inline SIZE rectangleSize(const RECT& rectangle) noexcept {
    return {rectangle.right-rectangle.left,rectangle.bottom-rectangle.top};
}

inline int editorHeightDip(int height,UINT dpi) noexcept {
    return std::clamp(MulDiv(height,referenceDpi,dpi),editorMinHeightDip,editorMaxHeightDip);
}

inline SIZE editorWindowSize(int heightDip,UINT dpi,LONG workHeight=LONG_MAX) noexcept {
    return {MulDiv(editorWidthDip,dpi,referenceDpi),std::min<LONG>(workHeight,MulDiv(heightDip,dpi,referenceDpi))};
}

inline POINT workAreaPosition(POINT origin,SIZE size,const RECT& area) noexcept {
    const auto axis=[](LONG coordinate,LONG extent,LONG first,LONG last) {
        const auto low=static_cast<long long>(first);
        const auto high=std::max(low,static_cast<long long>(last)-extent);
        return static_cast<LONG>(std::clamp(static_cast<long long>(coordinate),low,high));
    };
    return {axis(origin.x,size.cx,area.left,area.right),axis(origin.y,size.cy,area.top,area.bottom)};
}

} // namespace hud::settings_window_geometry
