#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
if ! command -v pkg-config >/dev/null || ! pkg-config --exists freetype2; then
  echo "SKIP: native FreeType development files unavailable"
  exit 77
fi
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
FONTS="$TEST_ROOT/sdmc/3ds/3dslibris/font"
cp "$FONTS"/Liberation*.ttf "$TASK_TMP/"
python3 -I "$TEST_ROOT/tests/make_bitmap_strike_font.py" \
  "$FONTS/LiberationSerif-Regular.ttf" "$TASK_TMP/Strike.ttf" "$TASK_TMP/BitmapOnly.ttf"
export TEST_BITMAP_FONT_DIR="$TASK_TMP"
FT_FLAGS=()
while IFS= read -r flag; do
  [ -n "$flag" ] && FT_FLAGS+=("$flag")
done < <(split_flags "$(pkg-config --cflags --libs freetype2)")
build_test test_font_bitmap_strikes -- -fno-exceptions -fno-rtti \
  -I"$TEST_ROOT/tests/stubs/resource_owner" \
  "$TEST_ROOT/tests/test_font_bitmap_strikes.cpp" \
  "$TEST_ROOT/source/ui/font_manager.cpp" \
  "$TEST_ROOT/source/ui/font_chunk_stream.cpp" \
  "$TEST_ROOT/source/shared/debug_log.cpp" "${FT_FLAGS[@]}"
