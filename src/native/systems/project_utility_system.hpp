#pragma once

#include <windows.h>
#include <optional>
#include <string>

namespace hud {
struct MetricReading;

// Stateless formatting and control-text helpers shared by native HUD surfaces.
// These retain the existing probe's permissive UTF-8 conversion semantics.
namespace project_utility {
std::wstring number(double value);
std::wstring text(HWND window);
bool readNumber(HWND window, double& result);
std::string utf8(const std::wstring& value);
std::string jsonString(const std::wstring& value);
std::wstring fixed(std::optional<double> value, int precision = 1);
std::wstring metric(const MetricReading& reading, const wchar_t* unit, int precision = 1,
                    bool samples = true);
std::wstring gpuPercentText(std::optional<double> value);
}
}
