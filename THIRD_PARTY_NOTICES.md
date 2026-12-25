# Third-party notices

The 64-bit host this port runs on (`ext/android-win32-d3d9-host/host/host64_*.c`) and the 64-bit lifting tools
were written for it. It also contains code from phys-winner's ports (GPL-3.0-or-later), by way of the shared
repositories made from the Batman: Arkham City Android port by this port's author
(<https://github.com/Plastiquewind/BatmanArkhamCityRecomp>), which was built on phys-winner's Unreal Tournament 3 port
(<https://github.com/phys-winner/pc_decomp_ut3>):
- The Direct3D 9 of the OpenGL ES renderer (`ext/android-win32-d3d9-host/host/d3d9_*.c`, with MojoShader) comes from
  the compatibility host of their Heroes V port, itself based on their The Void port. That project's authored port
  code is GPL-3.0-or-later; its license and original notices are retained in
  `ext/android-win32-d3d9-host/reference/homm5/`, and the copied files' hashes in
  `ext/android-win32-d3d9-host/dependencies-host.json`.
- The launcher (`ext/android-port-launcher`), including `zipmount.c`, which the host's file layer uses to play the
  game from a stored ZIP, derives from their launcher base for static-recompilation ports.
- DXVK's Android WSI derives from their Frostpunk port (below).
- The build tools in `ext/android-port-build` come from their static-recompilation ports.

Upstream-derived portions retain the terms described below. Exact source and copied-file hashes are recorded in the
shared repositories' dependency records.

| Component | Revision/version | License | Retained notice |
| --- | --- | --- | --- |
| pcrecomp runtime and lifting components | `904ac3129d0c9d05efbeec19a1dce6abbe7f5d26`, with the local lift fixes on <https://github.com/Plastiquewind/pcrecomp>, branch `android-port-fixes` | MIT | `ext/x86-recomp-lifter/reference/pcrecomp/LICENSE` |
| MojoShader, including marked local shader-compatibility extensions | `cf2661bcb55d9a8732e86f79922592d7efdf5383` | Zlib | `ext/android-win32-d3d9-host/reference/mojoshader/LICENSE.txt` |
| dlmalloc | 2.8.6, relicensed 2023 | MIT-0 | Notice at the beginning of `ext/android-win32-d3d9-host/reference/dlmalloc/malloc.c` |
| Adapted x87 sliding-window algorithm by sistemas3cecasem | NFSU2 revision `62a1d3a17fc7619b9d32df182b4b47d1a4f2e959` | MIT | Original patch and attribution in `ext/android-win32-d3d9-host/reference/homm5/x87-attribution/` |
| AMD FidelityFX Super Resolution 1.0 (`ffx_fsr1.h`) | 1.0 | MIT | `ext/android-win32-d3d9-host/reference/fsr1/FSR1-MIT.txt` |

MojoShader's copied sources already contain the H5/The Void port's marked local extensions, and the Arkham City
port this host was shared from added marked changes for TEXKILL with a partial write mask or a constant register,
as vkd3d-shader writes it. They are an altered source snapshot and must not be represented as an unmodified
upstream release. The D3D9 fallback texture decoder is part of the copied compatibility host.

## Shipped native libraries

The APK bundles these libraries, built from the pinned upstream sources named below. The licences are packaged in
`assets/native-licenses/` and listed in the launcher's third-party components page.

| Component | Revision/version | License | Notice shipped in the APK |
| --- | --- | --- | --- |
| DXVK Native, with the port's Android WSI and x86-64 COM bridge | 2.4.1, `0cf05780abd7250c2cd713b7749cf32180157cf5` | zlib/libpng | `DXVK.txt` |
| MinGW-w64 DirectX headers bundled with DXVK | Revision in the DXVK tree | LGPL and MinGW-w64 terms | `MinGW-w64 headers (DXVK).txt` |
| LLVM libc++ shared runtime | Android NDK 27.2.12479018 | Apache-2.0 with LLVM exceptions and included notices | `LLVM libc++ (Android NDK).txt` |
| Mesa Turnip Vulkan driver (freedreno), built from source | Mesa 27.0.0-devel, `c5ef4bdfabf2e1a76d5e41ab8e5d75ddbc121275` | MIT for Mesa's core; other licenses for some files, see Mesa's `docs/license.rst` | `Mesa Turnip.txt` |
| Mesa PanVK Vulkan driver for Arm Mali GPUs, built and patched by faux123 | PanVK faux123 universal 2.0.0 (Mesa 26.3.0-devel, `5a07217f`, with the patches of zenithblue-oss/panvk-kbase-android) | MIT | `Mesa PanVK.txt` |
| libadrenotools | `8fae8ce254dfc1344527e05301e43f37dea2df80` | BSD-2-Clause | `adrenotools.txt` |
| linkernsbypass (bundled with libadrenotools) | `aa3975893d83ef1bc84c321ec60c65fbf1287887` | BSD-2-Clause | `linkernsbypass.txt` |
| vkd3d-shader, linked statically into `librisen.so` | 2.1, <https://gitlab.winehq.org/wine/vkd3d> | LGPL-2.1-or-later | `vkd3d-shader (LGPL-2.1).txt`, `vkd3d-shader authors.txt` |

DXVK's Android WSI derives from phys-winner's Frostpunk port; the bridge and build overlays are in
`ext/android-port-native-libs/dxvk/` and `ext/android-win32-d3d9-host/host/d3d9_dxvk.c`. Turnip is built by
`ext/android-port-native-libs/tools/build_turnip.py` from the commit above; a Turnip driver the player chooses in
the launcher is the player's own file and is not distributed with the port. `ext/android-port-native-libs/reference/vkd3d`
holds the complete source vkd3d-shader is built from; `hlsl_codegen.c` and `hlsl.c` carry dated modifications
marked "UT3 port" (bounded folding loops, one walk for the expression folds, no unconditional trace), and every file
is hash-pinned in `ext/android-port-native-libs/dependencies-vkd3d.json`.

The PanVK driver is not built here: `ext/android-port-native-libs/tools/fetch_panvk.py` downloads the finished driver from
[its author's release](https://github.com/faux123/panvk-faux123-driver-ace/releases/tag/v2.0.0), checks it against the hash
in `dependencies-panvk.json` and packages it unchanged as `libport_panvk.so`. The author's own patches are not public as
source.

Sound in this 64-bit build goes through the Windows audio endpoint API (WASAPI) implemented over Android's AAudio by
the host; no OpenAL Soft or Oboe library is bundled in the APK. The shared repository also builds them for 32-bit
ports and keeps their notices.

## The game and its middleware

Risen and its content, including the executables, DLLs, data, music, voices, videos and artwork, belong to their
rights holders, among them Piranha Bytes and Deep Silver (Plaion). The game's images also contain third-party
middleware, among it FMOD by Firelight Technologies, Bink Video by RAD Game Tools (Epic Games), the Steamworks SDK
by Valve, the Discord Game SDK, Sentry, and Microsoft's C/C++ runtime. These notices do not grant rights to any of
them.

Nothing of that is in this repository. The builder reads the player's own Steam installation: `librisen.so` holds
native code statically translated from `Risen.exe` and the DLLs it loads, including the game's copies of `fmod.dll`
and `binkw64.dll`, so those translated bodies are shipped in the APK built from that player's files and in no
repository. The game data comes from the player. The launcher's app icon and backdrop are composed from the
installation at build time (`ext/android-port-build/tools/build_apk.py`, `tools/launcher_art.py`). The one image
that is in this repository is the loading screen described below.

Android system libraries, the NDK, Java, Python and installed Python packages are separate development/runtime
dependencies with their own notices.

## Loading-screen image

`android/app/res/drawable-nodpi/game_splash.jpg` is the header image of gameblur's editorial
["Risen is at its best when you're breaking it"](https://gameblur.net/editorial/risen-is-at-its-best-when-youre-breaking-it/)
by Andrew Logue, 6 February 2023 (`https://gameblur.net/wp-content/uploads/2023/02/gameblur-risen-header.jpg`).
It shows the game and is not covered by this port's GPL license; Risen's imagery belongs to its rights holders and
the image remains gameblur's. It is used here as the port's loading screen, unmodified. Remove that file and the
build composes the loading screen from the player's own `bin/splash.bmp` instead, so no image of the game is in the
repository or the APK.
