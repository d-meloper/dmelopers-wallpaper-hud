#pragma once

#include <cstddef>
#include <algorithm>
#include <string>

namespace hud {

// Declarative configuration only. Voices, positions, pending requests and device
// state belong to AudioSystem and are never copied into scene history.
struct AudioPlaybackComponent {
    std::wstring path;
    std::string playlistId;

    bool valid() const {
        if (!playlistId.empty() && (!path.empty() || playlistId.size()>128 ||
            !std::all_of(playlistId.begin(),playlistId.end(),[](unsigned char c) {
                return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_';
            }))) return false;
        if (path.size()>32767 || path.find(L'\0')!=std::wstring::npos) return false;
        for (std::size_t index=0;index<path.size();++index) {
            const auto unit=static_cast<unsigned>(path[index]);
            if (unit>=0xd800 && unit<=0xdbff) {
                if (++index==path.size()) return false;
                const auto low=static_cast<unsigned>(path[index]);
                if (low<0xdc00 || low>0xdfff) return false;
            } else if (unit>=0xdc00 && unit<=0xdfff) return false;
        }
        return true;
    }
    bool operator==(const AudioPlaybackComponent&) const = default;
};

} // namespace hud
