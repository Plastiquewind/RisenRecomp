"""The launcher's backdrop and the loading screen, composed at build time.

    python tools/launcher_art.py backdrop|splash OUT.jpg     (tools/game_build.py calls both)

backdrop: drawn here (a dark bronze sky, embers, a ridge): no art of the game.
splash:   the logo of the installed game's bin/splash.bmp, cut from its flat grey and set on a dark bronze gradient.
          The bitmap is read from the player's own installation and the result goes into the APK's resources only;
          the repository holds none of the game's art. Requires Pillow.
"""
import json
import math
import os
import random
import re
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT = 1920, 1080


def game_folder():
    """The Steam install of the game: RISEN_GAME_DIR, "game_dir" in local.json, else Steam's library folders.
    None when it is not found (the build then goes without the splash)."""
    candidates = [os.environ.get("RISEN_GAME_DIR")]
    local = ROOT / "local.json"
    if local.is_file():
        candidates.append(json.loads(local.read_text(encoding="utf-8")).get("game_dir"))
    steam = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Steam"
    libraries = [steam]
    vdf = steam / "steamapps/libraryfolders.vdf"
    if vdf.is_file():
        libraries += [Path(p.replace("\\\\", "\\")) for p in re.findall(r'"path"\s+"([^"]+)"', vdf.read_text(errors="replace"))]
    candidates += [library / "steamapps/common/Risen" for library in libraries]
    for candidate in candidates:
        if candidate and (Path(candidate) / "bin/splash.bmp").is_file():
            return Path(candidate)
    return None


def _radial(size, centre, inner, outer, radius):
    """A smooth radial gradient, computed small and scaled up."""
    w, h = size
    image = Image.new("RGB", size)
    pixels = image.load()
    for y in range(h):
        for x in range(w):
            t = min(1.0, math.hypot(x - centre[0], y - centre[1]) / radius)
            t = t * t * (3 - 2 * t)
            pixels[x, y] = tuple(int(inner[i] + (outer[i] - inner[i]) * t) for i in range(3))
    return image


def _grain(image, amount):
    noise = Image.effect_noise(image.size, 40).point(lambda v: int(128 + (v - 128) * amount))
    return ImageChops.add(image, Image.merge("RGB", (noise, noise, noise)), scale=1.0, offset=-128)


def _logo(bitmap):
    """The splash bitmap is the logo on a flat grey: cut the grey away, from the border inward and in enclosed gaps."""
    image = Image.open(bitmap).convert("RGB")
    w, h = image.size
    key = image.getpixel((0, 0))
    marked = image.copy()
    mark = (255, 0, 255)
    for seed in ((0, 0), (w - 1, 0), (0, h - 1), (w - 1, h - 1)):
        ImageDraw.floodfill(marked, seed, mark, thresh=14)
    alpha = Image.new("L", (w, h), 255)
    out, flood, source = alpha.load(), marked.load(), image.load()
    for y in range(h):
        for x in range(w):
            r, g, b = source[x, y]
            flat = abs(r - key[0]) <= 4 and abs(g - key[1]) <= 4 and abs(b - key[2]) <= 4
            if flood[x, y] == mark or flat:
                out[x, y] = 0
    alpha = alpha.filter(ImageFilter.MinFilter(3)).filter(ImageFilter.GaussianBlur(0.6))   # eat the grey fringe
    rgba = image.convert("RGBA")
    rgba.putalpha(alpha)
    return rgba


def backdrop(target):
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    small = _radial((WIDTH // 4, HEIGHT // 4), (WIDTH // 8, int(HEIGHT // 4 * .95)), (58, 38, 20), (8, 6, 4), WIDTH // 4 * .85)
    image = small.resize((WIDTH, HEIGHT), Image.BICUBIC)
    rng = random.Random(7)
    embers = Image.new("RGB", (WIDTH, HEIGHT))
    draw = ImageDraw.Draw(embers)
    for _ in range(140):
        x, y = rng.randint(0, WIDTH), int(HEIGHT * (0.45 + 0.55 * rng.random() ** 0.6))
        r, a = rng.choice([2, 2, 3, 4]), rng.randint(90, 230)
        draw.ellipse((x - r, y - r, x + r, y + r), fill=(a, int(a * .62), int(a * .25)))
    image = ImageChops.add(image, embers.filter(ImageFilter.GaussianBlur(1.6)))
    ridge = Image.new("L", (WIDTH, HEIGHT), 0)
    points = [(0, HEIGHT)] + [(x, int(HEIGHT * .78 + 40 * math.sin(x / 210) + 26 * math.sin(x / 83 + 1) + 18 * math.sin(x / 37)))
                              for x in range(0, WIDTH + 40, 40)] + [(WIDTH, HEIGHT)]
    ImageDraw.Draw(ridge).polygon(points, fill=255)
    image = Image.composite(Image.new("RGB", (WIDTH, HEIGHT), (5, 4, 3)), image, ridge.filter(ImageFilter.GaussianBlur(2)))
    _grain(image, 0.12).save(target, quality=82)


def splash(target, game=None):
    """False (nothing written) when the game's splash bitmap is not on this machine."""
    game = Path(game) if game else game_folder()
    if game is None or not (game / "bin/splash.bmp").is_file():
        return False
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    small = _radial((WIDTH // 4, HEIGHT // 4), (WIDTH // 8, int(HEIGHT // 4 * .46)), (46, 34, 22), (9, 7, 5), WIDTH // 4 * .75)
    image = small.resize((WIDTH, HEIGHT), Image.BICUBIC)
    glow = Image.new("RGB", (WIDTH, HEIGHT))
    ImageDraw.Draw(glow).ellipse((WIDTH * .27, HEIGHT * .20, WIDTH * .73, HEIGHT * .86), fill=(70, 44, 18))
    image = ImageChops.add(image, glow.filter(ImageFilter.GaussianBlur(160)), scale=1.6)
    logo = _logo(game / "bin/splash.bmp")
    width = int(WIDTH * .36)
    logo = logo.resize((width, int(width * logo.height / logo.width)), Image.LANCZOS)
    at = ((WIDTH - logo.width) // 2, (HEIGHT - logo.height) // 2)
    shadow = Image.new("RGBA", (WIDTH, HEIGHT), (0, 0, 0, 0))
    black = Image.new("RGBA", logo.size, (0, 0, 0, 255))
    black.putalpha(logo.getchannel("A"))
    shadow.paste(black, (at[0] + 6, at[1] + 14), black)
    out = Image.alpha_composite(image.convert("RGBA"), shadow.filter(ImageFilter.GaussianBlur(22)))
    out.alpha_composite(logo, at)
    _grain(out.convert("RGB"), 0.10).save(target, quality=84)
    return True


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("backdrop", "splash"):
        raise SystemExit(__doc__)
    if sys.argv[1] == "backdrop":
        backdrop(sys.argv[2])
    elif not splash(sys.argv[2]):
        raise SystemExit("The game's bin/splash.bmp was not found: set RISEN_GAME_DIR or game_dir in local.json")
