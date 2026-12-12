#pragma once

#include <cwchar>
#include <filesystem>
#include <string>

namespace hud::profile_detail {
using Path=std::filesystem::path;

inline Path logicalPath(const Path& value) {
    const auto text=value.wstring();
    if (text.starts_with(L"\\\\?\\UNC\\")) return Path(L"\\\\"+text.substr(8));
    if (text.starts_with(L"\\\\?\\") && text.size()>=7 && text[5]==L':' && text[6]==L'\\') return Path(text.substr(4));
    return value;
}
inline Path normalized(const Path& value) { return std::filesystem::absolute(logicalPath(value)).lexically_normal(); }
// The extended prefix preserves the actual Unicode path without relying on the
// machine-wide LongPathsEnabled setting or changing persisted path identities.
inline Path ioPath(const Path& value) {
    const auto text=normalized(value).wstring();
    if (text.starts_with(L"\\\\?\\")) return Path(text);
    return text.starts_with(L"\\\\")?Path(L"\\\\?\\UNC\\"+text.substr(2)):Path(L"\\\\?\\"+text);
}
inline bool same(const Path& a,const Path& b) { return _wcsicmp(a.c_str(),b.c_str())==0; }
inline bool within(const Path& root,const Path& value) {
    auto at=value.begin();
    for (auto part=root.begin();part!=root.end();++part,++at) if (at==value.end() || _wcsicmp(part->c_str(),at->c_str())) return false;
    return true;
}

} // namespace hud::profile_detail
