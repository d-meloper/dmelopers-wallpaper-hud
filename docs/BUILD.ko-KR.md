# Wallpaper HUD 소스 빌드

[English](BUILD.md) | 한국어 · [README](../README.ko-KR.md)

## 빌드 요구 사항

- Windows x64, MSVC v143 `14.44.35207` 도구 집합이 들어 있는 Visual Studio 2022 C++ Build Tools, Windows SDK `10.0.26100.0`
- Visual Studio의 **Windows용 C++ CMake 도구** 구성 요소(CMake 3.25 이상)
- PowerShell 7, npm 및 Node.js(20.x는 20.19 이상, 22.x는 22.13 이상, 또는 24 이상)
- 카탈로그 서명 검증기를 빌드할 Cargo와 `x86_64-pc-windows-msvc` 대상 Rust 도구 체인
- 설정 창을 열려면 [WebView2 Evergreen Runtime](https://developer.microsoft.com/ko-kr/microsoft-edge/webview2/) 111 이상

## 로컬 빌드

PowerShell 7에서 저장소 루트로 이동한 뒤 아래 명령을 실행하세요. 빌드 도구가 Visual Studio에 포함된 CMake의 경로를 찾습니다.

```powershell
. ./tools/hud-build-tools.ps1
$toolchain = Get-HudWindowsBuildToolchain
& $toolchain.Cmake --preset windows-image-probe "-DCMAKE_GENERATOR_INSTANCE:PATH=$($toolchain.GeneratorInstance)"
& $toolchain.Cmake --build --preset image-probe-release --target WallpaperHUDStudio
```

실행 파일은 `out/image-probe/Release/WallpaperHUDStudio.exe`에 생성됩니다. 아래 명령은 로컬 사용자 앱을 빌드하고 실행 파일 경로를 출력합니다.

```powershell
pwsh -NoProfile -File tools/build-user-hud.ps1 -CoreOnly
```

로컬 빌드는 빌드 시 지정한 신뢰 설정을 사용합니다. 위 명령에는 공식 앱 업데이트 피드와 서명 카탈로그의 신뢰 설정이 빠져 있습니다. 설치기 제작과 릴리즈 검증 방식은 [WiX 패키징 안내](../installer/wix/README.md)와 [앱 업데이트 피드 계약](../contracts/app-update/README.md)을 참고하세요.

## 공개 소스와 배포 파일

네이티브 앱, 환경 설정 UI, 설치기, 업데이트 처리, 카탈로그 서명 검증, 빌드 도구와 컴파일에 필요한 기본 리소스를 공개합니다. 로컬 프로필, 개인키, 개발 작업 기록, 별도로 배포하는 팩의 미디어 제작 원본은 저장소 밖에서 관리합니다. 해당 팩을 사용하는 테스트에는 별도 픽스처가 필요합니다. [공개 에셋과 프리셋 둘러보기](https://github.com/d-meloper/dmelopers-wallpaper-hud-assets).

GitHub 설치기에는 Authenticode 서명이 없습니다. 내려받은 파일의 SHA-256을 해당 릴리즈 태그의 자산 해시와 비교하면 게시한 파일과 일치하는지 확인할 수 있습니다. [설치 경고와 해시 확인 안내](INSTALLATION_WARNINGS.ko-KR.md).
