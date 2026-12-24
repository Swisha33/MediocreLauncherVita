#!/usr/bin/env python3
"""Draws the LiveArea images: plain shapes and text, nothing taken from the game."""
import os
from PIL import Image, ImageDraw, ImageFont

OUT = os.path.join(os.path.dirname(__file__), "..", "sce_sys")
BG = (28, 34, 44)
ACCENT = (150, 200, 70)
LIGHT = (232, 236, 240)


def font(size):
    for path in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf"):
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def badge(draw, cx, cy, r):
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=ACCENT)
    draw.polygon([(cx - r * 0.3, cy - r * 0.45), (cx + r * 0.5, cy), (cx - r * 0.3, cy + r * 0.45)], fill=BG)


def save(img, path):
    # The Vita wants 8-bit indexed PNGs.
    img.quantize(colors=64).save(path, bits=8)


def backdrop(w, h):
    # A soft vertical gradient; also keeps the palette at a full 8 bits.
    img = Image.new("RGB", (w, h), BG)
    px = img.load()
    for y in range(h):
        k = y / max(1, h - 1)
        row = tuple(int(c * (1.15 - 0.3 * k)) for c in BG)
        for x in range(w):
            px[x, y] = row
    return img


icon = backdrop(128, 128)
badge(ImageDraw.Draw(icon), 64, 64, 44)
save(icon, os.path.join(OUT, "icon0.png"))

bg = backdrop(840, 500)
d = ImageDraw.Draw(bg)
badge(d, 150, 250, 90)
d.text((280, 196), "Mediocre Launcher", font=font(50), fill=LIGHT)
d.text((282, 268), "Android games from your own APKs", font=font(24), fill=ACCENT)
save(bg, os.path.join(OUT, "livearea", "contents", "bg.png"))

start = Image.new("RGB", (280, 158), ACCENT)
d = ImageDraw.Draw(start)
d.text((140, 79), "Start", font=font(44), fill=BG, anchor="mm")
save(start, os.path.join(OUT, "livearea", "contents", "startup.png"))
