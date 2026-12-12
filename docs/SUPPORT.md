# Wallpaper HUD support

English | [한국어](SUPPORT.ko-KR.md) · [Back to the README](../README.md)

## Installation and updates

Download the Windows x64 installer from the [latest release](https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/latest). If Windows or your browser shows a warning, [check the file before you run it](INSTALLATION_WARNINGS.md).

To update an existing installation, open **About → Check for updates** and choose **Install update**. Wallpaper HUD verifies the download, saves the scene and settings, then exits to start setup. If setup does not open, note the error code. Check for updates again or download the latest installer from the link above.

## Settings won't open

The HUD can keep running even when Settings cannot open. Install or update the [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/), then open Settings from the notification area. The minimum runtime version is 111.

## The HUD pauses when I maximize a window

Open **Settings → Performance → When another program is fullscreen**. This setting applies to the display with the active maximized or fullscreen window. Select **Keep running** to keep animations playing. **Pause** holds the last frame. **Stop (free memory)** releases display resources.

## Presets and saved objects

- To keep your layout, use **Presets → + New preset** before applying another one. Applying a preset replaces the main scene and merges its detail scenes and saved objects.
- To open a local file, use **Presets → Explore presets → Import from file**. Select the imported preset in the list to apply it. If a required asset is unavailable, check **Assets → Explore assets**.
- Adding a saved object places a copy in the open detail scene. Close that scene first to add it to the main scene.
- When exporting a preset, select the saved objects and detail scenes to include. A shortcut to an excluded scene stays in the exported file with its action cleared. Your original preset stays intact.

## Reporting a problem

[Check existing issues](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues) or [report a bug](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/new?template=bug_report.yml). Include the app version, Windows version, the steps you took, and what appeared on screen. For a problem with a specific preset, include its name and how you imported it.

You can copy **App information** under **About → Troubleshooting and support**. If a log is available, choose **Open log folder** there. Share only the relevant lines. Remove account names, personal file paths, and private information before posting.
