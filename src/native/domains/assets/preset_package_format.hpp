#pragma once

#include <cstdint>
#include <string_view>

namespace hud::preset_format {

inline constexpr wchar_t packageExtension[]=L".hudpreset";
inline constexpr wchar_t storageDirectory[]=L"hud-presets";

inline constexpr char packageManifest[]="WallpaperHUD.HudPreset";
inline constexpr char settingsManifest[]="WallpaperHUD.HudPresetSettings";
inline constexpr unsigned packageVersion=6;
inline constexpr unsigned bundleVersion=2;
inline constexpr unsigned catalogVersion=4;

constexpr bool supportsPackageVersion(std::uint64_t version) {
    return version==packageVersion;
}

constexpr bool isPackageManifest(std::string_view format,std::uint64_t version) {
    return format==packageManifest && supportsPackageVersion(version);
}

} // namespace hud::preset_format
