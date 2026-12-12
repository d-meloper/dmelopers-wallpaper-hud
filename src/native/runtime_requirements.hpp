#pragma once
#include <windows.h>
#include "runtime_values.hpp"

#if !defined(_M_X64)
#error "DMeloper's Wallpaper HUD supports x64 Windows only."
#endif

namespace hud::runtime {
inline bool supportedOperatingSystem() {
    USHORT processMachine{};
    USHORT nativeMachine{};
    if (!IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine) ||
        nativeMachine != IMAGE_FILE_MACHINE_AMD64 || processMachine != IMAGE_FILE_MACHINE_UNKNOWN) return false;
    OSVERSIONINFOEXW version{sizeof(version)};
    version.dwMajorVersion=10; version.dwMinorVersion=0; version.dwBuildNumber=minimumWindowsBuild;
    auto conditions=VerSetConditionMask(0,VER_MAJORVERSION,VER_GREATER_EQUAL);
    conditions=VerSetConditionMask(conditions,VER_MINORVERSION,VER_GREATER_EQUAL);
    conditions=VerSetConditionMask(conditions,VER_BUILDNUMBER,VER_GREATER_EQUAL);
    return VerifyVersionInfoW(&version,VER_MAJORVERSION|VER_MINORVERSION|VER_BUILDNUMBER,conditions)!=FALSE;
}
inline const wchar_t* unsupportedOperatingSystemMessage() {
    return L"DMeloper's Wallpaper HUD는 Windows 10 22H2 x64 (빌드 19045) 이상이 필요합니다.\n"
        L"DMeloper's Wallpaper HUD requires Windows 10 22H2 x64 (build 19045) or later.";
}
}
