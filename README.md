# Risen for Android

Native Android ARM64 port of **Risen** (PC, 2009, Piranha Bytes), built by statically recompiling the original
32-bit x86 executable and its DLLs to C, compiling that C for AArch64 with the Android NDK, and supplying an Android
Win32 / Direct3D 9 compatibility host. Direct3D 9 runs on Vulkan through DXVK, on the device's driver or a bundled
Mesa Turnip. No x86 emulator runs on the phone.

> **Work in progress.** The project is at its start: the Android skeleton is named and builds, but no game code is
> lifted yet. Nothing here plays Risen today.

**Bring your own game.** The port needs your own PC copy of Risen. This repository contains the port, its build
tools and pinned dependencies. Original executables, DLLs, game assets, the analysis of the game's code and the C
generated from it are not part of it, and they never go into the APK.

This is an unofficial fan project, not affiliated with or endorsed by Piranha Bytes or the other rights holders of
Risen. The game and its content belong to their respective owners.

## Status and priorities

1. **Lift the game.** Analyse the executable and its DLLs, lift them to C, and write the game layer.
2. **Turnip.** DXVK on Mesa's Turnip driver (Adreno GPUs) is the renderer the port is built and tuned for.
3. **A physical controller.** The game is played with a gamepad: a handheld's built-in controls or a connected
   controller.

Everything else is secondary for now: other GPUs and drivers (the system Vulkan driver, OpenGL ES), and touch
controls.

## Requirements

- Windows 10 or 11 (x64) with your PC copy of Risen installed.
- Python 3.11 or newer (`pip install pefile capstone unicorn pyelftools`).
- Android SDK with build-tools 36.0.0, platform android-37.0, CMake and NDK 27.2.12479018; a JDK 17 or newer.
- Git for Windows (meson calls its POSIX tools), and the [Vulkan SDK](https://vulkan.lunarg.com/) for
  `glslangValidator` (the shader compiler for DXVK).

## Configure

The tools find the SDK through `ANDROID_SDK_ROOT` and the JDK through `JAVA_HOME`. When something lives elsewhere,
copy `local.example.json` to `local.json` (gitignored) and set only what is not found.

```powershell
$env:ANDROID_SDK_ROOT = Join-Path $env:LOCALAPPDATA "Android\Sdk"
$env:JAVA_HOME = "C:\Path\To\JDK"
```

## Build the APK

1. **Check the toolchain** (the first run takes about 30 minutes, it fetches and builds the native libraries):

   ```powershell
   python tools/check_toolchain.py     # build/apk/risen.apk, with no game code yet
   ```

   It builds a stand-in for the lifted code, so the APK installs and its launcher opens without Risen.
2. **Lift the game.** Not done yet: the analysis, the lift driver and the generated C come next. Until then the
   build has no game in it.

The native libraries the APK bundles are built from upstream sources; the repository holds no prebuilt binaries.
`ext/android-port-build/tools/build_android.py` (run by `build_apk.py`) first runs
`ext/android-port-native-libs/tools/fetch_sources.py`, which downloads the pinned sources into
`ext/android-port-native-libs/build/src/`, then builds OpenAL Soft, DXVK, Mesa's Turnip driver and vkd3d-shader.

`build_apk.py` signs with a local debug key (`build/android/debug.keystore`) unless a release key is configured
(see below). An APK installs as an update only over one signed with the same key.

## Identity

These names are set and should stay stable once a release is out:

- Application id and Java package: `com.risenrecomp.port`. It cannot change after the first public release.
- Native library `librisen.so`; APK `risen.apk`.
- Log tag `RIsen`; the host writes `risen.log` (and `risen-crash.txt`) into the app's userdata folder.
- `PortCrypto`'s key alias and magic values become part of what the game stores: never change them after the first
  release.

## Releases and updates

The launcher checks this repository's GitHub releases for a newer version (at most every 6 hours, and on
**Check for updates**). It reads `update.json` from the latest release, shows the new version with its notes, and
opens the APK's link in the browser; the player installs it from there.

