#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
if ! command -v pkg-config >/dev/null || ! pkg-config --exists freetype2; then
  echo "SKIP: native FreeType development files unavailable"
  exit 77
fi
export TEST_FONT_DIR="$TEST_ROOT/sdmc/3ds/3dslibris/font"
FT_FLAGS=()
while IFS= read -r flag; do
  [ -n "$flag" ] && FT_FLAGS+=("$flag")
done < <(split_flags "$(pkg-config --cflags --libs freetype2)")
build_test test_font_chunk_stream -- -fno-exceptions -fno-rtti \
  -I"$TEST_ROOT/tests" \
  "$TEST_ROOT/tests/test_font_chunk_stream.cpp" \
  "$TEST_ROOT/source/ui/font_chunk_stream.cpp" "${FT_FLAGS[@]}"
