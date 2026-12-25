# Risen Android port: notes for agents

A native Android ARM64 port of Risen (Steam PC build, app id 40300): the 64-bit x86-64 `Risen.exe` and the DLLs it
loads are statically recompiled to C, compiled for ARM64 with the 64-bit side of the Win32 / Direct3D 9 host
(`host64_*` in `ext/android-win32-d3d9-host`), and rendered through DXVK (on Turnip or the device's Vulkan driver) or
OpenGL ES. Start with [README.md](README.md), then the architecture and pitfalls shared by every port in
[android-port-devkit](https://github.com/Plastiquewind/android-port-devkit): read its `docs/ARCHITECTURE.md` and
`docs/PITFALLS.md` from a clone next to this repository (`../android-port-devkit/docs/`), or on GitHub where there is
none.

`NOTES.md` (the short handoff) and `STATE.md` (the detail behind it) at the repository root are untracked, private
working notes: read them before starting, and add a dated entry for anything learned that the code and git history
do not record.

## Layout

`android/game` is the game layer (`port_game.h`, `game.c`, `build.json`), `android/app` the game's Java,
`android/port.json` the launcher spec, `config/` the pinned inputs (`modules.json`), `tools/` this game's tools
(`lift_module.py`, `game_build.py`, `launcher_art.py`, `check_toolchain.py`). `ext/` holds the shared repositories as
git submodules (clone with `--recursive`), each with its own `CLAUDE.md`:

| Folder | Repository |
| --- | --- |
| `ext/android-win32-d3d9-host` | Plastiquewind/android-win32-d3d9-host |
| `ext/android-port-native-libs` | Plastiquewind/android-port-native-libs |
| `ext/x86-recomp-lifter` | Plastiquewind/x86-recomp-lifter |
| `ext/android-port-launcher` | Plastiquewind/android-port-launcher |
| `ext/android-port-app` | Plastiquewind/android-port-app |
| `ext/android-port-build` | Plastiquewind/android-port-build |

The android-port-devkit plugin has procedures for this work (`analyze-and-lift` with its 64-bit path, `device-loop`,
`triage-crash`, `relift-function`, `implement-win32-api`, `perf-profile`, `release`, `try-changes`).
`.claude/settings.json` enables it for this repository, so Claude Code offers to install it on the first session
here; by hand it is `/plugin marketplace add Plastiquewind/android-port-devkit` and
`/plugin install android-port-devkit@android-port-devkit`.

At the start of port work, load the devkit's `orchestrate` skill and follow it: it says which model each phase
needs (Opus for a first lift and first device run and for crashes the usual causes do not explain, Sonnet for routine
work) and which of the plugin's subagents (`port-scout`, `device-runner`, `port-builder`, `perf-runner`,
`crash-analyst`, `change-reviewer`) takes which piece. A skill cannot change the session's own model: when the phase
needs a stronger one, say so and let the user switch.

## Build

```powershell
python ext/android-port-native-libs/tools/fetch_panvk.py       # once: the PanVK driver for Mali GPUs
python tools/lift_module.py --list
python tools/lift_module.py <module>                          # game_pc/, analysis/, generated/, config/modules.json
python ext/android-port-build/tools/build_android64.py
python ext/android-port-build/tools/build_apk.py --host64      # build/apk/risen.apk
```

The README lists the one-time native-library builds and every module to lift. Most of a full build is the lifted C,
cached per input; run long builds in the background. The game's files are found through `RISEN_DIR` (lifting) and
`RISEN_GAME_DIR` or `local.json` (APK build).

## Device

Package `com.risenrecomp.port`; userdata in `/sdcard/Android/data/com.risenrecomp.port/files/userdata` (log
`risen.log`, crash journal `risen-crash.txt`, logcat tag `RIsen`); game data in `/sdcard/Risen/game`. Follow the
devkit's `device-loop` skill:

- `adb shell df -h /data` before every install; stop when space is short.
- `adb install -r --no-incremental build/apk/risen.apk`. Never uninstall and never lower the versionCode: both delete
  the player's saves and configuration.
- Start the game through the launcher. Do not delete or change anything on the device beyond the install without
  asking, and remove diagnosis files you leave in userdata.

## Rules

- **Names are the user's call.** Ask before naming a new repository, package, tag or release, and before creating or
  publishing anything on GitHub. Commit locally; push only when asked.
- **New features are planned first.** Before building something new, or changing how something looks or behaves for
  players, show a short plan and, for anything visible, a mockup, and wait for the user's approval of both: no branch
  and no code before it, also when a ticket describes the feature. Bug fixes, routine work and changes the user has
  already spelled out go ahead. The devkit's `plan-feature` skill has the procedure.
- **Shared repositories stay game-neutral.** Code, comments, tests and docs under `ext/` must not name this game or
  any other port, except the existing credits in READMEs and `THIRD_PARTY_NOTICES.md`. Risen-specific code goes into
  `android/game`, `android/app` or `tools/` here.
- **Submodule workflow.** `ext/<name>/` is a checkout of its repository. A change to shared code is committed inside
  it (`git -C ext/<name> switch main` first; a submodule starts on a detached HEAD), then the new pin is committed
  here on its own. Pushing the shared repository is the user's decision and comes before pushing a pin that names it.
  Move a pin to the latest main with `git submodule update --remote ext/<name>` and commit it.
- **Shared changes reach the other ports.** A change under `ext/` is picked up by every other port when it moves its
  pin. This port is the only 64-bit one, and the others are 32-bit: a change to code both paths share (the host's
  common files, the lifter, the build tools, the launcher, the native libraries) must keep the 32-bit ports working.
  Prefer a game-layer hook or setting here; if the shared code must change, follow the "Existing ports run on this
  code" rule in that repository's `CLAUDE.md` (current behaviour stays the default, nothing the other ports use is
  renamed or removed, the change is checked in the other ports).
- **Moving a pin can change this game.** Other ports change the shared repositories too. After moving a pin, read the
  shared repository's log since the old pin, build, and run the game before committing the new pin.
- **`generated/` is output.** Fix the lifter, the inputs or the game layer, then lift again; never edit lifted C.
- **No game content in git**: no executables, DLLs, assets, analysis output or lifted C, and no keys (`keys/`,
  `local.json`).
- Documentation in plain English prose.

## Risen specifics

- **The Steam build is 64-bit.** Every image is PE32+ and prefers base 0x180000000, so `lift_module.py` gives each one
  its own guest base (256 MiB apart) and its own range of import sentinels.
- **Controller mode from the start.** `PORT_GAME_ARGS` passes `-controllermode`, as Steam does for a gamepad; a
  `-keyboardmode` in the extra arguments still wins.
