<p align="center">
  <img src="assets/hero.png" alt="DMeloper's Wallpaper HUD 대표 이미지" width="36%">
</p>

# DMeloper's Wallpaper HUD

[English](README.md) | 한국어

<p align="center">
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/latest"><img alt="최신 릴리즈" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/release.svg"></a>
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/releases"><img alt="다운로드" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/downloads.svg"></a>
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/stargazers"><img alt="GitHub 스타" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/stars.svg"></a>
</p>

DMeloper's Wallpaper HUD는 Windows 바탕화면에 자주 쓰는 앱과 폴더를 아이콘으로 배치하고, 이미지와 GIF로 꾸밀 수 있는 프로그램입니다.

직접 만든 배치를 프리셋으로 저장하거나 **Sponge HUD**처럼 미리 만들어진 장면으로 시작할 수 있습니다.

**C++ · TypeScript · Vue** · [소스 빌드 안내](docs/BUILD.ko-KR.md)

## 주요 기능

- **마우스를 올리면 이름이 나타나는 바로가기**

  <p align="center">
    <img src="assets/sponge-hotbar.png" alt="Sponge HUD에서 뒤집개 아이콘에 마우스를 올리면 ‘구글’이 표시되는 모습" width="760">
  </p>

  <br>

- **필요할 때 열고 닫을 수 있는 하위 장면**

  <p align="center">
    <img src="assets/sponge-detail-scene.png" alt="모래 가구로 꾸민 하위 장면에서 ‘모래 소파’가 강조된 모습" width="760">
  </p>

  <br>

- **객체 편집과 보관**으로 아이콘의 위치·크기·회전을 조절하고, 함께 쓰는 객체를 묶어 다른 장면에 다시 배치할 수 있습니다.
- **프리셋 가져오기와 내보내기**를 지원합니다. `.hudpreset` 파일에 담을 보관 항목과 하위 장면을 직접 선택할 수 있습니다.

## 다운로드

[**Windows x64용 최신 버전 다운로드**](https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/latest)

**Assets**에서 파일 이름이 `-win-x64-setup.exe`로 끝나는 설치 파일을 받으세요.

<a name="installation-warnings"></a>

> [!NOTE]
> 설치 파일에 Authenticode 서명이 없어 Windows에 **알 수 없는 게시자**가 표시될 수 있습니다. [설치 경고와 SHA-256 확인 방법 🛡️](docs/INSTALLATION_WARNINGS.ko-KR.md)을 확인하세요.

## 요구 사항

- Windows 10 22H2(빌드 19045) 이상 또는 Windows 11, x64
- Direct3D 11, Direct2D, DirectComposition을 지원하는 그래픽 드라이버
- 설정 창을 열려면 [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/ko-kr/microsoft-edge/webview2/) 111 이상이 필요합니다.

## 기본 사용 방법

1. 시작 메뉴에서 Wallpaper HUD를 실행하세요. 시작 메뉴 바로가기를 만들지 않았다면 설치 폴더에서 `WallpaperHUD.exe`를 실행하세요. 알림 영역의 아이콘을 우클릭해 설정을 엽니다.
2. **프리셋 → 프리셋 탐색**에서 원하는 장면을 불러옵니다. 필요한 공개 에셋도 함께 내려받습니다. **불러온 프리셋 목록**에서 장면을 선택해 적용하세요.
3. 직접 꾸미려면 알림 영역에서 **편집 모드**를 켭니다. 바탕화면의 빈 곳을 우클릭하고 **객체 추가**에서 원하는 항목을 고릅니다.
4. **프리셋 → + 새 프리셋**으로 현재 배치를 저장하세요. 다른 프리셋을 적용하면 기본 장면의 배치가 바뀝니다.

[Wallpaper HUD 에셋과 프리셋 둘러보기](https://github.com/d-meloper/dmelopers-wallpaper-hud-assets)

## 지원 및 버그 제보

설정 창이 열리지 않거나 업데이트·프리셋 적용에 문제가 생겼다면 [지원 안내](docs/SUPPORT.ko-KR.md)를 확인하세요.

[버그 제보](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/new?template=bug_report.yml) · [기능 제안](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/new?template=feature_request.yml) · [기존 이슈 검색](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues)

[Ko-fi에서 개발 후원하기](https://ko-fi.com/dmeloper)

## 크레딧

- 제작자 [DMeloper](https://github.com/d-meloper)
- 공용 설정 UI 컴포넌트의 출처 [DMeloper's Block Pet](https://github.com/d-meloper/dmelopers-block-pet)
- UI 아이콘 [Solar Icons](https://icon-sets.iconify.design/solar/), [Lucide](https://lucide.dev/), [Ant Design Icons](https://github.com/ant-design/ant-design-icons)

자세한 출처와 이용 조건은 앱의 **앱 정보 → 제3자 라이선스 안내**에서 확인할 수 있습니다.

Wallpaper HUD 자체 코드는 [MIT 라이선스](LICENSE)로 공개합니다. 제3자 코드와 리소스에는 각자의 이용 조건이 적용됩니다. [UI 및 출처 고지](ui/NOTICES.md)에서 확인할 수 있습니다.
