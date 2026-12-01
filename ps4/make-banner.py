#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Draws docs/images/banner.png (1600x500), the README banner of the PS4 port: a dark gradient with light
streaks, a cloud with a play symbol, and the title in the app's own Nunito fonts. Original art; no game or
brand imagery. Run from the repository root: python3 ps4/make-banner.py"""
import math
import os
import random

from PIL import Image, ImageDraw, ImageFilter, ImageFont

W, H = 1600, 500
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FONTS = os.path.join(ROOT, "assets", "fonts")
OUT = os.path.join(ROOT, "docs", "images", "banner.png")


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))


def background():
    img = Image.new("RGB", (W, H))
    px = img.load()
    top, bottom = (8, 14, 34), (6, 40, 58)
    for y in range(H):
        for x in range(W):
            t = min(1.0, max(0.0, 0.65 * y / H + 0.35 * x / W))
            px[x, y] = lerp(top, bottom, t)
    return img


def streaks(img):
    # Diagonal light streaks: the stream flying past.
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    rng = random.Random(4)
    for _ in range(70):
        x = rng.uniform(-200, W)
        y = rng.uniform(0, H)
        length = rng.uniform(120, 420)
        width = rng.choice([1, 1, 2, 2, 3])
        colour = rng.choice([(118, 185, 0), (64, 224, 208), (90, 150, 255)])
        alpha = int(rng.uniform(25, 90))
        d.line([(x, y), (x + length, y - length * 0.18)], fill=colour + (alpha,), width=width)
    layer = layer.filter(ImageFilter.GaussianBlur(1.2))
    img.paste(layer, (0, 0), layer)


def glow(img, centre, radius, colour, strength):
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    cx, cy = centre
    d.ellipse([cx - radius, cy - radius, cx + radius, cy + radius], fill=colour + (strength,))
    layer = layer.filter(ImageFilter.GaussianBlur(radius * 0.45))
    img.paste(layer, (0, 0), layer)


def cloud(img, cx, cy, s):
    # A cloud of overlapping circles with a play triangle cut into it.
    layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    white = (240, 248, 255, 255)
    for dx, dy, r in [(-1.05, 0.25, 0.62), (-0.35, -0.25, 0.85), (0.55, -0.05, 0.72), (1.15, 0.35, 0.5),
                      (0.0, 0.4, 0.7)]:
        d.ellipse([cx + (dx - r) * s, cy + (dy - r) * s, cx + (dx + r) * s, cy + (dy + r) * s], fill=white)
    d.rectangle([cx - 1.05 * s, cy + 0.2 * s, cx + 1.15 * s, cy + 0.85 * s], fill=white)
    tri = [(cx - 0.22 * s, cy - 0.32 * s), (cx - 0.22 * s, cy + 0.62 * s), (cx + 0.5 * s, cy + 0.15 * s)]
    d.polygon(tri, fill=(118, 185, 0, 255))
    shadow = layer.filter(ImageFilter.GaussianBlur(14))
    tint = Image.new("RGBA", (W, H), (20, 200, 180, 0))
    tint.putalpha(shadow.getchannel("A").point(lambda a: int(a * 0.55)))
    img.paste(tint, (0, 0), tint)
    img.paste(layer, (0, 0), layer)


def title(img):
    d = ImageDraw.Draw(img)
    big = ImageFont.truetype(os.path.join(FONTS, "Nunito-Black.ttf"), 112)
    small = ImageFont.truetype(os.path.join(FONTS, "Nunito-Bold.ttf"), 40)
    x, y = 640, 118
    # "OpenNOW" in white, "PS4" in the accent colour.
    d.text((x, y), "OpenNOW", font=big, fill=(244, 249, 255))
    w = d.textlength("OpenNOW ", font=big)
    d.text((x + w, y), "PS4", font=big, fill=(118, 185, 0))
    # Thin accent bar under the title (clear of the descenders), then the subtitle.
    d.rounded_rectangle([x + 4, y + 166, x + 4 + 220, y + 172], radius=3, fill=(64, 224, 208))
    d.text((x + 4, y + 186), "GeForce NOW cloud gaming on a jailbroken PS4", font=small, fill=(176, 206, 226))


def main():
    img = background()
    streaks(img)
    glow(img, (330, 250), 210, (40, 210, 190), 110)
    glow(img, (1300, 120), 260, (60, 110, 255), 60)
    cloud(img, 330, 245, 118)
    title(img)
    # A soft vignette.
    vignette = Image.new("L", (W, H), 255)
    vd = ImageDraw.Draw(vignette)
    for i in range(40):
        vd.rectangle([i * 4, i * 2, W - i * 4, H - i * 2], outline=int(255 * (1 - math.exp(-i / 12))))
    dark = Image.new("RGB", (W, H), (2, 6, 14))
    img = Image.composite(img, dark, vignette.filter(ImageFilter.GaussianBlur(30)))
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    img.save(OUT, optimize=True)
    print(OUT)


if __name__ == "__main__":
    main()
