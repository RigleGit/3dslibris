set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_mobi_cover_extract \
  -DDSLIBRIS_TEST_HOOKS \
  "$TEST_ROOT/tests/test_mobi_cover_extract.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_cover_extract.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_cover_meta_cache.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_scan.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/third_party/stb"
