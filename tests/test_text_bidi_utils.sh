set -eu
source "$(dirname "$0")/test_build.sh"
source "$TEST_ROOT/tests/mupdf_bidi_host.sh"
build_test test_text_bidi_utils \
  "$TEST_ROOT/tests/test_text_bidi_utils.cpp" \
  "$TEST_ROOT/source/shared/text_bidi_utils.cpp" \
  "${MUPDF_BIDI_HOST[@]}" \
  -I"$TEST_ROOT/tests/stubs"
