set -eu
source "$(dirname "$0")/test_build.sh"
CXXFLAGS="${CXXFLAGS:-} -I$TEST_ROOT/tests/stubs"
build_test test_mobi_ncx_order -- \
  "$TEST_ROOT/tests/test_mobi_ncx_order.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_structured_toc_parser.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_scan.cpp" \
  "$TEST_ROOT/source/shared/debug_log.cpp"
