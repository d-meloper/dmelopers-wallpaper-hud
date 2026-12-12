#pragma once

#include <windows.h>
#include <algorithm>
#include <climits>
#include "resource.h"

namespace hud {
// Select an exact frame, otherwise the smallest larger one. This keeps tray
// loading independent of the controller's Common Controls activation context.
inline HICON loadTrayIcon(HINSTANCE instance,int width,int height) {
    const auto group=FindResourceW(instance,MAKEINTRESOURCEW(IDI_WALLPAPER_HUD_TRAY),RT_GROUP_ICON);
    if (!group) return nullptr;
    const auto bytes=SizeofResource(instance,group);
    const auto data=static_cast<const BYTE*>(LockResource(LoadResource(instance,group)));
    if (!data || bytes<6) return nullptr;
    const auto word=[&](unsigned offset) { return unsigned(data[offset])|(unsigned(data[offset+1])<<8); };
    const auto count=word(4);
    if (word(0)!=0 || word(2)!=1 || !count || count>(bytes-6)/14) return nullptr;
    unsigned chosen{},smallestLarger=UINT_MAX,largest{};
    for (unsigned i=0;i<count;++i) {
        const auto offset=6+i*14;
        const auto x=data[offset]?unsigned(data[offset]):256;
        const auto y=data[offset+1]?unsigned(data[offset+1]):256;
        const auto area=x*y;
        if (x>=unsigned(width) && y>=unsigned(height) && area<smallestLarger) {
            chosen=word(offset+12); smallestLarger=area;
        } else if (smallestLarger==UINT_MAX && area>largest) chosen=word(offset+12);
        largest=std::max(largest,area);
    }
    const auto image=FindResourceW(instance,MAKEINTRESOURCEW(chosen),RT_ICON);
    if (!image) return nullptr;
    const auto pixels=static_cast<BYTE*>(LockResource(LoadResource(instance,image)));
    return pixels?CreateIconFromResourceEx(pixels,SizeofResource(instance,image),TRUE,0x00030000,
        width,height,LR_DEFAULTCOLOR):nullptr;
}
}
