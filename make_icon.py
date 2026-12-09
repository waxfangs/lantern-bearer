#!/usr/bin/env python3
"""Draws icon.png for the stock TrimUI Apps menu: a lantern glowing in the dark."""
from PIL import Image, ImageDraw, ImageFilter

S = 256
img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
d = ImageDraw.Draw(img)
d.rounded_rectangle((8, 8, S - 8, S - 8), radius=40, fill=(14, 13, 12, 255), outline=(60, 52, 44, 255), width=4)

glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
ImageDraw.Draw(glow).ellipse((48, 56, 208, 216), fill=(232, 166, 74, 120))
img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(28)))

d = ImageDraw.Draw(img)
bone, dark, amber = (233, 225, 207, 255), (26, 22, 18, 255), (255, 217, 138, 255)
d.arc((100, 40, 156, 96), 180, 360, fill=bone, width=7)            # handle
d.rectangle((92, 70, 164, 84), fill=bone)                          # cap
d.polygon([(96, 84), (160, 84), (170, 176), (86, 176)], fill=dark, outline=bone, width=6)
d.ellipse((108, 104, 148, 160), fill=amber)                        # flame
d.ellipse((118, 122, 138, 154), fill=(255, 240, 200, 255))
d.rectangle((80, 176, 176, 192), fill=bone)                        # base
img.save("icon.png")
