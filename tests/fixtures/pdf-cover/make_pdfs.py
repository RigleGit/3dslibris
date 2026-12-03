#!/usr/bin/env python3
"""Writes small hand-built PDF fixtures for the cover test (no external libs)."""
import hashlib, struct, sys
from pathlib import Path

PAD = bytes.fromhex("28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A")


def rc4(key, data):
    s = list(range(256)); j = 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) % 256
        s[i], s[j] = s[j], s[i]
    out = bytearray(); i = j = 0
    for b in data:
        i = (i + 1) % 256; j = (j + s[i]) % 256
        s[i], s[j] = s[j], s[i]
        out.append(b ^ s[(s[i] + s[j]) % 256])
    return bytes(out)


def build(objs, trailer_extra=b""):
    out = bytearray(b"%PDF-1.4\n")
    offsets = []
    for n, body in enumerate(objs, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % n + body + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objs) + 1)
    for off in offsets:
        out += b"%010d 00000 n \n" % off
    out += b"trailer\n<< /Size %d /Root 1 0 R %s>>\nstartxref\n%d\n%%%%EOF\n" % (
        len(objs) + 1, trailer_extra, xref)
    return bytes(out)


def page_pdf(w, h, encrypt=False):
    content = b"1 0 0 rg 0 0 %d %d re f 0 0 1 rg %.2f %.2f %.2f %.2f re f" % (
        w, h, w / 4, h / 4, w / 2, h / 2)
    objs = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %d %d] /Contents 4 0 R "
        b"/Resources << >> >>" % (w, h),
        b"<< /Length %d >>\nstream\n" % len(content) + content + b"\nendstream",
    ]
    if not encrypt:
        return build(objs)
    fid = b"0123456789abcdef"
    p = -4
    user_pw = (b"secret" + PAD)[:32]
    okey = hashlib.md5((b"owner" + PAD)[:32]).digest()[:5]
    o = rc4(okey, user_pw)
    key = hashlib.md5(user_pw + o + struct.pack("<i", p) + fid).digest()[:5]
    u = rc4(key, PAD)
    objs.append(b"<< /Filter /Standard /V 1 /R 2 /O <%s> /U <%s> /P %d >>" %
                (o.hex().encode(), u.hex().encode(), p))
    return build(objs, b"/Encrypt 5 0 R /ID [<%s> <%s>] " %
                 (fid.hex().encode(), fid.hex().encode()))


if __name__ == "__main__":
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    (out / "a4.pdf").write_bytes(page_pdf(595, 842))
    (out / "a0.pdf").write_bytes(page_pdf(2384, 3370))
    (out / "huge.pdf").write_bytes(page_pdf(14400, 14400))
    (out / "tiny.pdf").write_bytes(page_pdf(3, 5))
    (out / "encrypted.pdf").write_bytes(page_pdf(595, 842, encrypt=True))
