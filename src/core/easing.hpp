#pragma once
#include <cmath>
#include <cstdint>

namespace hud {
enum class Ease : std::uint32_t { Off, Linear, In, Out, InOut, Smoothstep, InBack, OutBack };
inline constexpr const wchar_t* easeNames[]{L"Off",L"Linear",L"Ease In",L"Ease Out",L"Ease In Out",L"Smoothstep",L"Ease In Back",L"Ease Out Back"};
inline constexpr bool isBackEase(Ease ease) { return ease==Ease::InBack || ease==Ease::OutBack; }
}
