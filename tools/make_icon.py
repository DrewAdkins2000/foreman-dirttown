"""Foreman's icon: a cartoon orange hard hat (a foreman's), drawn large and scaled down into a multi-size .ico.

    python tools/make_icon.py            -> src/setup/icon.ico (used by the installer and the desktop app)
                                            and tests/icon_preview.png
"""
import os
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 1024                      # drawing size; every size in the .ico is scaled down from this
INK = (38, 24, 12, 255)       # the outline
ORANGE = (250, 142, 28, 255)
SHADE = (214, 98, 14, 255)
LIGHT = (255, 186, 82, 255)
DEEP = (176, 72, 8, 255)


def mask(draw_fn):
    m = Image.new("L", (S, S), 0)
    draw_fn(ImageDraw.Draw(m))
    return m


def fill(img, m, color):
    layer = Image.new("RGBA", (S, S), color)
    img.paste(layer, (0, 0), m)


def dome(d, grow=0):
    # the shell: the top half of a tall ellipse, cut off where the brim starts
    d.pieslice([200 - grow, 180 - grow, 824 + grow, 1000 + grow], 180, 360, fill=255)
    d.rectangle([200 - grow, 588, 824 + grow, 640 + grow], fill=255)


def brim(d, grow=0):
    d.rounded_rectangle([96 - grow, 598 - grow, 928 + grow, 712 + grow], radius=56 + grow, fill=255)


def main():
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    hat = ImageChops.lighter(mask(dome), mask(brim))

    # a soft shadow under the hat
    shadow = mask(lambda d: d.ellipse([150, 700, 874, 790], fill=255)).filter(ImageFilter.GaussianBlur(18))
    fill(img, shadow.point(lambda v: v * 0.35), (0, 0, 0, 255))

    # the thick cartoon outline: the hat's shape grown by the line width
    outline = hat.filter(ImageFilter.MaxFilter(61))
    fill(img, outline, INK)

    # the shell: orange, darker toward the bottom
    fill(img, mask(dome), ORANGE)
    # light from the top left: a curved shadow along the right and the bottom of the shell
    lit = mask(lambda d: d.ellipse([150, 120, 760, 980], fill=255)).filter(ImageFilter.GaussianBlur(10))
    crescent = ImageChops.multiply(mask(dome), ImageChops.invert(lit))
    fill(img, crescent, SHADE)

    # the raised ridge over the top, and two side ribs
    ridge = ImageChops.multiply(mask(dome), mask(lambda d: d.rounded_rectangle([452, 150, 572, 640], radius=40, fill=255)))
    fill(img, ridge, LIGHT)
    ridge_edge = ImageChops.subtract(ridge.filter(ImageFilter.MaxFilter(17)), ridge)
    fill(img, ImageChops.multiply(ridge_edge, mask(dome)), DEEP)
    for x0, x1, y0 in ((318, 344, 330), (680, 706, 330)):
        rib = ImageChops.multiply(mask(dome), mask(lambda d, a=x0, b=x1, c=y0: d.rounded_rectangle([a, c, b, 640], radius=13, fill=255)))
        fill(img, rib, DEEP)

    # the brim: orange top, darker front edge
    fill(img, mask(brim), ORANGE)
    fill(img, mask(lambda d: d.rounded_rectangle([96, 664, 928, 712], radius=40, fill=255)), SHADE)
    # the line where the shell meets the brim
    fill(img, mask(lambda d: d.rounded_rectangle([180, 584, 844, 618], radius=16, fill=255)), INK)

    # glossy highlights on the shell (the cartoon shine)
    shine = mask(lambda d: d.ellipse([236, 300, 316, 470], fill=255)).rotate(-24, center=(276, 385))
    fill(img, ImageChops.multiply(shine, mask(dome)), (255, 244, 220, 235))
    dot = mask(lambda d: d.ellipse([354, 250, 394, 290], fill=255))
    fill(img, ImageChops.multiply(dot, mask(dome)), (255, 248, 232, 235))

    # tight square crop around the drawing, centred
    box = img.getbbox()
    side = max(box[2] - box[0], box[3] - box[1]) + 40
    cx, cy = (box[0] + box[2]) // 2, (box[1] + box[3]) // 2
    sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    sq.paste(img.crop(box), (side // 2 - (cx - box[0]), side // 2 - (cy - box[1])))
    big = sq.resize((256, 256), Image.LANCZOS)

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ico = os.path.join(root, "src", "setup", "icon.ico")
    sizes = [(256, 256), (128, 128), (64, 64), (48, 48), (40, 40), (32, 32), (24, 24), (20, 20), (16, 16)]
    big.save(ico, format="ICO", sizes=sizes)
    sq.save(os.path.join(root, "nexus", "source", "hardhat_large.png"))   # for the Nexus artwork

    # a preview sheet: each size on light and dark backgrounds
    prev = Image.new("RGBA", (700, 300), (236, 220, 160, 255))
    x = 10
    for s in (256, 64, 48, 32, 24, 16):
        im = big.resize((s, s), Image.LANCZOS)
        prev.paste(im, (x, 10), im)
        dark = Image.new("RGBA", (s, s), (32, 32, 32, 255))
        dark.alpha_composite(im)
        prev.paste(dark, (x, 280 - s))
        x += s + 14
    os.makedirs(os.path.join(root, "tests"), exist_ok=True)
    prev.save(os.path.join(root, "tests", "icon_preview.png"))
    print("wrote", ico)


if __name__ == "__main__":
    main()
