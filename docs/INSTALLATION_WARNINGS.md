# Installation warnings

[한국어](INSTALLATION_WARNINGS.ko-KR.md) · English

[Back to Download](../README.md#download)

**DMeloper's Wallpaper HUD installation and antivirus warnings 🛡️**

When you install Wallpaper HUD, your browser may restrict the download or antivirus software may scan it in quarantine. The screenshots show the same warnings in Block Pet.

<p align="center">
  <img src="../assets/install-warnings/en/edge-download-warning.png" alt="Microsoft Edge download warning" width="28%">
  &nbsp;
  <img src="../assets/install-warnings/en/smartscreen-more-info.png" alt="Windows SmartScreen execution warning" width="28%">
  &nbsp;
  <img src="../assets/install-warnings/en/v3-isolation-scan.png" alt="AhnLab V3 Lite app quarantine scan" width="28%">
</p>

## Q1. Why do these warnings appear?

**A1. The program has few downloads**<br>
Browsers and SmartScreen may warn when a new installer has little download or reputation history.

**A2. The program is not code-signed**<br>
The Wallpaper HUD installer has no Authenticode signature, so Windows may show it as coming from an unknown publisher.

## Q2. How do I verify the official installer?

Keep the original filename from the [official release](https://github.com/d-meloper/dmelopers-wallpaper-hud/releases). Replace `<installer path>` with the path to the downloaded file and run the following in PowerShell. It compares the file's SHA-256 with GitHub's digest for that exact version without running the installer.

~~~powershell
$file = Get-Item -LiteralPath "<installer path>"
if ($file.Name -notmatch '^WallpaperHUD-(\d+\.\d+\.\d+)-win-x64-setup\.exe$') {
    throw 'Check the installer filename.'
}
$tag = "v$($Matches[1])"
$release = Invoke-RestMethod "https://api.github.com/repos/d-meloper/dmelopers-wallpaper-hud/releases/tags/$tag"
$asset = $release.assets | Where-Object { $_.name -eq $file.Name }
$hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
$asset.digest -eq "sha256:$hash"
~~~

- **True** means the file matches the official installer for that version. Use the steps below only for a reputation or unknown publisher warning.
- If you get **False** or an error, stop and check the filename and download source. If your antivirus reports a specific threat, do not run the file even if the hash matches. Share the version, filename and warning text in the [installation warnings issue](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/1).

## Warning workarounds

### If Microsoft Edge warns during the download

1. Click **[···] → [Keep]**.

<p align="center">
  <img src="../assets/install-warnings/en/edge-keep.png" alt="Keep in the Microsoft Edge download menu" width="360">
</p>

2. Click **[⌵]** next to **[Delete]**, then **[Keep anyway]**.

<p align="center">
  <img src="../assets/install-warnings/en/edge-keep-anyway.png" alt="Keep anyway in Microsoft Edge" width="280">
</p>

### If SmartScreen warns when running the installer

1. Click **[More info]**.

<p align="center">
  <img src="../assets/install-warnings/en/smartscreen-more-info.png" alt="More info in Windows SmartScreen" width="360">
</p>

2. Click **[Run anyway]**.

<p align="center">
  <img src="../assets/install-warnings/en/smartscreen-run-anyway.png" alt="Run anyway in Windows SmartScreen" width="360">
</p>

## Antivirus workaround

If the quarantine scan only reports an **unknown new file** and the official SHA-256 matches, you can choose **[Run once]** under **[Specify an action to take]**.

<p align="center">
  <img src="../assets/install-warnings/en/v3-file-actions.png" alt="AhnLab V3 Lite unknown new file notice and file-handling options" width="330">
</p>
