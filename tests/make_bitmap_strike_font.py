#!/usr/bin/env python3
"""Builds two test fonts from a bundled TrueType font, without third-party code.

usage: make_bitmap_strike_font.py SOURCE.ttf STRIKE.ttf BITMAP_ONLY.ttf

STRIKE adds a 1-bit bitmap of 'A' at 12 px next to its outline.
BITMAP_ONLY keeps that bitmap and drops the outlines.
"""
import struct
import sys

PPEM = 12
ROWS = [0x18, 0x24, 0x42, 0x42, 0x7E, 0x42, 0x42, 0x42, 0x42]


def read_tables(data):
    count = struct.unpack(">H", data[4:6])[0]
    tables = {}
    for i in range(count):
        tag, _, offset, length = struct.unpack(">4sIII", data[12 + 16 * i:28 + 16 * i])
        tables[tag] = data[offset:offset + length]
    return tables


def glyph_for(cmap, codepoint):
    for i in range(struct.unpack(">H", cmap[2:4])[0]):
        platform, encoding, offset = struct.unpack(">HHI", cmap[4 + 8 * i:12 + 8 * i])
        sub = cmap[offset:]
        if (platform, encoding) != (3, 1) or struct.unpack(">H", sub[:2])[0] != 4:
            continue
        segments = struct.unpack(">H", sub[6:8])[0] // 2
        ends = struct.unpack(">%dH" % segments, sub[14:14 + 2 * segments])
        base = 16 + 2 * segments
        starts = struct.unpack(">%dH" % segments, sub[base:base + 2 * segments])
        base += 2 * segments
        deltas = struct.unpack(">%dH" % segments, sub[base:base + 2 * segments])
        base += 2 * segments
        for s in range(segments):
            if starts[s] <= codepoint <= ends[s]:
                range_offset = struct.unpack(">H", sub[base + 2 * s:base + 2 * s + 2])[0]
                assert range_offset == 0
                return (codepoint + deltas[s]) & 0xFFFF
    raise SystemExit("glyph not found")


def bitmap_tables(glyph):
    image = struct.pack(">BBbbB", len(ROWS), 8, 0, len(ROWS), 9) + bytes(ROWS)
    ebdt = struct.pack(">I", 0x00020000) + image
    line = struct.pack(">bbBbbbbbbbbb", 10, -2, 9, 1, 0, 0, 0, 0, 0, 0, 0, 0)
    subtable = struct.pack(">HHIII", 1, 1, 4, 0, len(image))
    index_array = struct.pack(">HHI", glyph, glyph, 8)
    size = struct.pack(">IIII", 8 + 48, len(index_array) + len(subtable), 1, 0)
    size += line + line + struct.pack(">HHBBBb", glyph, glyph, PPEM, PPEM, 1, 1)
    eblc = struct.pack(">II", 0x00020000, 1) + size + index_array + subtable
    return {b"EBDT": ebdt, b"EBLC": eblc}


def write_font(path, tables):
    tags = sorted(tables)
    offset = 12 + 16 * len(tags)
    records, body = b"", b""
    for tag in tags:
        data = tables[tag]
        records += struct.pack(">4sIII", tag, 0, offset + len(body), len(data))
        body += data + b"\0" * (-len(data) % 4)
    with open(path, "wb") as f:
        f.write(struct.pack(">IHHHH", 0x00010000, len(tags), 0, 0, 0) + records + body)


def main():
    source, strike, bitmap_only = sys.argv[1:4]
    with open(source, "rb") as f:
        tables = read_tables(f.read())
    tables.update(bitmap_tables(glyph_for(tables[b"cmap"], ord("A"))))
    write_font(strike, tables)
    for tag in (b"glyf", b"loca", b"fpgm", b"prep", b"cvt "):
        tables.pop(tag, None)
    write_font(bitmap_only, tables)


main()
