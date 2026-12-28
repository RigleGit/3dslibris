#!/usr/bin/env bash
# Prints the page fingerprint of the fixture books for a source tree.
# Usage: layout_fingerprint.sh [TREE] > out.txt   (default: this tree)
# Extra books: LAYOUT_EXTRA_DIR=/folder/with/books
# A test that needs the real renderer sets LAYOUT_TOOL and LAYOUT_TEST=1.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
TREE="$(cd "${1:-$HERE/..}" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
export LAYOUT_TOOL="${LAYOUT_TOOL:-$HERE/layout_fingerprint.cpp}" LAYOUT_WORK="$WORK"
# test_build.sh puts binaries under TMPDIR: two trees compared at once must not
# overwrite each other's tool.
export TMPDIR="$WORK/tmp" TEST_OUTDIR="$WORK/tmp/3dslibris-tests"
mkdir -p "$TMPDIR"
# The real text renderer replaces the stand-in used by the unit tests.
cp -R "$TREE/tests/stubs" "$WORK/stubs"
rm -r "$WORK/stubs/ui"
# FreeType brings its own FT_Vector.
sed 's/} FT_Vector;/} StubVector;/' "$TREE/tests/stubs/3ds.h" > "$WORK/stubs/3ds.h"
cat "$HERE/layout_platform.h" >> "$WORK/stubs/3ds.h"
python3 - "$TREE/tests/test_book_parser_integration.sh" "$WORK/build.sh" <<'PY'
import re, sys
text = open(sys.argv[1]).read()
def swap(old, new):
    global text
    assert old in text, old
    text = text.replace(old, new)
swap('source "$(dirname "$0")/test_build.sh"', 'source "$TREE/tests/test_build.sh"')
swap('"$TEST_ROOT/tests/test_book_parser_integration.cpp"', '"$LAYOUT_TOOL"')
swap('"-I$TEST_ROOT/tests/stubs"', '"-I$LAYOUT_WORK/stubs"')
swap('"$TEST_ROOT/tests/stubs/', '"$LAYOUT_WORK/stubs/')
# On Linux that test counts allocations through a malloc it defines itself.
text = text.replace('-DIMAGE_TEST_WRAP_MALLOC -Wl,--wrap=malloc', '')
ui = ''.join('  "$TEST_ROOT/source/ui/%s.cpp" \\\n' % n for n in (
    'text', 'text_renderer', 'text_screen_surface', 'text_wide_surface',
    'font_manager', 'font_chunk_stream', 'gradient_utils'))
ui += '  "$TEST_ROOT/source/shared/glyph_blend_utils.cpp" \\\n'
link = text.index('  "${THIRD_PARTY_OBJS[@]}"')
text = text[:link] + ui + '  $FREETYPE \\\n' + text[link:]
end = text.index('-o "$TEST_OUTDIR/test_book_parser_integration"')
text = text[:end] + '-o "$TEST_OUTDIR/layout_fingerprint"\n'
text += r'''
FONTS="$TEST_ROOT/sdmc/3ds/3dslibris/font"
if [ -n "${LAYOUT_TEST:-}" ]; then
  "$TEST_OUTDIR/layout_fingerprint" "$FONTS" "$CBZ_TMP"
  exit
fi
mkdir -p "$CBZ_TMP/plain"
cp "$TEST_ROOT"/tests/fixtures/books/* "$CBZ_TMP/plain/"
(cd "$TEST_ROOT/tests/fixtures/epub-render-test" && zip -qr "$CBZ_TMP/plain/render-test.epub" .)
if [ -n "${LAYOUT_EXTRA_DIR:-}" ]; then cp "$LAYOUT_EXTRA_DIR"/* "$CBZ_TMP/plain/"; fi
find "$CBZ_TMP" -type f \( -name '*.epub' -o -name '*.fb2' -o -name '*.fbz' \
  -o -name '*.mobi' -o -name '*.azw3' -o -name '*.txt' -o -name '*.md' \
  -o -name '*.rtf' -o -name '*.odt' -o -name '*.docx' \) | sort > "$LAYOUT_WORK/books"
export FONTS
run_one() {
  local cache; cache="$(mktemp -d "$LAYOUT_WORK/cache.XXXXXX")"
  local key; key="$(printf '%s' "$1" | tr '/' '_')"
  "$TEST_OUTDIR/layout_fingerprint" "$FONTS" "$cache" "$(dirname "$1")" \
    "$(basename "$1")" > "$LAYOUT_WORK/result.$key" 2> "$LAYOUT_WORK/error.$key" ||
    echo "tool failed on $(basename "$1")" >> "$LAYOUT_WORK/result.$key"
}
export -f run_one
xargs -P 6 -I{} bash -c 'run_one "$1"' _ {} < "$LAYOUT_WORK/books"
'''
open(sys.argv[2], 'w').write(text)
PY
export TREE
FREETYPE="$(pkg-config --cflags --libs freetype2)"
# Before the rename the screens were called left and right.
grep -q screentop "$TREE/include/ui/text.h" ||
  FREETYPE="-Dscreentop=screenleft -Dscreenbottom=screenright $FREETYPE"
# Older trees declare this and never define it.
! grep -q GetScriptScale "$TREE/include/ui/text_renderer.h" ||
  FREETYPE="-DTREE_DECLARES_SCRIPT_SCALE $FREETYPE"
export FREETYPE
bash "$WORK/build.sh" > "$WORK/log" 2>&1 || { tail -60 "$WORK/log" >&2; exit 1; }
if [ -n "${LAYOUT_TEST:-}" ]; then tail -1 "$WORK/log"; exit; fi
cat "$WORK"/result.* | sed "/^\[OK\]/d"