To publish a release:

1. **Tag the version**: `git tag v0.1.0-dev` (MAJOR.MINOR[.PATCH], optionally `-dev`, `-alpha`, `-beta` or `-rc`
   with a digit). `build_apk.py` takes the version from a `v*` tag on the checked-out commit (or `--version`), and
   derives the versionCode from it, so every later version installs over an earlier one.
2. **Build with the release key**. Updates install only over an APK signed with the same key, so every release must
   use the same keystore; keep it, and its password, outside the repository:

   ```powershell
   $env:PORT_KEYSTORE = "keys\risen-release.jks"                     # or "keystore" in local.json
   $env:PORT_KEY_ALIAS = "release"                                   # or "key_alias" in local.json
   $env:PORT_KEYSTORE_PASSWORD_FILE = "keys\risen-release.password"  # or "keystore_password_file";
   python ext/android-port-build/tools/build_apk.py                  # or PORT_KEYSTORE_PASSWORD
   ```

   `keys/` is gitignored; back the keystore and its password up elsewhere too. A new keystore:
   `keytool -genkeypair -keystore risen-release.jks -alias release -keyalg RSA -keysize 4096 -validity 10000`.
   Losing it means no further updates for existing installs.
3. **Publish a GitHub release** for the tag with the APK attached, not marked as a pre-release (pre-releases are
   not offered to players). The workflow `.github/workflows/update-manifest.yml` then builds `update.json` from the
   APKs of all releases and attaches it to the latest one. It needs **Settings → Actions → General → Workflow
   permissions: Read and write**; the first time, run it by hand (**Actions → Update manifest → Run workflow**).

## Install and supply the game

1. Install the APK (Android 11+, arm64-v8a): `adb install -r --no-incremental build/apk/risen.apk`.
   (Incremental installs leave copies of earlier versions behind on some devices until a reboot.)
2. Copy the game's installation folder to the device, for example to `/sdcard/Risen/game`. In the launcher choose
   **Folder…** or **ZIP archive…** on the **Game** page.
3. **Play**. The game's settings, saves and logs are in `Android/data/com.risenrecomp.port/files/userdata`
   (`risen.log`; an empty `verbose` file there turns on the host's verbose log).

## Checks

```powershell
python ext/android-port-launcher/tools/launcher.py check --spec android/port.json   # the launcher's description of the port
python ext/android-port-launcher/tools/icons.py check android/app/res                 # the app icons
python ext/android-win32-d3d9-host/tools/check_host_generic.py --word risen           # the host names no game
```

## Repository layout

| Path | Contents |
| --- | --- |
| `android/game/` | The game layer: `port_game.h` (paths, executable, log names, Java package, Steam app id), `build.json` (library and APK names, wraps, optimisation lists) |
| `android/app/` | The manifest, the icons, the activity (`GameActivity`), `PortConfig` and `PortCrypto` (Win32 protected data) |
| `android/port.json` | The launcher's description of the port: its pages, renderers, options and the game files it looks for |
| `config/modules.json` | The modules to lift (empty until the game is analysed) |
| `tools/check_toolchain.py` | Builds the APK with no game lifted yet |
| `ext/` | The six shared repositories as git subtrees: host, native libraries, lifter, launcher, app, build tools |
| `.github/` | Workflows for `update.json`, issue forms, and the issue language and duplicate checks |

The shared repositories and their upstream links are described in the [android-port-devkit](https://github.com/Plastiquewind/android-port-devkit)
(architecture, pitfalls and a Claude Code plugin with skills for the whole workflow). Update them with

```powershell
git subtree pull --prefix ext/<name> https://github.com/Plastiquewind/<name>.git main --squash
```

## License

GPL-3.0-or-later (`LICENSE`). The shared repositories and the components they build keep their own licenses and
notices, listed in `THIRD_PARTY_NOTICES.md`, which the launcher shows. The original game's files belong to their
owners and are never part of the repository or the APK.
