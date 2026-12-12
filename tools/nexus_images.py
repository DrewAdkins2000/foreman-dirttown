"""Builds the Nexus Mods images for Foreman from the screenshots in showcase/raw:
nexus/thumbnail.png (16:9 hero), nexus/gallery/NN_*.png (captioned, screenshots at full size)."""
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RAW = os.path.join(ROOT, "showcase", "raw")
OUT = os.path.join(ROOT, "nexus")
GAL = os.path.join(OUT, "gallery")
os.makedirs(GAL, exist_ok=True)

INK = (42, 35, 22)
MUTED = (112, 98, 62)
RED = (178, 59, 40)
ORANGE = (238, 132, 32)
PAPER_TOP = (244, 236, 206)
PAPER_BOT = (226, 210, 160)
F = "C:/Windows/Fonts/"


def font(name, size):
    return ImageFont.truetype(F + name, size)


BLACK, BOLD, REG, SEMI = "seguibl.ttf", "segoeuib.ttf", "segoeui.ttf", "seguisb.ttf"
if not os.path.exists(F + SEMI):
    SEMI = BOLD


def paper(w, h):
    """The manager's paper: a soft vertical gradient with a faint grain."""
    top, bot = PAPER_TOP, PAPER_BOT
    im = Image.new("RGB", (w, h))
    d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / max(1, h - 1)
        d.line([(0, y), (w, y)], fill=tuple(round(a + (b - a) * t) for a, b in zip(top, bot)))
    noise = Image.effect_noise((w, h), 18).convert("L").point(lambda v: 128 + (v - 128) // 6)
    return Image.composite(im, Image.new("RGB", (w, h), (0, 0, 0)), noise.point(lambda v: 255 - max(0, 128 - v) // 3))


def shadow(img, radius=18, offset=(10, 14), alpha=110):
    w, h = img.size
    pad = radius * 3
    sh = Image.new("RGBA", (w + pad * 2, h + pad * 2), (0, 0, 0, 0))
    ImageDraw.Draw(sh).rectangle([pad, pad, pad + w, pad + h], fill=(0, 0, 0, alpha))
    sh = sh.filter(ImageFilter.GaussianBlur(radius))
    out = Image.new("RGBA", sh.size, (0, 0, 0, 0))
    out.alpha_composite(sh, (offset[0], offset[1]))
    out.alpha_composite(img.convert("RGBA"), (pad, pad))
    return out, pad


def framed(img, border=3):
    w, h = img.size
    f = Image.new("RGB", (w + border * 2, h + border * 2), INK)
    f.paste(img.convert("RGB"), (border, border))
    return f


hat = Image.open(os.path.join(OUT, "source", "hardhat_large.png")).convert("RGBA")


def hat_at(size):
    return hat.resize((size, size), Image.LANCZOS)


# ---------------------------------------------------------------- thumbnail (1920x1080)
def thumbnail():
    W, H = 1920, 1080
    im = paper(W, H).convert("RGBA")
    d = ImageDraw.Draw(im)
    # a red rule along the left like the manager's selected row
    d.rectangle([0, 0, 18, H], fill=RED)

    # the in-game shot, tilted, on the right half
    game = Image.open(os.path.join(RAW, "ingame_menu.png")).convert("RGB")
    gw = 960
    game = framed(game.resize((gw, round(gw * game.height / game.width)), Image.LANCZOS), 5)
    game = game.convert("RGBA").rotate(-3, resample=Image.BICUBIC, expand=True)
    sh, pad = shadow(game, 22, (14, 18), 120)
    im.alpha_composite(sh, (990 - pad, 90 - pad))

    # a cut-out of the Installed tab, over the lower right of the game shot
    inst = Image.open(os.path.join(RAW, "03_installed.png")).convert("RGB").crop((0, 0, 1120, 640))
    inst = framed(inst.resize((660, 377), Image.LANCZOS), 4).convert("RGBA").rotate(2.5, resample=Image.BICUBIC, expand=True)
    sh, pad = shadow(inst, 18, (10, 14), 130)
    im.alpha_composite(sh, (1250 - pad, 660 - pad))

    # title block on the left
    im.alpha_composite(hat_at(190), (62, 70))
    d = ImageDraw.Draw(im)
    d.text((268, 64), "FOREMAN", font=font(BLACK, 100), fill=INK)
    d.text((272, 200), "DIRT TOWN MOD MANAGER", font=font(BOLD, 34), fill=RED)

    y = 380
    bullets = [
        "Browse Nexus mods in the game",
        "Auto-installs mods + what they need",
        "No dragging files or digging in folders",
        "Update alerts, mods on/off",
        "Built-in mod loader",
        "Works with the mods you have",
    ]
    fb = font(BOLD, 42)
    for b in bullets:
        d.rectangle([72, y + 19, 88, y + 35], fill=RED)
        d.text((110, y), b, font=fb, fill=INK)
        y += 70
    im.convert("RGB").save(os.path.join(OUT, "thumbnail.png"), optimize=True)
    # a square crop for places that show 1:1 tiles
    sq = Image.new("RGB", (1080, 1080))
    sq.paste(im.convert("RGB").crop((0, 0, 1080, 1080)))
    sq.save(os.path.join(OUT, "thumbnail_square.png"), optimize=True)


# ---------------------------------------------------------------- captioned gallery
BAND = 150


def captioned(src, out, title, sub, width=1920):
    shot = Image.open(src).convert("RGB")
    if shot.width != width:
        shot = shot.resize((width, round(width * shot.height / shot.width)), Image.LANCZOS)
    W, H = width, BAND + shot.height
    im = paper(W, H)
    d = ImageDraw.Draw(im)
    d.rectangle([0, 0, W, BAND], fill=INK)
    d.rectangle([0, BAND - 6, W, BAND], fill=RED)
    im.paste(hat_at(104).convert("RGB"), (34, 22), hat_at(104))
    d.text((160, 18), title, font=font(BLACK, 58), fill=PAPER_TOP)
    d.text((162, 92), sub, font=font(SEMI, 30), fill=(232, 200, 140))
    im.paste(shot, (0, BAND))
    im.save(os.path.join(GAL, out), optimize=True)


def installer(src, out, title, sub):
    """A small window shot centred on paper, at 1920x1080 under the caption."""
    shot = Image.open(src).convert("RGB")
    s = min(1.5, 900 / shot.height)
    shot = shot.resize((round(shot.width * s), round(shot.height * s)), Image.LANCZOS)
    bg = paper(1920, 1080).convert("RGBA")
    sh, pad = shadow(framed(shot, 2), 20, (10, 14), 110)
    bg.alpha_composite(sh, ((1920 - shot.width) // 2 - pad, (1080 - shot.height) // 2 - pad))
    tmp = os.path.join(OUT, "_tmp.png")
    bg.convert("RGB").save(tmp)
    captioned(tmp, out, title, sub)
    os.remove(tmp)


GALLERY = [
    ("ingame_menu.png", "01_in_game_main_menu.png", "Right on the main menu",
     "Foreman opens docked on the left of Dirt Town's main menu. In a site, press Ctrl+M."),
    ("01_browse.png", "02_browse_nexus.png", "Browse Nexus Mods without leaving the game",
     "Search, sort and filter every Dirt Town mod, with pictures, downloads and endorsements."),
    ("02_browse_detail.png", "03_mod_details.png", "Details, requirements, install",
     "See what a mod needs before you install it. The mods it requires are installed with it."),
    ("03_installed.png", "04_installed_mods.png", "Every installed mod in one list",
     "Switch mods on and off, see if each is up to date, and link mods to their Nexus page."),
    ("04_installed_problem.png", "05_problems_explained.png", "Problems explained in plain words",
     "Foreman reads the loader's log: a mod made for another game version is flagged, not just skipped."),
    ("05_installed_settings.png", "06_mod_settings.png", "Change mod settings without editing files",
     "Key bindings and options from each mod's settings file, saved at once."),
    ("06_downloads.png", "07_downloads.png", "Mods install themselves",
     "No unzipping, no dragging files into folders: Foreman picks up your download and puts every file in place."),
    ("07_loader.png", "08_foreman_mod_loader.png", "The Foreman Mod Loader, built in",
     "Runs code mods (also mods made for the Dirt Town Mod Loader) and serves mods' game files. Game files are never changed."),
    ("08_settings.png", "09_settings.png", "Settings",
     "Update checks, automatic requirements, text size, game folder and an easy privacy switch."),
]


def main():
    thumbnail()
    for src, out, t, s in GALLERY:
        captioned(os.path.join(RAW, src), out, t, s)
    installer(os.path.join(ROOT, "tests", "setup_test", "screenshot_welcome.png"), "10_installer.png",
              "One installer sets it all up", "Foreman, its mod loader and the desktop app. Your installed mods keep working.")
    print("done:", sorted(os.listdir(GAL)))


if __name__ == "__main__":
    main()
