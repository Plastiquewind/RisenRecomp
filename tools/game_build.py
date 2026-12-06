"""This port's hooks of the shared APK build (ext/android-port-build/tools/build_apk.py).

resources(res): the app icon (the largest image of Risen.exe's icon), the launcher's backdrop (drawn) and the loading
screen (the logo of the installed game), taken from the player's installed game at build time, so the repository holds
none of the game's art.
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
    launcher_art.backdrop(res / "drawable-nodpi/launcher_backdrop.jpg")
    launcher_art.splash(res / "drawable-nodpi/game_splash.jpg", game)
