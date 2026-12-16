set -eu
source "$(dirname "$0")/test_build.sh"
# The stubs shadow book.h, page.h and text.h, so they must come first.
build_test test_page_prerender_idle \
  "$TEST_ROOT/tests/test_page_prerender_idle.cpp" \
  "$TEST_ROOT/source/reader/page_prerender.cpp" \
  -- "-I$TEST_ROOT/tests/stubs/page_prerender"
