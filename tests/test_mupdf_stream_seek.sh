#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [ -z "${MUPDF_HOST_LIB_DIR:-}" ]; then
  echo 'SKIP: native MuPDF libraries required (MUPDF_HOST_LIB_DIR)'
  exit 77
fi
TASK_TMP="$(mktemp -d)"
binary="${DSLIBRIS_COVERAGE_BIN:-$TASK_TMP}/test_mupdf_stream_seek"
trap 'rm -rf "$TASK_TMP"' EXIT
if [ "$(uname -s)" = Darwin ]; then GC_FLAG=-Wl,-dead_strip; else GC_FLAG=-Wl,--gc-sections; fi
"${CXX:-c++}" -std=c++11 ${CXXFLAGS:-} -I"$ROOT/third_party/mupdf/include" \
  "$ROOT/tests/test_mupdf_stream_seek.cpp" \
  "$MUPDF_HOST_LIB_DIR/libmupdf.a" "$MUPDF_HOST_LIB_DIR/libmupdf-third.a" \
  ${LDFLAGS:-} "$GC_FLAG" -lm -o "$binary"
"$binary" "$TASK_TMP/seek.bin"
