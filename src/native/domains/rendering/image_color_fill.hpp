#pragma once
#include <compare>
#include <cstdint>

namespace hud {
struct ImageColorFill {
    bool enabled{};
    std::uint32_t color{0x0055ff};
    unsigned strength{100};
    constexpr bool valid() const { return color<=0xffffff && strength<=100; }
    constexpr bool active() const { return enabled && strength!=0; }
    constexpr auto operator<=>(const ImageColorFill&) const=default;
};
}
