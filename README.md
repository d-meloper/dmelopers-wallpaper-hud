<p align="center">
  <img src="assets/hero.png" alt="DMeloper's Wallpaper HUD hero image" width="36%">
</p>

# DMeloper's Wallpaper HUD

English | [한국어](README.ko-KR.md)

<p align="center">
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/latest"><img alt="Latest release" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/release.svg"></a>
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/releases"><img alt="Downloads" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/downloads.svg"></a>
  <a href="https://github.com/d-meloper/dmelopers-wallpaper-hud/stargazers"><img alt="GitHub stars" src="https://raw.githubusercontent.com/d-meloper/dmelopers-wallpaper-hud/badges/stars.svg"></a>
</p>

DMeloper's Wallpaper HUD lets you put shortcuts to apps and folders on your Windows desktop and customize them with images and GIFs.

Save your own layout as a preset or start with a ready-made scene like **Sponge HUD**.

**C++ · TypeScript · Vue** · [Build from source](docs/BUILD.md)

## Main Features

- **Shortcuts that show their names on hover**

  <p align="center">
    <img src="assets/sponge-hotbar.png" alt="The Sponge HUD hotbar showing a Google tooltip over the spatula shortcut" width="760">
  </p>

  <br>

- **Detail scenes you can open and close on demand**

  <p align="center">
    <img src="assets/sponge-detail-scene.png" alt="A detail scene made of sand furniture with the sofa highlighted" width="760">
  </p>

  <br>

- **Object editing and reuse** let you move, resize and rotate icons, then save a group of objects to use in another scene.
- **Preset import and export** let you choose which saved objects and detail scenes to include in a `.hudpreset` file.

## Download

[**Download the latest version for Windows x64**](https://github.com/d-meloper/dmelopers-wallpaper-hud/releases/latest)

Under **Assets**, download the installer whose name ends in `-win-x64-setup.exe`.

<a name="installation-warnings"></a>

> [!NOTE]
> The installer has no Authenticode signature, so Windows may show **Unknown publisher**. [See installation warnings and how to check the SHA-256 digest 🛡️](docs/INSTALLATION_WARNINGS.md).

## Requirements

- Windows 10 22H2 (build 19045) or later, or Windows 11, on x64
- A graphics driver with Direct3D 11, Direct2D and DirectComposition support
- [Microsoft Edge WebView2 Evergreen Runtime](https://developer.microsoft.com/en-us/microsoft-edge/webview2/) 111 or later to open Settings

## Basic Usage

1. Launch Wallpaper HUD from the Start menu. If you skipped the Start menu shortcut, run `WallpaperHUD.exe` from the installation folder. Right-click its icon in the notification area to open Settings.
2. Go to **Presets → Explore presets** and import a scene. The app also downloads the public assets it needs. Select the scene under **Imported presets** to apply it.
3. To make your own layout, turn on **Edit mode** from the notification area. Right-click an empty area of the desktop and choose **Add object**.
4. Use **Presets → + New preset** to save your layout. Applying another preset replaces the main scene layout.

[Browse Wallpaper HUD assets and presets](https://github.com/d-meloper/dmelopers-wallpaper-hud-assets)

## Support and Feedback

If Settings won't open or you need help with updates or presets, see the [support guide](docs/SUPPORT.md).

[Report a bug](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/new?template=bug_report.yml) · [Suggest a feature](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues/new?template=feature_request.yml) · [Search issues](https://github.com/d-meloper/dmelopers-wallpaper-hud/issues)

[Support development on Ko-fi](https://ko-fi.com/dmeloper)

## Credits

- Created by [DMeloper](https://github.com/d-meloper)
- Shared settings interface components adapted from [DMeloper's Block Pet](https://github.com/d-meloper/dmelopers-block-pet)
- UI icons from [Solar Icons](https://icon-sets.iconify.design/solar/), [Lucide](https://lucide.dev/) and [Ant Design Icons](https://github.com/ant-design/ant-design-icons)

For attribution and license terms, see **About → Third-party licenses** in the app.

Wallpaper HUD's own code is available under the [MIT License](LICENSE). Third-party code and assets retain their own terms. See the [UI and attribution notices](ui/NOTICES.md).
