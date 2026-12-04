#!/usr/bin/env python3
"""Regenerates the synthetic DjVu fixtures in this directory.

Needs the DjVuLibre command line tools (cjb2, c44, djvm, djvmcvt) on PATH or in the
directory given by DJVULIBRE_BIN. They are only required to regenerate the
files; the committed .djvu binaries are what the host tests read.

    DJVULIBRE_BIN=/path/to/djvulibre/tools python3 generate_djvu_fixtures.py

Outputs (all tiny, fully synthetic):
  bitonal.djvu       one JB2 page, 200x300: black block at x20..99,y30..129
  color.djvu         one IW44 page, 150x200: red upper half, blue lower half
  multipage.djvu     bundled, 3 pages: bitonal, color, mostly black bitonal
  truncated.djvu     multipage.djvu cut in the middle of the second page
  garbage.djvu       DjVu magic followed by random-looking bytes
  indirect.djvu      index of an indirect (multi-file) document, pages absent
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))


def tool(name):
    base = os.environ.get("DJVULIBRE_BIN")
    if base:
        return os.path.join(base, name)
    found = shutil.which(name)
    if not found:
        sys.exit("missing DjVuLibre tool: " + name)
    return found


def write_pbm(path, width, height, black):
    """black(x, y) -> True for black pixels; binary P4 bitmap."""
    row_bytes = (width + 7) // 8
    data = bytearray()
    for y in range(height):
        row = bytearray(row_bytes)
        for x in range(width):
            if black(x, y):
                row[x >> 3] |= 0x80 >> (x & 7)
        data += row
    with open(path, "wb") as f:
        f.write(b"P4\n%d %d\n" % (width, height))
        f.write(data)


def write_ppm(path, width, height, pixel):
    data = bytearray()
    for y in range(height):
        for x in range(width):
            data += bytes(pixel(x, y))
    with open(path, "wb") as f:
        f.write(b"P6\n%d %d\n255\n" % (width, height))
        f.write(data)


def run(*args):
    subprocess.run(args, check=True, stdout=subprocess.DEVNULL,
                   stderr=subprocess.DEVNULL)


def main():
    with tempfile.TemporaryDirectory() as tmp:
        def block(x, y):
            return 20 <= x < 100 and 30 <= y < 130

        def lines(x, y):
            return block(x, y) or (140 <= y < 143 and 20 <= x < 180) or \
                   (160 <= y < 163 and 20 <= x < 150)

        def dark(x, y):
            return not (60 <= x < 140 and 100 <= y < 200)

        write_pbm(os.path.join(tmp, "p1.pbm"), 200, 300, lines)
        write_pbm(os.path.join(tmp, "p3.pbm"), 200, 300, dark)
        write_ppm(os.path.join(tmp, "p2.ppm"), 150, 200,
                  lambda x, y: (210, 30, 30) if y < 100 else (30, 30, 210))

        run(tool("cjb2"), "-dpi", "300", os.path.join(tmp, "p1.pbm"),
            os.path.join(tmp, "p1.djvu"))
        run(tool("cjb2"), "-dpi", "300", os.path.join(tmp, "p3.pbm"),
            os.path.join(tmp, "p3.djvu"))
        run(tool("c44"), "-dpi", "300", os.path.join(tmp, "p2.ppm"),
            os.path.join(tmp, "p2.djvu"))

        shutil.copy(os.path.join(tmp, "p1.djvu"), os.path.join(HERE, "bitonal.djvu"))
        shutil.copy(os.path.join(tmp, "p2.djvu"), os.path.join(HERE, "color.djvu"))
        multi = os.path.join(HERE, "multipage.djvu")
        if os.path.exists(multi):
            os.remove(multi)
        run(tool("djvm"), "-c", multi, *[os.path.join(tmp, n)
                                          for n in ("p1.djvu", "p2.djvu", "p3.djvu")])

        data = open(multi, "rb").read()
        with open(os.path.join(HERE, "truncated.djvu"), "wb") as f:
            f.write(data[: len(data) * 3 // 5])
        with open(os.path.join(HERE, "garbage.djvu"), "wb") as f:
            f.write(b"AT&TFORM\x00\x00\x01\x00DJVM" + bytes((i * 37 + 11) & 0xFF for i in range(240)))

        # Indirect (multi-file) document: keep only the index file, as a user
        # does when copying one member of such a document to the SD card.
        out = os.path.join(tmp, "indirect")
        os.mkdir(out)
        run(tool("djvmcvt"), "-i", multi, out, "index.djvu")
        shutil.copy(os.path.join(out, "index.djvu"), os.path.join(HERE, "indirect.djvu"))


if __name__ == "__main__":
    main()
