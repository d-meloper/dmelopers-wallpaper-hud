# Build Wallpaper HUD from source

English | [한국어](BUILD.ko-KR.md) · [README](../README.md)

## Build requirements

- Windows x64, Visual Studio 2022 C++ Build Tools with MSVC v143 toolset version `14.44.35207`, and Windows SDK `10.0.26100.0`
- CMake 3.25 or later, PowerShell 7, Node.js 20.11 or later, and npm
- A Rust toolchain with Cargo and the `x86_64-pc-windows-msvc` target for the catalog signature verifier
- [WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/) 111 or later to open Settings

## Build locally

From the repository root, build Studio with the Windows preset.

```powershell
cmake --preset windows-image-probe
cmake --build --preset image-probe-release --target WallpaperHUDStudio
```

The executable is at `out/image-probe/Release/WallpaperHUDStudio.exe`. The following command builds a local user application and prints the executable path.

```powershell
pwsh -NoProfile -File tools/build-user-hud.ps1 -CoreOnly
```

Local builds use the trust configuration supplied at build time. The command above omits the trust settings for the official app update feed and signed public catalog. See the [WiX packaging guide](../installer/wix/README.md) for installer generation and the [update feed contract](../contracts/app-update/README.md) for release verification.

## Source and release files

This repository includes the native app, Settings UI, installer, updater, catalog verifier, and build tools. It also includes the base resources needed to compile the app. Local profiles, private keys, development records, and production artwork sources for separately distributed packs stay outside the repository. Tests that use those packs require their own fixtures. [Browse published assets and presets](https://github.com/d-meloper/dmelopers-wallpaper-hud-assets).

The GitHub installer has no Authenticode signature. Compare its SHA-256 with the asset digest for the exact release tag. The digest checks the downloaded file against the published bytes. [Installation warnings and digest instructions](INSTALLATION_WARNINGS.md).
