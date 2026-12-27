#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
build_test test_mupdf_tile_plan -- -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_mupdf_tile_plan.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_mosaic_utils.cpp" \
  "$TEST_ROOT/source/formats/common/pdf_view_utils.cpp"
