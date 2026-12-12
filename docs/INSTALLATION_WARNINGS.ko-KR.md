# 설치 경고 안내

한국어 · [English](INSTALLATION_WARNINGS.md)

[다운로드로 돌아가기](../README.ko-KR.md#다운로드)

**DMeloper's Wallpaper HUD 설치 차단 및 백신 검사 안내 🛡️**

Wallpaper HUD를 설치할 때 브라우저에서 다운로드를 제한하거나 백신이 격리 검사를 수행할 수 있습니다. 아래 화면은 같은 경고가 표시된 Block Pet의 예시입니다.

<p align="center">
  <img src="../assets/install-warnings/엣지0.png" alt="Microsoft Edge 다운로드 경고" width="28%">
  &nbsp;
  <img src="../assets/install-warnings/스마트스크린0.png" alt="Windows SmartScreen 실행 경고" width="28%">
  &nbsp;
  <img src="../assets/install-warnings/백신 1.png" alt="AhnLab V3 Lite 앱 격리 검사" width="28%">
</p>

## Q1. 왜 이런 경고가 발생하나요?

**A1. 낮은 다운로드 이력**<br>
새 설치 파일은 다운로드 이력이 적어 브라우저나 SmartScreen에서 잘 알려지지 않은 파일로 판단할 수 있습니다.

**A2. 서명되지 않은 프로그램**<br>
Wallpaper HUD 설치 파일에 Authenticode 서명이 없어 Windows가 게시자를 ‘알 수 없는 게시자’로 표시할 수 있습니다.

## Q2. 공식 설치 파일인지 어떻게 확인하나요?

[공식 릴리즈](https://github.com/d-meloper/dmelopers-wallpaper-hud/releases)에서 내려받은 **같은 버전**의 설치 파일을 확인하세요. 파일 이름은 그대로 두고 아래 `<설치 파일 경로>`를 실제 경로로 바꿔 PowerShell에서 실행합니다. 설치 파일을 실행하지 않고 GitHub에 등록된 SHA-256과 비교합니다.

~~~powershell
$file = Get-Item -LiteralPath "<설치 파일 경로>"
if ($file.Name -notmatch '^WallpaperHUD-(\d+\.\d+\.\d+)-win-x64-setup\.exe$') {
    throw '설치 파일 이름을 확인하세요.'
}
$tag = "v$($Matches[1])"
$release = Invoke-RestMethod "https://api.github.com/repos/d-meloper/dmelopers-wallpaper-hud/releases/tags/$tag"
$asset = $release.assets | Where-Object { $_.name -eq $file.Name }
$hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
$asset.digest -eq "sha256:$hash"
~~~

- **True**이면 내려받은 파일의 해시가 해당 버전의 공식 설치 파일과 일치합니다. 다운로드 이력이나 알 수 없는 게시자에 관한 경고일 때만 아래 안내를 참고하세요.
- **False**가 나오거나 확인 중 오류가 발생하면 실행을 멈추고 파일 이름과 다운로드 경로를 확인하세요. 백신이 특정 위협을 탐지했다면 해시가 같아도 실행하지 마세요. [설치 경고 이슈](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/1)에 버전, 파일 이름과 경고 내용을 알려 주세요.

## 경고창 임시 조치 방법

### Edge에서 다운로드 중 경고가 발생한 경우

1. **[···]** → **[유지]** 를 클릭합니다.

<p align="center">
  <img src="../assets/install-warnings/엣지1.png" alt="Microsoft Edge 다운로드 메뉴의 유지 버튼" width="360">
</p>

2. 삭제 버튼 우측의 **[⌵] → [그래도 계속]** 버튼을 클릭합니다.

<p align="center">
  <img src="../assets/install-warnings/엣지2.png" alt="Microsoft Edge의 그래도 계속 버튼" width="280">
</p>

### 설치 파일을 실행할 때 SmartScreen 경고가 발생한 경우

1. **[ 추가 정보 ]** 버튼을 클릭합니다.

<p align="center">
  <img src="../assets/install-warnings/스마트스크린0.png" alt="Windows SmartScreen의 추가 정보 버튼" width="360">
</p>

2. **[ 실행 ]** 을 클릭합니다.

<p align="center">
  <img src="../assets/install-warnings/스마트스크린.png" alt="Windows SmartScreen의 실행 버튼" width="360">
</p>

## 백신 임시 조치 방법

격리 검사 결과가 **알려지지 않은 새 파일**이고 공식 SHA-256과 일치하면 **‘파일 처리 방법’**에서 **[한 번만 실행]**을 선택할 수 있습니다.

<p align="center">
  <img src="../assets/install-warnings/백신 2.png" alt="AhnLab V3 Lite의 알려지지 않은 새로운 파일 안내와 파일 처리 메뉴" width="330">
</p>
