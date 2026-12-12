#pragma once

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cwchar>
#include <iomanip>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace hud {
inline constexpr double defaultEditableDecimalStep=0.01;

// This formats controls only. Opening or submitting an untouched field must
// retain its original value, including precision below one hundredth.
inline std::wstring editableNumber(double value) {
    std::wostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(2) << value;
    auto text=out.str();
    if (text.find(L'.')!=text.npos) {
        text.erase(text.find_last_not_of(L'0')+1);
        if (text.back()==L'.') text.pop_back();
    }
    if (text==L"-0") return L"0";
    return text;
}

inline bool acceptsDecimalInput(std::wstring_view text) {
    if (!text.empty() && (text.front()==L'+' || text.front()==L'-')) text.remove_prefix(1);
    const auto separator=text.find_first_of(L".,");
    const auto digits=[](std::wstring_view part) {
        return std::all_of(part.begin(),part.end(),[](wchar_t digit){return digit>=L'0' && digit<=L'9';});
    };
    if (separator==text.npos) return digits(text);
    const auto fraction=text.substr(separator+1);
    return fraction.size()<=2 && digits(text.substr(0,separator)) && digits(fraction);
}

inline std::optional<double> parseEditableNumber(std::wstring_view input) {
    const auto first=input.find_first_not_of(L" \t\r\n");
    if (first==input.npos) return {};
    input=input.substr(first,input.find_last_not_of(L" \t\r\n")-first+1);
    if (!acceptsDecimalInput(input)) return {};
    auto text=std::wstring(input);
    std::replace(text.begin(),text.end(),L',',L'.');
    wchar_t* end{};
    errno=0;
    const auto value=std::wcstod(text.c_str(),&end);
    if (end==text.c_str() || *end || errno==ERANGE || !std::isfinite(value)) return {};
    return value;
}

inline bool readEditedNumber(std::wstring_view text,double& value) {
    if (text==editableNumber(value)) return true;
    const auto parsed=parseEditableNumber(text);
    if (!parsed) return false;
    value=*parsed;
    return true;
}
} // namespace hud
