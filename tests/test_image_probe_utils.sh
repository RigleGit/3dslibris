#!/bin/sh
set -eu
source "$(dirname "$0")/test_build.sh"

build_test test_image_probe_utils \
  "$TEST_ROOT/tests/test_image_probe_utils.cpp" \
  "$TEST_ROOT/source/formats/common/image_probe_utils.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp" \
  -I"$TEST_ROOT/third_party/stb" \
  -DTEST_FIXTURES_DIR=\""$TEST_ROOT/tests/fixtures"\"
