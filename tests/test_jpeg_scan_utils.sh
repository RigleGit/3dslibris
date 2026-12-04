#!/bin/bash
set -eu
ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
OUTDIR="${TMPDIR:-/tmp}/3dslibris-tests/jpeg-scan"
mkdir -p "$OUTDIR"
"${CXX:-c++}" -std=c++11 ${CXXFLAGS:-} -fno-exceptions -fno-rtti \
  "$ROOT/tests/test_jpeg_scan_utils.cpp" \
  "$ROOT/source/formats/common/jpeg_scan_utils.cpp" \
  "$ROOT/source/core/stb_image_impl.cpp" \
  -I"$ROOT/tests" -I"$ROOT/include" -I"$ROOT/third_party/stb" \
  ${LDFLAGS:-} -o "$OUTDIR/test"
"$OUTDIR/test" "$ROOT/tests/fixtures/jpeg-scan"
