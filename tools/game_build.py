"""This port's hooks of the shared APK build (ext/android-port-build/tools/build_apk.py).

resources(res): the app icon (the largest image of Risen.exe's icon), the launcher's backdrop and the loading screen.
The loading screen is the game_splash.jpg committed in android/app/res, placed on a wider canvas of its own colours;
the backdrop is derived from it (blurred and darkened). Without that image the loading screen is composed from the
installed game's bin/splash.bmp instead.
"""
from pathlib import Path

import launcher_art


def resources(res):
    from build_apk import icon_from_exe   # the shared build tool running this hook
    res = Path(res)
    game = launcher_art.game_folder()
    if game is None:
        raise SystemExit("The game's installation was not found (the app icon and the loading screen come from it): "
                         "set RISEN_GAME_DIR or game_dir in local.json")
    icon_from_exe(game / "bin/Risen.exe", res / "drawable-nodpi/ic_game.png")
    splash = res / "drawable-nodpi/game_splash.jpg"
    if splash.is_file():
        launcher_art.splash_from(splash, splash)
        launcher_art.backdrop(res / "drawable-nodpi/launcher_backdrop.jpg", splash)
    else:
        launcher_art.backdrop(res / "drawable-nodpi/launcher_backdrop.jpg")
        launcher_art.splash(splash, game)
