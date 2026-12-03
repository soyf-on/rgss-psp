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

# 128x128 windowskin in the RGSS3 layout (see src/rgss/window.c).
sys_dir = os.path.join(os.path.dirname(__file__), "..", "testgame", "Graphics", "System")
os.makedirs(sys_dir, exist_ok=True)
ws = Image.new("RGBA", (128, 128), (0, 0, 0, 0))
d = ImageDraw.Draw(ws)
px = ws.load()
for y in range(64):                                   # background: vertical gradient
    for x in range(64):
        px[x, y] = (20, 30 + y // 2, 70 + y, 255)
for y in range(64, 128):                              # pattern: faint diagonal lines
    for x in range(64):
        px[x, y] = (255, 255, 255, 18 if (x + y) % 8 == 0 else 0)
d.rectangle([64, 0, 127, 63], outline=(230, 230, 240, 255), width=2)   # frame
d.rectangle([67, 3, 124, 60], outline=(90, 110, 160, 255), width=1)
d.rectangle([64, 64, 95, 95], fill=(255, 255, 255, 60), outline=(255, 255, 255, 200))  # cursor
d.polygon([(96, 16), (104, 16), (100, 22)], fill=(255, 255, 255, 255))     # up arrow area (88,16,16,8)
ws.paste(Image.new("RGBA", (16, 8), (0, 0, 0, 0)), (88, 16))
d.polygon([(90, 22), (102, 22), (96, 17)], fill=(255, 255, 255, 255))      # up
d.polygon([(90, 41), (102, 41), (96, 46)], fill=(255, 255, 255, 255))      # down
d.polygon([(86, 26), (86, 38), (81, 32)], fill=(255, 255, 255, 255))       # left
d.polygon([(105, 26), (105, 38), (110, 32)], fill=(255, 255, 255, 255))    # right
for f in range(4):                                    # pause sign: bouncing triangle
    ox, oy = 96 + (f % 2) * 16, 64 + (f // 2) * 16
    b = [0, 1, 2, 1][f]
    d.polygon([(ox + 3, oy + 5 + b), (ox + 13, oy + 5 + b), (ox + 8, oy + 11 + b)], fill=(255, 220, 120, 255))
colors = [(255, 255, 255), (32, 160, 214), (255, 120, 76), (102, 204, 64), (153, 204, 255),
          (204, 192, 255), (255, 255, 160), (128, 128, 128)]
for i, c in enumerate(colors * 4):                    # text colour swatches, 8x4 grid of 8x8
    ox, oy = 64 + (i % 8) * 8, 96 + (i // 8) * 8
    d.rectangle([ox, oy, ox + 7, oy + 7], fill=c + (255,))
ws.save(os.path.join(sys_dir, "Window.png"))
print("wrote", os.path.normpath(sys_dir))
