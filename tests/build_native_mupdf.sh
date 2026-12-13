#!/usr/bin/env bash
# Build the vendored MuPDF libraries for dependency-backed host tests.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${MUPDF_HOST_LIB_DIR:-$ROOT/build-tests/native-mupdf}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
make -C "$ROOT/third_party/mupdf" -j"${JOBS:-2}" \
  OUT="$OUT" build=release minimal3ds=yes libs shared=no threading=no \
  HAVE_PTHREAD=no HAVE_GLUT=no HAVE_OBJCOPY=no html=no xps=yes svg=no \
  mujs=no brotli=no extract=no barcode=no tofu=yes tofu_cjk=yes \
  XCFLAGS='-DFZ_ENABLE_ICC=0 -DFZ_ENABLE_JPX=0 -ffunction-sections -fdata-sections'
printf 'Native MuPDF libraries: %s\n' "$OUT"
