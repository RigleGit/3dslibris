#!/usr/bin/env bash
# ICO parser/decoder and the cover thumbnail path, with host stb for PNG.
# Set CXXFLAGS/LDFLAGS to "-fsanitize=address,undefined" for a sanitizer run.
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
build_test test_ico_image_utils -- \
  -I"$TEST_ROOT/tests/cover_stubs" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/third_party/stb" \
  "$TEST_ROOT/tests/test_ico_image_utils.cpp" \
  "$TEST_ROOT/source/shared/cover_decode_utils.cpp" \
  "$TEST_ROOT/source/shared/ico_image_utils.cpp" \
  "$TEST_ROOT/source/shared/image_scale_utils.cpp" \
  "$TEST_ROOT/source/core/stb_image_impl.cpp"
