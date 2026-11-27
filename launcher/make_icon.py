"""Builds the window / shortcut icon from a personal image: launcher/assets/icon.png -> pbr.ico, icon96.png, icon64.png.

The image is yours (for example a capture of your own game); launcher/assets/ is ignored by Git so it is never published.
Pillow is used when available (all icon sizes); otherwise a single-image .ico embedding the PNG is written (PNG must be <= 256 px).
    python launcher/make_icon.py [image.png]
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ASSETS = os.path.join(HERE, "assets")


def main(argv):
    src = argv[1] if len(argv) > 1 else os.path.join(ASSETS, "icon.png")
    if not os.path.isfile(src):
        sys.exit("image introuvable : " + src)
    os.makedirs(ASSETS, exist_ok=True)
    try:
        from PIL import Image
        im = Image.open(src).convert("RGBA")
        im.save(os.path.join(ASSETS, "pbr.ico"), sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64), (128, 128), (256, 256)])
        for n in (96, 64):
            im.resize((n, n), Image.LANCZOS).save(os.path.join(ASSETS, "icon%d.png" % n))
    except ImportError:
        data = open(src, "rb").read()
        if data[:8] != b"\x89PNG\r\n\x1a\n":
            sys.exit("sans Pillow, seule une image PNG est acceptee")
        w, h = struct.unpack(">II", data[16:24])
        if w > 256 or h > 256:
            sys.exit("sans Pillow, l'image doit faire au plus 256x256 (pip install pillow pour redimensionner)")
        entry = struct.pack("<BBBBHHII", w % 256, h % 256, 0, 0, 1, 32, len(data), 6 + 16)
        open(os.path.join(ASSETS, "pbr.ico"), "wb").write(struct.pack("<HHH", 0, 1, 1) + entry + data)
        if src != os.path.join(ASSETS, "icon96.png"):
            open(os.path.join(ASSETS, "icon96.png"), "wb").write(data)
    print("icone ecrite dans", ASSETS)


if __name__ == "__main__":
    main(sys.argv)
