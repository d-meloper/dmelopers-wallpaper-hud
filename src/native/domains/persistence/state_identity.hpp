#pragma once
#include <windows.h>
#include <objbase.h>
#include <cstdint>
#include <cstddef>
#include <limits>
#include <string>
#include <string_view>

namespace hud {
inline bool validRequestIdentity(std::string_view value) {
    if (value.empty() || value.size()>1024 || value.find('\0')!=value.npos) return false;
    wchar_t decoded[512]{};
    const auto units=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),static_cast<int>(value.size()),decoded,512);
    if (!units) return false;
    unsigned characters{};
    for (int index=0;index<units;++index) {
        const auto unit=static_cast<unsigned>(decoded[index]);
        if (unit>=0xd800 && unit<=0xdbff) ++index;
        if (++characters>256) return false;
    }
    return true;
}
namespace stateLimits {
inline constexpr std::size_t sceneBytes=16*1024*1024, metadataBytes=8*1024*1024;
inline constexpr std::size_t textBytes=16*1024*1024, environmentBytes=1024*1024;
inline constexpr std::size_t objects=4096, links=65536;
inline constexpr std::size_t stringUnits=32767, pidlBytes=1024*1024;
inline constexpr unsigned revisions=1000000;
}
// These identities belong to different namespaces even when their numbers match.
struct StableObjectId { std::uint64_t value{}; auto operator<=>(const StableObjectId&) const=default; };
struct SceneObjectReference { std::string sceneId; std::uint64_t value{}; };
struct InstanceIdentity { std::string value; };
struct LocalAssetIdentity { std::string value; unsigned revision{}; };
inline std::string newStateIdentity() {
    GUID guid{}; const auto hr=CoCreateGuid(&guid); if (FAILED(hr)) throw hr;
    constexpr char hex[]="0123456789abcdef";
    std::string result; result.reserve(32);
    const auto bytes=reinterpret_cast<const unsigned char*>(&guid);
    for (std::size_t index=0;index<sizeof(GUID);++index) {
        const auto byte=bytes[index];
        result+=hex[byte>>4]; result+=hex[byte&15];
    }
    return result;
}
inline std::uint64_t reserveObjectId(std::uint64_t& next) {
    if (!next || next>=UINT64_MAX-1) throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
    return next++;
}
inline void requireObjectIdCapacity(std::uint64_t next,std::size_t count) {
    if (!next || next>=UINT64_MAX-1 || count>UINT64_MAX-1-next)
        throw HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
}
}
