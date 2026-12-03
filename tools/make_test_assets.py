#!/usr/bin/env python3
"""Generates the engine's own test images into testgame/ (no game assets).
Usage: tools/make_test_assets.py"""
import math
import os
from PIL import Image, ImageDraw

root = os.path.join(os.path.dirname(__file__), "..", "testgame", "Graphics", "Pictures")
os.makedirs(root, exist_ok=True)

# 640x300 backdrop: wider than the PSP's 512px texture limit, to test slicing.
w, h = 640, 300
bg = Image.new("RGBA", (w, h))
px = bg.load()
for y in range(h):
    for x in range(w):
        px[x, y] = (40 + x * 120 // w, 30 + y * 80 // h, 90 + (x + y) % 64, 255)
d = ImageDraw.Draw(bg)
for x in range(0, w, 64):
    d.line([(x, 0), (x, h)], fill=(255, 255, 255, 90))
    d.text((x + 4, 4), str(x), fill=(255, 255, 255, 255))
d.rectangle([w - 40, h - 40, w - 1, h - 1], fill=(255, 60, 60, 255))  # marks the far corner
bg.save(os.path.join(root, "test_backdrop.png"))

# 32x48 "character" with transparency and a soft edge, facing right.
ch = Image.new("RGBA", (32, 48), (0, 0, 0, 0))
d = ImageDraw.Draw(ch)
d.ellipse([2, 40, 30, 47], fill=(0, 0, 0, 90))            # shadow (half transparent)
d.rectangle([9, 18, 23, 41], fill=(60, 110, 200, 255))    # body
d.ellipse([8, 2, 24, 18], fill=(240, 200, 160, 255))      # head
d.rectangle([18, 8, 21, 11], fill=(20, 20, 20, 255))      # eye (shows mirroring)
ch.save(os.path.join(root, "test_hero.png"))

# 64x64 soft glow for additive blending.
g = Image.new("RGBA", (64, 64))
px = g.load()
for y in range(64):
    for x in range(64):
        r = math.hypot(x - 31.5, y - 31.5) / 32
        a = int(255 * (1 - r) ** 2) if r < 1 else 0
        px[x, y] = (255, 200, 80, a)
g.save(os.path.join(root, "test_glow.png"))
print("wrote", os.path.normpath(root))
