set -eu
source "$(dirname "$0")/test_build.sh"
source "$TEST_ROOT/tests/mupdf_bidi_host.sh"
build_test test_book_xml_text_emit \
  "$TEST_ROOT/tests/test_book_xml_text_emit.cpp" \
  "$TEST_ROOT/source/core/parse.cpp" \
  "$TEST_ROOT/source/shared/text_unicode_utils.cpp" \
  "$TEST_ROOT/source/shared/text_layout_utils.cpp" \
  "$TEST_ROOT/source/shared/text_bidi_utils.cpp" \
  "$TEST_ROOT/source/shared/text_arabic_shaping.cpp" \
  "$TEST_ROOT/source/book/book_xml_text_emit.cpp" \
  "$TEST_ROOT/source/book/bidi_line_order.cpp" \
  "$TEST_ROOT/source/book/book_xml_justify_plan.cpp" \
  "$TEST_ROOT/source/shared/hyphenation.cpp" \
  "${MUPDF_BIDI_HOST[@]}" \
  -I"$TEST_ROOT/tests/stubs"
