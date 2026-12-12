#include "project_utility_system.hpp"
#include "native/telemetry.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cwchar>
#include <iomanip>
#include <sstream>

namespace hud::project_utility {
std::wstring number(double value) {
    std::wostringstream out;
    out << std::setprecision(10) << value;
    return out.str();
}
std::wstring text(HWND window) {
    const int length = GetWindowTextLengthW(window);
    std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(window, value.data(), length + 1);
    value.resize(length);
    return value;
}
bool readNumber(HWND window, double& result) {
    auto value = text(window);
    if (value.find(L'.') == std::wstring::npos)
        std::replace(value.begin(), value.end(), L',', L'.');
    wchar_t* end{};
    errno = 0;
    result = std::wcstod(value.c_str(), &end);
    if (end == value.c_str() || errno == ERANGE || !std::isfinite(result)) return false;
    while (*end == L' ' || *end == L'\t') ++end;
    return *end == L'\0';
}
std::string utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(),
                                        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
                        result.data(), count, nullptr, nullptr);
    return result;
}
std::string jsonString(const std::wstring& value) {
    std::string result = "\"";
    for (unsigned char c : utf8(value)) {
        if (c == '\\' || c == '"') { result += '\\'; result += char(c); }
        else if (c == '\n') result += "\\n";
        else if (c == '\r') result += "\\r";
        else if (c == '\t') result += "\\t";
        else if (c >= 32) result += char(c);
    }
    return result + '"';
}
std::wstring fixed(std::optional<double> value, int precision) {
    if (!value) return L"---";
    std::wostringstream out;
    out << std::fixed << std::setprecision(precision) << *value;
    return out.str();
}
std::wstring metric(const MetricReading& reading, const wchar_t* unit, int precision, bool samples) {
    return fixed(reading.current, precision) + (reading.current ? unit : L"") + L" (" +
        fixed(reading.average, precision) + (reading.average ? unit : L"") +
        (samples ? L"; n=" + std::to_wstring(reading.validSamples) : L"") + L")";
}
std::wstring gpuPercentText(std::optional<double> value) {
    if (value && *value > 0 && *value < 0.0001) return L"<0.0001%";
    return fixed(value, 4) + (value ? L"%" : L"");
}
}
