"""Ikona aplikacji: data/icons/apollon.svg -> platform/win32/apollon.ico.

Uruchamiać ręcznie po zmianie SVG (wynik jest w repozytorium, budowanie nie
potrzebuje ani rsvg-convert, ani Pythona):

    python tools/make_icon.py

rsvg-convert pochodzi z MSYS2 CLANG64 (librsvg). Wpisy ICO są w formacie PNG
(Windows Vista i nowsze).
"""
import os
import shutil
import struct
import subprocess
import sys
import tempfile

SIZES = [16, 20, 24, 32, 40, 48, 64, 256]


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    svg = os.path.join(root, "data", "icons", "apollon.svg")
    ico = os.path.join(root, "platform", "win32", "apollon.ico")
    rsvg = shutil.which("rsvg-convert") or r"C:\msys64\clang64\bin\rsvg-convert.exe"
    images = []
    with tempfile.TemporaryDirectory() as tmp:
        for size in SIZES:
            png = os.path.join(tmp, "%d.png" % size)
            subprocess.run([rsvg, "-w", str(size), "-h", str(size), "-o", png, svg], check=True)
            with open(png, "rb") as f:
                images.append((size, f.read()))
    header = struct.pack("<HHH", 0, 1, len(images))
    offset = len(header) + 16 * len(images)
    entries = b""
    data = b""
    for size, png in images:
        dim = 0 if size >= 256 else size
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(png), offset + len(data))
        data += png
    with open(ico, "wb") as f:
        f.write(header + entries + data)
    print("zapisano %s (%d rozmiarów)" % (ico, len(images)))


if __name__ == "__main__":
    sys.exit(main())
