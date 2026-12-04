set -eu
source "$(dirname "$0")/test_build.sh"

DJVU_LIB="$(build_djvu_host_lib)"
OUTDIR="${TMPDIR:-/tmp}/3dslibris-tests"
mkdir -p "$OUTDIR"

# The wrapper is built like the app (no exceptions, no RTTI) and linked against
# libdjvu, which uses exceptions internally.
"${CXX:-c++}" -std=c++11 -fno-exceptions -fno-rtti ${CXXFLAGS:-} \
  "$TEST_ROOT/tests/test_djvu_document.cpp" \
  "$TEST_ROOT/source/formats/djvu/djvu_document.cpp" \
  "$TEST_ROOT/source/formats/cbz/cbz_decode.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  "$TEST_ROOT/source/formats/common/pdf_view_utils.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_surface.cpp" \
  "$DJVU_LIB" \
  -I"$TEST_ROOT/include" -I"$TEST_ROOT/tests" -I"$TEST_ROOT/third_party/stb" \
  -I"$TEST_ROOT/third_party/djvulibre" \
  ${LDFLAGS:-} $DJVU_HOST_LDLIBS \
  -o "$OUTDIR/test_djvu_document"

"$OUTDIR/test_djvu_document" "$TEST_ROOT/tests/fixtures/djvu" ${DJVU_REAL_BOOK:+"$DJVU_REAL_BOOK"}
