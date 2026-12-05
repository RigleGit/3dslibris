#!/usr/bin/env python3
"""Convert hyph-utf8 TeX pattern files into compact .hyb binary files.

Usage: python3 -I tools/hyph/build_patterns.py [src_dir] [out_dir]
Defaults: third_party/hyph-utf8 -> sdmc/3ds/3dslibris/hyph

Input per language: hyph-<tag>.pat.txt (one pattern per line) and optional
hyph-<tag>.hyp.txt (exceptions, one word per line with '-' at break points).

Output <lang>.hyb, little endian, all sections 4-byte aligned:
  header (24 bytes)
    char[4] magic "HYB1"
    u16 alpha_count   letters (without the '.' edge marker)
    u16 reserved
    u32 node_count    trie nodes, node 0 is the root
    u32 pool_size     bytes in value pool (multiple of 4)
    u32 exc_count
    u32 exc_data_size bytes in exception data (multiple of 4)
  u32 alphabet[alpha_count]   sorted codepoints; letter index = position + 1
  node[node_count]  (8 bytes each; children contiguous, sorted by ch)
    u8 ch (letter index, 0 = '.'), u8 child_count, u16 val_off,
    u32 first_child
  pool: byte 0 = pad; entries {u8 n, u8 values[n]} where values[j] is the
        digit placed before letter j of the pattern (n = letters + 1)
  u32 exc_offsets[exc_count]  offsets into exception data, sorted by word
  exception data entry: u8 len, u8 letters[len], u8 mask[(len+7)//8];
        bit t set = break allowed after t letters.
"""
import os
import struct
import sys

LANGS = {
    # output name: source tag
    "en-us": "en-us",
    "en-gb": "en-gb",
    "es": "es",
    "fr": "fr",
    "de": "de-1996",
    "it": "it",
    "pt": "pt",
    "ca": "ca",
}


def read_lines(path):
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as f:
        out = []
        for line in f:
            line = line.strip()
            if not line or line[0] in "%#":
                continue
            out.append(line.lower())
        return out


def parse_pattern(p):
    letters, vals = [], [0]
    for ch in p:
        if ch.isdigit():
            vals[-1] = int(ch)
        else:
            letters.append(ch)
            vals.append(0)
    return letters, vals


def build(patterns, exceptions):
    pats = [parse_pattern(p) for p in patterns]
    excs = []
    for e in exceptions:
        word = e.replace("-", "")
        breaks = set()
        t = 0
        for ch in e:
            if ch == "-":
                breaks.add(t)
            else:
                t += 1
        excs.append((word, breaks))

    chars = {"."}
    for letters, _ in pats:
        chars.update(letters)
    for w, _ in excs:
        chars.update(w)
    alpha = sorted(c for c in chars if c != ".")
    assert len(alpha) < 255
    idx = {c: i + 1 for i, c in enumerate(alpha)}
    idx["."] = 0

    # trie as nested dict
    root = {"ch": 0, "kids": {}, "val": None}
    for letters, vals in pats:
        if not any(vals):
            continue
        n = root
        for ch in letters:
            i = idx[ch]
            n = n["kids"].setdefault(i, {"ch": i, "kids": {}, "val": None})
        n["val"] = bytes(vals)

    pool = bytearray(b"\0")
    pool_idx = {}

    def pool_off(v):
        if v not in pool_idx:
            pool_idx[v] = len(pool)
            pool.append(len(v))
            pool.extend(v)
        return pool_idx[v]

    # BFS numbering so children are contiguous
    order = [root]
    nodes_out = []
    head = 0
    while head < len(order):
        n = order[head]
        head += 1
        n["index"] = head - 1
        kids = [n["kids"][k] for k in sorted(n["kids"])]
        n["first"] = len(order) if kids else 0
        order.extend(kids)
    for n in order:
        voff = pool_off(n["val"]) if n["val"] is not None else 0
        assert voff < 65536 and len(n["kids"]) < 256
        nodes_out.append(struct.pack("<BBHI", n["ch"], len(n["kids"]), voff, n["first"]))
    while len(pool) % 4:
        pool.append(0)

    exc_entries = []
    for w, br in excs:
        key = bytes(idx[c] for c in w)
        mask = bytearray((len(key) + 7) // 8)
        for t in br:
            if 0 < t < len(key):
                mask[t // 8] |= 1 << (t % 8)
        exc_entries.append((key, bytes([len(key)]) + key + bytes(mask)))
    exc_entries.sort(key=lambda e: e[0])
    exc_data = bytearray()
    exc_offs = []
    for _, blob in exc_entries:
        exc_offs.append(len(exc_data))
        exc_data.extend(blob)
    while len(exc_data) % 4:
        exc_data.append(0)

    out = bytearray()
    out += b"HYB1"
    out += struct.pack("<HHIIII", len(alpha), 0, len(order), len(pool), len(exc_entries), len(exc_data))
    for c in alpha:
        out += struct.pack("<I", ord(c))
    for nb in nodes_out:
        out += nb
    out += pool
    for o in exc_offs:
        out += struct.pack("<I", o)
    out += exc_data
    return bytes(out), len(order), len(pats), len(excs)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else "third_party/hyph-utf8"
    dst = sys.argv[2] if len(sys.argv) > 2 else "sdmc/3ds/3dslibris/hyph"
    os.makedirs(dst, exist_ok=True)
    for name, tag in sorted(LANGS.items()):
        pats = read_lines(os.path.join(src, "hyph-%s.pat.txt" % tag))
        excs = read_lines(os.path.join(src, "hyph-%s.hyp.txt" % tag))
        blob, nodes, npat, nexc = build(pats, excs)
        with open(os.path.join(dst, name + ".hyb"), "wb") as f:
            f.write(blob)
        print("%-6s patterns=%5d exceptions=%3d nodes=%6d bytes=%7d" % (name, npat, nexc, nodes, len(blob)))


if __name__ == "__main__":
    main()
