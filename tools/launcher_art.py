"""The launcher's backdrop and the loading screen, composed at build time.

    python tools/launcher_art.py backdrop|splash OUT.jpg     (tools/game_build.py uses these and splash_from)

backdrop: the port's loading screen, blurred and darkened on the same canvas (so both crop alike), when one is given; else a dark bronze sky, embers and a
          ridge drawn here.
splash:   the logo of the installed game's bin/splash.bmp, cut from its flat grey and set on a dark bronze gradient.
          The bitmap is read from the player's own installation and the result goes into the APK's resources only.
          When the app's resources already hold a game_splash.jpg, that image is the loading screen instead; it is
          centred on a wider canvas of its own blurred colours so a phone's centre-crop never cuts the picture.
          Requires Pillow.
"""
import json
import math
import os
import random
import re
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageOps

ROOT = Path(__file__).resolve().parents[1]
WIDTH, HEIGHT = 1920, 1080
SPLASH_WIDTH = 2560   # a 21:9 canvas: the loading screen's centre-crop leaves a 16:9 picture whole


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


def _cover(image, size=(WIDTH, HEIGHT)):
    """Scale the picture to fill the size and crop the overflow, centred."""
    target_w, target_h = size
    scale = max(target_w / image.width, target_h / image.height)
    w, h = max(target_w, round(image.width * scale)), max(target_h, round(image.height * scale))
    image = image.resize((w, h), Image.LANCZOS)
    left, top = (w - target_w) // 2, (h - target_h) // 2
    return image.crop((left, top, left + target_w, top + target_h))


def _feather(size, edge):
    """An opaque mask that fades out over the left and right edges, for pasting a picture into a surround."""
    mask = Image.new("L", size, 255)
    draw = ImageDraw.Draw(mask)
    for x in range(edge):
        alpha = int(255 * x / edge)
        draw.line((x, 0, x, size[1]), fill=alpha)
        draw.line((size[0] - 1 - x, 0, size[0] - 1 - x, size[1]), fill=alpha)
    return mask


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


def backdrop(target, source=None):
    """Draw the launcher's backdrop, or derive it from a source picture (the port's loading screen): blurred and
    darkened so cards stay readable."""
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    source = Path(source) if source is not None else None
    if source is not None and source.is_file():
        # Same canvas as the source (the loading screen's 21:9), so the launcher's centre-crop frames the picture
        # exactly as the game's splash does: pressing Play looks like the blur lifting off the same image.
        image = Image.open(source).convert("RGB")
        size = image.size
        image = image.resize((size[0] // 4, size[1] // 4), Image.LANCZOS).filter(ImageFilter.GaussianBlur(9))
        image = image.resize(size, Image.BICUBIC)
        image = Image.blend(image, Image.new("RGB", image.size, (9, 10, 18)), 0.30)
        _grain(image, 0.06).save(target, quality=82)
        return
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


def splash_from(source, target):
    """The supplied picture as the loading screen: a 16:9 centre on a wider canvas of its own blurred, darkened
    colours, so the game's centre-crop on a phone crops the surround, not the picture."""
    target = Path(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    with Image.open(source) as opened:
        picture = ImageOps.exif_transpose(opened).convert("RGB")
    art = _cover(picture, (WIDTH, HEIGHT))
    surround = _cover(picture, (SPLASH_WIDTH, HEIGHT))
    surround = surround.resize((SPLASH_WIDTH // 6, HEIGHT // 6), Image.LANCZOS).filter(ImageFilter.GaussianBlur(8))
    surround = surround.resize((SPLASH_WIDTH, HEIGHT), Image.BICUBIC)
    surround = Image.blend(surround, Image.new("RGB", surround.size, (6, 7, 12)), 0.55)
    surround.paste(art, ((SPLASH_WIDTH - art.width) // 2, (HEIGHT - art.height) // 2), _feather(art.size, 128))
    surround.save(target, quality=88)


if __name__ == "__main__":
    if len(sys.argv) != 3 or sys.argv[1] not in ("backdrop", "splash"):
        raise SystemExit(__doc__)
    if sys.argv[1] == "backdrop":
        backdrop(sys.argv[2])
    elif not splash(sys.argv[2]):
        raise SystemExit("The game's bin/splash.bmp was not found: set RISEN_GAME_DIR or game_dir in local.json")
