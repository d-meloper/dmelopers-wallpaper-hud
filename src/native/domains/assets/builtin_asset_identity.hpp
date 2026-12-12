#pragma once

#include <cstddef>
#include <string_view>

namespace hud::builtin_asset {
inline constexpr std::string_view id="fa27d532-00d6-5534-90ae-48f36eb7c381";

constexpr bool isId(std::string_view candidate) noexcept {
    if (candidate.size()!=id.size()) return false;
    for (std::size_t i=0;i<id.size();++i) {
        auto digit=candidate[i];
        if (digit>='A' && digit<='F') digit=static_cast<char>(digit-'A'+'a');
        if (digit!=id[i]) return false;
    }
    return true;
}
} // namespace hud::builtin_asset
