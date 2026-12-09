#!/bin/bash
set -eu
source "$(dirname "$0")/test_build.sh"

CC_BIN="${CC:-cc}"
ZLIB_DIR="$TEST_ROOT/third_party/mupdf/thirdparty/zlib"
MINIZIP_DIR="$ZLIB_DIR/contrib/minizip"
MZ_OBJS=()
for f in unzip ioapi; do
  obj="$TEST_OUTDIR/zbatch_minizip_${f}.o"
  # shellcheck disable=SC2086
  "$CC_BIN" -std=c99 ${CFLAGS:-} -I"$ZLIB_DIR" -I"$ZLIB_DIR/contrib" \
    -c "$MINIZIP_DIR/${f}.c" -o "$obj"
  MZ_OBJS+=("$obj")
done

"${CXX:-c++}" -std=c++11 ${CXXFLAGS:-} \
  "-I$TEST_ROOT/include" "-I$ZLIB_DIR" "-I$ZLIB_DIR/contrib" \
  "-I$TEST_ROOT/third_party/stb" \
  "$TEST_ROOT/tests/test_zip_image_batch_probe.cpp" \
  "$TEST_ROOT/source/formats/common/zip_image_batch_probe.cpp" \
  "$TEST_ROOT/source/formats/common/image_probe_utils.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  "${MZ_OBJS[@]}" -lz \
  -o "$TEST_OUTDIR/test_zip_image_batch_probe"

ZIP="$TEST_OUTDIR/zbatch-images.zip"
python3 -I - "$ZIP" "$TEST_ROOT/tests/fixtures" <<'PY'
import struct, sys, zipfile, zlib, os, random
out, fx = sys.argv[1], sys.argv[2]
random.seed(7)
def png(w, h):
    def ch(t, d):
        c = struct.pack('>I', len(d)) + t + d
        return c + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    raw = b''.join(b'\x00' + bytes(random.randrange(256) for _ in range(w * 3)) for _ in range(h))
    return b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b'')
def gif(w, h):
    return b'GIF89a' + struct.pack('<HH', w, h) + b'\x80\x00\x00' + b'\x00\x00\x00\xff\xff\xff' + b';'
jpg = open(os.path.join(fx, 'jpeg-scan/baseline-color.jpg'), 'rb').read()
com = lambda n: b'\xff\xfe' + struct.pack('>H', n + 2) + b'x' * n
jpg_com = jpg[:2] + com(9000) + jpg[2:]               # SOF only after >4 KiB
jpg_far = jpg[:2] + com(60000) + com(9000) + jpg[2:]  # SOF beyond 64 KiB: neither path sizes it
bad_png = png(20, 20)
bad_png = bad_png[:20] + bytes(255 - b for b in bad_png[20:60]) + bad_png[60:]
svg_png = b'<svg xmlns="http://www.w3.org/2000/svg" width="5" height="5"/>'
with zipfile.ZipFile(out, 'w') as z:
    z.writestr('mimetype', b'application/epub+zip', compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/text.xhtml', b'<p>' + b'a' * 300000 + b'</p>', compress_type=zipfile.ZIP_STORED)
    for i in range(30):
        z.writestr('OEBPS/img/s%02d.png' % i, png(8 + i, 6 + i), compress_type=zipfile.ZIP_STORED if i % 2 else zipfile.ZIP_DEFLATED)
    z.writestr('OEBPS/img/BIG.PNG', png(300, 100), compress_type=zipfile.ZIP_DEFLATED)  # >64 KiB uncompressed
    z.writestr('OEBPS/img/a.gif', gif(17, 9), compress_type=zipfile.ZIP_DEFLATED)
    z.writestr('OEBPS/img/b.gif', gif(18, 10), compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/c.jpg', jpg, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr('OEBPS/img/d.jpeg', jpg, compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/com.jpg', jpg_com, compress_type=zipfile.ZIP_DEFLATED)
    z.writestr('OEBPS/img/com_stored.jpg', jpg_com, compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/far.jpg', jpg_far, compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/corrupt.png', bad_png, compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/notimage.png', b'hello', compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/svgish.png', svg_png, compress_type=zipfile.ZIP_STORED)
    z.writestr('OEBPS/img/wrap.svg', svg_png, compress_type=zipfile.ZIP_DEFLATED)
# Corrupt the deflate stream of one entry in place.
data = bytearray(open(out, 'rb').read())
info = zipfile.ZipFile(out).getinfo('OEBPS/img/s02.png')
start = info.header_offset + 30 + len(info.filename.encode()) + 4
for k in range(start, start + 24):
    data[k] ^= 0x5a
open(out, 'wb').write(bytes(data))
PY

"$TEST_OUTDIR/test_zip_image_batch_probe" "$ZIP"
if [ -n "${REAL_EPUB_PATH:-}" ]; then
  "$TEST_OUTDIR/test_zip_image_batch_probe" "$REAL_EPUB_PATH" --bench
fi
