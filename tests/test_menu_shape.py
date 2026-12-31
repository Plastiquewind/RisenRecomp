"""The sizes the graphics menu offers per screen: the host's mode list (d3d9_modes.inc) through the menu's own check
(800 or wider, less than 0.01 from a shape in its table) with the table as port_game_loaded64 leaves it. On the PC,
with the NDK's clang-cl; run with python tests/test_menu_shape.py."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "ext/android-win32-d3d9-host"))
from tests.host_environment import CLANG, environment   # the host's Windows compiler set-up
CODE = r'''
#include <stdio.h>
#include <stdlib.h>
#include "d3d9_modes.inc"
#include "menu_shape.h"
int main(int argc, char **argv) {
    int w = atoi(argv[1]), h = atoi(argv[2]);
    float table[4], shape = menu_shape(w, h);
    uint32_t modes[D3D9_SCREEN_MODE_MAX][2];
    for (int i = 0; i < 4; i++) table[i] = menu_shapes[i];
    if (shape != 0.0f) table[MENU_SHAPE_5_4] = shape;
    printf("%d\n", shape != 0.0f);
    unsigned n = d3d9_screen_modes(w, h, modes);
    for (unsigned m = 0; m < n; m++) for (int i = 0; i < 4 && modes[m][0] >= 800; i++) {
        float d = table[i] - (float)modes[m][0] / (float)modes[m][1];
        if ((d < 0 ? -d : d) < 0.01f) { printf("%ux%u\n", modes[m][0], modes[m][1]); break; }
    }
    return 0;
}
'''


class MenuShape(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder = tempfile.TemporaryDirectory()
        source = Path(cls.folder.name) / "menu.c"
        source.write_text(CODE)
        cls.exe = Path(cls.folder.name) / "menu.exe"
        env, linker = environment("x64")
        for command in ([CLANG, "/nologo", "/W4", "/WX", "/wd4244", "/D_CRT_SECURE_NO_WARNINGS", "-Wno-unused-parameter",
                         "/I", ROOT / "android/game", "/I", ROOT / "ext/android-win32-d3d9-host/host",
                         "/clang:--target=x86_64-pc-windows-msvc", "/c", source, "/Fomenu.obj"],
                        [linker, "/nologo", "menu.obj", "/OUT:menu.exe"]):
            result = subprocess.run([str(part) for part in command], cwd=cls.folder.name, env=env, capture_output=True, text=True)
            if result.returncode:
                raise AssertionError(result.stdout + result.stderr)

    @classmethod
    def tearDownClass(cls):
        cls.folder.cleanup()

    def menu(self, w, h):
        changed, *sizes = subprocess.run([self.exe, str(w), str(h)], check=True, capture_output=True, text=True).stdout.split()
        return changed == "1", sizes

    def test_other_shapes_are_offered(self):
        for w, h, size in [(1620, 1080, "1080x720"), (3200, 2136, "1080x720"), (2400, 1080, "1600x720"),
                           (2340, 1080, "1560x720"), (2712, 1220, "1608x720"), (3120, 1440, "1560x720"),
                           (2520, 1080, "1680x720"), (2176, 1812, "872x720")]:
            changed, sizes = self.menu(w, h)
            self.assertTrue(changed, (w, h))
            self.assertIn(size, sizes, (w, h))
            self.assertIn(f"{w}x{h}", sizes)
            self.assertIn("1280x720", sizes)

    def test_known_shapes_keep_the_table(self):
        for w, h in [(1920, 1080), (1280, 720), (1280, 800), (2560, 1600), (2048, 1536), (0, 0), (1080, 2400)]:
            self.assertFalse(self.menu(w, h)[0], (w, h))


if __name__ == "__main__":
    unittest.main()
