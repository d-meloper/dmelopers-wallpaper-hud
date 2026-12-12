#pragma once

#include "native/domains/persistence/state_identity.hpp"

#include <algorithm>
#include <string_view>

namespace hud::detail_scene {
inline constexpr bool nameWhitespace(wchar_t unit) {
    return (unit>=0x09 && unit<=0x0d) || unit==0x20 || unit==0x85 || unit==0xa0 || unit==0x1680 ||
        (unit>=0x2000 && unit<=0x200a) || unit==0x2028 || unit==0x2029 || unit==0x202f ||
        unit==0x205f || unit==0x3000;
}

inline std::wstring_view trimName(std::wstring_view name) {
    while (!name.empty() && nameWhitespace(name.front())) name.remove_prefix(1);
    while (!name.empty() && nameWhitespace(name.back())) name.remove_suffix(1);
    return name;
}

inline bool validName(std::wstring_view name) {
    if (name.empty() || name.size()>stateLimits::stringUnits || trimName(name)!=name ||
        std::ranges::any_of(name,[](wchar_t unit) {
            return unit<0x20 || (unit>=0x7f && unit<=0x9f) || unit==0x2028 || unit==0x2029;
        })) return false;
    return WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,name.data(),static_cast<int>(name.size()),
        nullptr,0,nullptr,nullptr)>0;
}
}
