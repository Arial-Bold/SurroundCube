"""make_banner.py - draws SurroundCube's banner (dist/opening.bnr, 96x32, BNR1).

    python3 tools/make_banner.py path/to/Nunito[wght].ttf

Dark grid background like the other apps' banners, a little top-down 5.1
speaker layout, and a two-line Nunito Black wordmark ("Surround" white over "Cube" gold), sized to fit."""
import struct, sys
from PIL import Image, ImageDraw, ImageFont

S = 8                       # drawn at 8x, then scaled down
W, H = 96 * S, 32 * S
font_path = sys.argv[1] if len(sys.argv) > 1 else "Nunito[wght].ttf"

img = Image.new("RGB", (W, H), (14, 16, 34))
d = ImageDraw.Draw(img)
for y in range(H):          # soft vertical shading
    t = y / H
    d.line([(0, y), (W, y)], fill=(int(20 - 8 * t), int(22 - 8 * t), int(48 - 16 * t)))
for x in range(0, W, 4 * S):    # the fine grid
    d.line([(x, 0), (x, H)], fill=(34, 38, 74), width=S // 2)
for y in range(0, H, 4 * S):
    d.line([(0, y), (W, y)], fill=(34, 38, 74), width=S // 2)

# 5.1 from above: front L C R, surrounds, the seat in the middle
gold, white, soft = (255, 216, 106), (238, 241, 246), (159, 171, 214)
cx, cy = 15 * S, 16 * S
def spk(x, y, c, r=2.6):
    d.rounded_rectangle([(cx + x * S - r * S, cy + y * S - r * S), (cx + x * S + r * S, cy + y * S + r * S)], radius=S, fill=c)
spk(-8, -8, white); spk(0, -10, gold); spk(8, -8, white); spk(-10, 7, soft); spk(10, 7, soft)
d.ellipse([(cx - 3 * S, cy + 1 * S), (cx + 3 * S, cy + 7 * S)], outline=gold, width=S)
for r in (5, 8):     # sound arcs from the centre speaker
    d.arc([(cx - r * S, cy - 10 * S - r * S), (cx + r * S, cy - 10 * S + r * S)], 40, 140, fill=(255, 216, 106), width=S)

x0, room = 30 * S, (96 - 30 - 3) * S

def black(size):
    f = ImageFont.truetype(font_path, size)
    try:
        f.set_variation_by_axes([1000])     # Black
    except Exception:
        pass
    return f

# two lines, "Surround" over "Cube", as large as the width allows
size = 14 * S
while d.textlength("Surround", font=black(size)) > room and size > 6 * S:
    size -= S // 2
font = black(size)
d.text((x0, 15 * S), "Surround", font=font, fill=white, anchor="ls")
d.text((x0, 27 * S), "Cube", font=font, fill=gold, anchor="ls")

small = img.resize((96, 32), Image.LANCZOS)
small.save("dist/banner_preview.png")

def rgb5a3(r, g, b):
    return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3)

pix = bytearray()
px = small.load()
for ty in range(0, 32, 4):
    for tx in range(0, 96, 4):
        for y in range(4):
            for x in range(4):
                pix += struct.pack(">H", rgb5a3(*px[tx + x, ty + y]))

def field(s, n):
    b = s.encode("ascii")[: n - 1]
    return b + b"\0" * (n - len(b))

bnr = b"BNR1" + b"\0" * 28 + bytes(pix)
bnr += field("SurroundCube", 32) + field("Arial-Bold", 32)
bnr += field("SurroundCube", 64) + field("Arial-Bold", 64)
bnr += field("5.1 surround from your GameCube: DTS music, CD rips and a speaker test.", 128)
assert len(bnr) == 0x1960
open("dist/opening.bnr", "wb").write(bnr)
print("dist/opening.bnr written")
