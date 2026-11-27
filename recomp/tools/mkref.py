"""Crée une image de référence réduite (128x96, BMP 32 bits de bas en haut, format lu par WAITIMG/IMG de --auto) depuis une capture.
Usage : python recomp/tools/mkref.py capture.bmp recomp/tools/refs/nom.bmp"""
import struct
import sys

from PIL import Image

src, dst = sys.argv[1], sys.argv[2]
im = Image.open(src).convert("RGB").resize((128, 96), Image.BILINEAR)
w, h = im.size
rows = []
px = im.load()
for y in range(h - 1, -1, -1):          # de bas en haut
    for x in range(w):
        r, g, b = px[x, y]
        rows.append(bytes((b, g, r, 255)))
data = b"".join(rows)
hdr = bytearray(54)
hdr[0:2] = b"BM"
struct.pack_into("<I", hdr, 2, 54 + len(data))
struct.pack_into("<I", hdr, 10, 54)
struct.pack_into("<I", hdr, 14, 40)
struct.pack_into("<i", hdr, 18, w)
struct.pack_into("<i", hdr, 22, h)
struct.pack_into("<H", hdr, 26, 1)
struct.pack_into("<H", hdr, 28, 32)
open(dst, "wb").write(bytes(hdr) + data)
print(dst, w, h)
