# Risen for Android

[![Listed on PlayPorted](https://playported.com/badge.svg)](https://playported.com/ports/4134-risen/)

Native Android ARM64 port of **Risen** (PC, Steam), built by statically recompiling the original 64-bit x86-64
`Risen.exe` and the DLLs it loads to C, compiling that C for AArch64 with the Android NDK, and supplying an Android
Win32 / Direct3D 9 compatibility host. Direct3D 9 runs on Vulkan through DXVK, on the device's driver or a bundled
Mesa Turnip (PanVK on Mali GPUs, experimental), or on OpenGL ES 3.2 through the host's own renderer. No x86 emulator
runs on the phone.

> **The original port.** This repository is the original Risen Android port, and its official builds are published
> only on its [Releases](https://github.com/Plastiquewind/RisenRecomp/releases) page. Builds from forks are made and
> supported by their authors, not by this project.

> **Work in progress.** The port is under active development. Expect bugs, missing pieces and changes between
> builds.

**Bring your own game.** The port needs the files of the **Steam version** of Risen (Steam app id 40300). This
repository contains the port, its build tools and pinned dependencies. Original executables, DLLs, game assets,
the analysis of the game's code and the C generated from it are not part of it; every input is checked against the
SHA-256 of the Steam build recorded in `config/modules.json`.

This is an unofficial fan project, not affiliated with or endorsed by Piranha Bytes, Deep Silver or their parent
companies. The game and its content belong to their respective owners.

## Status and priorities

The port runs on a device and is under development. Its priorities are:

1. **Turnip.** DXVK on Mesa's Turnip driver (Adreno 6xx/7xx) is the renderer the port is built and tuned for.
2. **A physical controller.** The game is played with a gamepad: a handheld's built-in controls or a connected
   controller.
3. **Android devices with active cooling.** The game needs sustained CPU and GPU performance; handhelds with a fan
   hold it, passively cooled phones throttle.

Everything else is secondary: other drivers on Adreno (the system Vulkan driver, the OpenGL ES renderer), touch-only
play, and phones without active cooling. These may work, but get less attention and testing.

**Adreno GPUs are supported; Mali GPUs are an experiment.** On ARM Mali and Immortalis GPUs the launcher offers DXVK on
Mesa's PanVK driver as an experimental renderer, next to OpenGL ES. It may be slow, show glitches or not start at all on
a given device. Bug reports from Mali devices are welcome and stay open, but they get less attention and may not be fixed.

Devices with any other GPU (Samsung Xclipse, Imagination PowerVR and others) may run the port, but problems on them are
not investigated or fixed, and bug reports from them are closed. The launcher says so once, before the first start.

Pull requests that fix something on a GPU other than Adreno are considered, but the maintainer can check few such
devices, if any: such a pull request must not change anything on Adreno, must include evidence from the contributor's own
device (device, GPU, driver version, before and after), and may break again in a later release without notice.

Tested on a Retroid Pocket 5 (Snapdragon 865, Adreno 650, active cooling). Menus, a new game, gameplay, Bink
movies, FMOD sound, saves with thumbnails, a physical controller and the on-screen pad work, with DXVK on Turnip
and with OpenGL ES.

The experimental PanVK renderer was tested on one Mali device, a Samsung Galaxy S21 (Exynos 2100, Mali-G78): the menu,
a new game with its opening movie and the first minutes on the beach ran without a visible fault. Standing in one place
at 1280x720 it ran about as fast as OpenGL ES there, 45 fps against 40 to 44 on a cool phone. Both slow down to 30 to 37
fps or less once the phone is hot.

## Requirements

- Windows 10 or 11 (x64) with the Steam version of Risen installed.
- Python 3.11 or newer with the packages of `requirements.txt`.
- Android SDK with build-tools 36.0.0, platform android-37 (the newest installed platform works) and NDK
  27.2.12479018; JDK 17 or newer.
- Git, and the shared repositories as submodules (`git submodule update --init --recursive`).

The native libraries are built from upstream sources with tools that `fetch_sources.py` downloads, except the
experimental PanVK driver for Mali GPUs, which `fetch_panvk.py` downloads finished; the repository holds no prebuilt
binaries and needs no Vulkan SDK.

## Configure

The APK build finds the game's installation through `RISEN_GAME_DIR`, `game_dir` in `local.json`, or else Steam's
library folders; the SDK through `ANDROID_SDK_ROOT` and the JDK through `JAVA_HOME`. When something lives elsewhere,
copy `local.example.json` to `local.json` (gitignored) and set it there.

The lifting tools read the installation from `RISEN_DIR` (by default
`C:\Program Files (x86)\Steam\steamapps\common\Risen`). The APK build takes the app icon from it, and, only without
`android/app/res/drawable-nodpi/game_splash.jpg`, composes the loading screen from its `bin/splash.bmp`.

```powershell
python -m pip install -r requirements.txt
$env:ANDROID_SDK_ROOT = Join-Path $env:LOCALAPPDATA "Android\Sdk"
$env:JAVA_HOME = "C:\Path\To\JDK"
```

## Build the APK

1. **Build the native libraries once** (DXVK with its bridge, vkd3d-shader, Mesa Turnip). The first run downloads a
   few hundred MB and compiles Mesa, which adds about half an hour; later builds reuse both.

   ```powershell
   python ext/android-port-native-libs/tools/fetch_sources.py --only dxvk --only host-tools
   python ext/android-port-native-libs/tools/build_dxvk.py
   python ext/android-port-native-libs/tools/build_vkd3d.py
   python ext/android-port-native-libs/tools/fetch_sources.py --only mesa
   python ext/android-port-native-libs/tools/build_turnip.py
   python ext/android-port-native-libs/tools/fetch_panvk.py    # the PanVK driver for Mali GPUs
   ```

2. **Lift the game's images once** (the executable and every DLL it loads; `--list` names them):

   ```powershell
   foreach ($module in "risen-exe", "sharedbase", "ffcore", "ffc", "filesystem2", "engine", "game", "script",
                       "gui2", "importer", "music", "script-game", "binkw64", "fmod") {
       python tools/lift_module.py $module
   }
   ```

   It writes `game_pc/` (the rebased images), `analysis/`, `generated/` (the C) and `config/modules.json`, all
   derived from your copy of the game; `game_pc/`, `analysis/` and `generated/` are gitignored.

3. **Build the library and the APK:**

   ```powershell
   python ext/android-port-build/tools/build_android64.py
   python ext/android-port-build/tools/build_apk.py --host64
   ```

   A full build takes a while: most of it is the lifted sources (the largest translation unit is hundreds of MB of
   C), which are cached per input, so host-only changes rebuild in a minute or two. The APK lands in
   `build/apk/risen.apk`.

The app icon comes from the largest icon image of `Risen.exe`, and the loading screen from
`android/app/res/drawable-nodpi/game_splash.jpg` or, without that image, from the installation's `bin/splash.bmp`;
the launcher backdrop is that `game_splash.jpg` blurred and darkened, or, without it, a dark backdrop drawn by
`tools/launcher_art.py` itself (`tools/game_build.py`); the backdrop never comes from the installation.

`build_apk.py` signs with a local debug key (`build/android/debug.keystore`) unless a release key is configured
(see below). An APK installs as an update only over one signed with the same key.

## Releases and updates

The launcher checks this repository's GitHub releases for a newer version (at most every 6 hours, and on
**Check for updates**). It reads `update.json` from the latest release, shows the new version with its notes, and
opens the APK's link in the browser; the player installs it from there.

To publish a release:

1. **Tag the version**: `git tag v0.1.0` (MAJOR.MINOR[.PATCH], optionally `-dev`, `-alpha`, `-beta` or `-rc` with a
   digit). `build_apk.py` takes the version from a `v*` tag on the checked-out commit (or `--version`) and derives
   the versionCode from it, so every later version installs over an earlier one: 0.1.0-dev is 10010, 0.1.0-rc1
   10071, 0.1.0 10099.
2. **Build with the release key**. Updates install only over an APK signed with the same key, so every release must
   use the same keystore; keep it, and its password, outside the repository:

   ```powershell
   $env:PORT_KEYSTORE = "keys\release.jks"                      # or "keystore" in local.json
   $env:PORT_KEY_ALIAS = "release"                             # or "key_alias" in local.json
   $env:PORT_KEYSTORE_PASSWORD_FILE = "keys\release.password"  # or "keystore_password_file";
   python ext/android-port-build/tools/build_apk.py --host64    # or PORT_KEYSTORE_PASSWORD
   ```

   `keys/` is gitignored; back the keystore and its password up elsewhere too.

   A new keystore: `keytool -genkeypair -keystore keys/release.jks -alias release -keyalg RSA -keysize 4096
-validity 10000`. Losing it means no further updates for existing installs.

3. **Publish a GitHub release** for the tag with the APK attached, not marked as a pre-release (pre-releases are not
   offered to players). The workflow `.github/workflows/update-manifest.yml` then builds `update.json` from the APKs
   of all releases and attaches it to the latest one. It needs **Settings → Actions → General → Workflow
   permissions: Read and write**; the first time, run it by hand (**Actions → Update manifest → Run workflow**).

## Install and supply the game

1. Install the APK (Android 11+, arm64-v8a): download `risen.apk` from the
   [latest release](https://github.com/Plastiquewind/RisenRecomp/releases/latest), or install your own build with
   `adb install -r --no-incremental build/apk/risen.apk`. (Incremental installs leave copies of earlier versions
   behind on some devices until a reboot; an uninstall deletes the saves.) Release APKs are signed with the release
   key, so a build signed with your debug key does not install over one, and the other way round, without an
   uninstall.
2. Copy the `bin` and `data` folders of the Steam installation to the device, for example to `/sdcard/Risen/game`,
   or pack them into a ZIP. In the launcher choose **Folder…** or **ZIP archive…** on the **Game** page.
3. **Choose a renderer** on the **Display & graphics** page:
   - **DXVK (Turnip)**: DXVK on the bundled Mesa Turnip driver, for Adreno 6xx/7xx. The default where it runs, and
     the fastest.
   - **DXVK (Vulkan)**: DXVK on the device's own Vulkan driver, which needs Vulkan 1.3 and DXT (BC) textures.
   - **DXVK (PanVK) · experimental**: DXVK on the bundled Mesa PanVK driver, offered on Mali GPUs only. OpenGL ES stays
     the default there.
   - **OpenGL ES**: the host's Direct3D 9 on OpenGL ES 3.2, for devices where neither DXVK choice runs. It works on
     any GPU, but is slower than DXVK and shows some small rendering artifacts.
4. **Play**. The game's settings, saves and logs are in `Android/data/com.risenrecomp.port/files/userdata`
   (`risen.log`; `risen-crash.txt` after a crash). An empty file named `verbose` in that folder turns on the host's
   verbose log.

## Launcher options

Besides the game files and the renderer, the launcher offers:

- **Frame rate limit** (Display & graphics): 30, 40, 45 or 60 fps (the default), or the screen's highest refresh
  rate.
- **FPS counter** (Display & graphics): off (the default), frame rate and frame times, or those plus the system:
  CPU and its clocks, the game's load, GPU and driver, memory, thermal state, battery, screen.
- **Skip the opening videos** (Game): off by default. With it on, the game starts without the publisher and
  developer logos.
- **On-screen controls** and their opacity (Controls); see below.
- **Crash monitor** (Diagnostics): off by default. With it on, the game is started from a second process that stays
  behind and, when the game stops unexpectedly, shows why from `risen-crash.txt`, ready to be attached to an issue.
- **Remove files the game does not use…** (Storage, on the Game page): deletes what the port never reads from the
  game folder, after showing the count and size: the Steam install script and any `redist` folder, `steam_appid.txt`,
  the Steam, Discord and crash-report DLLs the port stands in for, and the Windows splash image. The game's data, its
  other DLLs and `Risen.exe` stay.
- **Language** (About): the launcher's texts in English, Russian, German or Polish (the system's language by
  default). The game's own language is the one of the installation you copied.

The launcher also checks this repository's releases for updates; see below.

### Settings menu in the game

The frame rate limit, the FPS counter, the on-screen controls, their opacity and the camera control can also be changed
while the game runs, and take effect at once. The menu opens by swiping the handle at the edge of the screen inwards, by
holding Select (Back) on a gamepad, or with Android's Back key; Back, B or a tap beside the menu closes it. The game and
its sound stand still meanwhile. The menu also moves and resizes the buttons of the on-screen pad (kept in
`touch-layout.txt` in userdata), and moves or hides the handle itself. A keyboard's Escape key still goes to the game.

## Controls

The game runs in controller mode, as Steam launches it for a gamepad.

- **A physical controller** is XInput controller 0, reported to the game from the start, as on Windows. Triggers,
  sticks and stick clicks, the d-pad, the face and shoulder buttons, Back and Start are mapped.
- **The on-screen pad** is an Xbox 360 pad drawn over the game, and is controller 0 while it is shown:
  - The left part of the screen is a floating movement stick that starts where the thumb lands and follows it past
    its rim; dragging anywhere else turns the camera, faster the faster the finger moves.
  - A/B/X/Y sit at the bottom right, the d-pad on the left, LT above LB and RT above RB in the top corners, Back and
    Start at the top centre, and the stick clicks LS and RS along the bottom edge. Buttons answer with a short
    vibration.
  - The game's menus are worked with the pad's buttons. In controller mode they ignore the mouse, so tapping a menu
    entry does nothing.
  - The small arrow button at the bottom centre folds the pad away and brings it back. While it is folded, touches
    other than that button do nothing.
- **On-screen controls** (Controls page) chooses when the pad is shown:
  - _Auto_ (the default): shown while no physical gamepad is connected. Connecting one, or pressing any of its
    buttons, hides the pad; touching the screen or disconnecting the last gamepad shows it again. The touch that
    brings the pad back does nothing else.
  - _Always visible_: the pad stays, and it is controller 0 even when a physical gamepad is connected, so that
    gamepad's input is not used.
  - _Always hidden_: no pad.

  With _Always hidden_, the touchscreen is a mouse: one finger moves the pointer, and touching holds the left
  button. The game's menus ignore it in controller mode, so they need a gamepad or a keyboard.

- **On-screen controls opacity** (Controls page) sets how strongly the pad is drawn, from 10 to 100 percent
  (60 by default).

## Checks

```powershell
python ext/android-port-launcher/tools/launcher.py check --spec android/port.json
```

A build is a release candidate only after the exact APK has run on a device: launcher, game start, a save, a
cutscene, sound and both input paths. The shared repositories' own checks live with them under `ext/`.

## Repository layout

| Path                           | Contents                                                                                                                                                                                                    |
| ------------------------------ | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `android/game`                 | What the host needs to know about Risen: `port_game.h` (guest paths, executable, log names, Java package), the tables and hooks (`game.c`, `build.json`) and the pinned module list (`config/modules.json`) |
| `android/app`                  | The game activity, the on-screen pad and icons; manifest and resources                                                                                                                                      |
| `android/port.json`            | The launcher's description of the port: renderers, game parts, options, update repository                                                                                                                   |
| `tools`                        | This game's tools: the per-module lift driver (`lift_module.py`), the APK build hook (`game_build.py`), the launcher art and the toolchain smoke test                                                       |
| `ext/android-win32-d3d9-host`  | The Win32 / Direct3D 9 host, its 64-bit runtime, the generic shims and the Direct3D 9 on OpenGL ES renderer with MojoShader (git submodule)                                                                 |
| `ext/x86-recomp-lifter`        | The x86-64-to-C lift on pcrecomp (git submodule)                                                                                                                                                            |
| `ext/android-port-native-libs` | DXVK with the port's bridge, Mesa Turnip, vkd3d-shader, built from pinned sources (git submodule)                                                                                                           |
| `ext/android-port-launcher`    | The launcher (git submodule)                                                                                                                                                                                |
| `ext/android-port-app`         | Shared Java of the game activity: crash journal, game files in a folder or ZIP, FPS overlay, system info (git submodule)                                                                                    |
| `ext/android-port-build`       | The native and APK builders, PE tables and device tools (git submodule)                                                                                                                                     |

## License and credits

The port is licensed under the GNU General Public License, version 3 or (at your option) any later version; see
`LICENSE`. Its core, the 64-bit host that runs the lifted x86-64 code on Android and the 64-bit lifting tools, was
written for this port. Other parts come from [phys-winner](https://github.com/phys-winner)'s ports (GPL-3.0), by way
of the shared repositories made from the [Batman: Arkham City port](https://github.com/Plastiquewind/BatmanArkhamCityRecomp)
by this port's author, which was built on phys-winner's
[Unreal Tournament 3 port](https://github.com/phys-winner/pc_decomp_ut3):

- the OpenGL ES renderer's Direct3D 9 (`d3d9_*.c` in `ext/android-win32-d3d9-host`), from their Heroes of Might and
  Magic V port;
- the launcher, and the reader that plays the game from a stored ZIP (`zipmount.c`), from their launcher base;
- DXVK's Android window code, from their Frostpunk port;
- the build tools in `ext/android-port-build`.

The x86-64 lift is generated by pcrecomp. Third-party components keep their own licenses, listed with their notices
in `THIRD_PARTY_NOTICES.md`: pcrecomp, MojoShader, DXVK, vkd3d-shader, libadrenotools, Mesa Turnip and Mesa PanVK,
among others.

Many thanks to phys-winner, the author of the [BioShock port](https://github.com/phys-winner/pc_decomp_bs1),
for the references and the inspiration.

The loading screen `android/app/res/drawable-nodpi/game_splash.jpg` is the header image of gameblur's
[editorial on Risen](https://gameblur.net/editorial/risen-is-at-its-best-when-youre-breaking-it/) (Andrew Logue,
6 February 2023). It is not covered by the GPL and Risen's imagery belongs to its rights holders; see
`THIRD_PARTY_NOTICES.md`. Remove that file and the build composes the loading screen from your own
`bin/splash.bmp` instead.
