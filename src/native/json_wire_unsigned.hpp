#pragma once
#include "third_party/nlohmann/json.hpp"
#include <windows.h>
#include <cstdint>
#include <string>

namespace hud {
inline std::uint64_t stateUnsigned(const nlohmann::json& value) {
    if (value.is_number_unsigned()) return value.get<std::uint64_t>();
    if (value.is_number_integer() && value.get<std::int64_t>()>=0) return static_cast<std::uint64_t>(value.get<std::int64_t>());
    if (!value.is_string()) throw E_INVALIDARG;
    const auto text=value.get<std::string>(); if (text.empty()) throw E_INVALIDARG;
    std::uint64_t result{};
    for (const auto digit:text) {
        if (digit<'0' || digit>'9' || result>(UINT64_MAX-std::uint64_t(digit-'0'))/10) throw E_INVALIDARG;
        result=result*10+std::uint64_t(digit-'0');
    }
    return result;
}
inline nlohmann::json stateWireUnsigned(std::uint64_t value) {
    return value<=9007199254740991ull?nlohmann::json(value):nlohmann::json(std::to_string(value));
}
}
