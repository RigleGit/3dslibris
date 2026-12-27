#!/usr/bin/env bash
# The zoomed-PDF tile mosaic as built for the console, over fake MuPDF and GPU.
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/$1" "$2" >> "$TASK_TMP/mosaic_owners.inc"
}
extract source/formats/mupdf/mupdf_common.cpp 'float ComputeFitScale('
extract source/formats/mupdf/mupdf_common.cpp 'float ComputeEffectiveMuPdfZoom('
extract source/formats/mupdf/mupdf_viewport.cpp 'bool MuPdfInteractiveTileCoversViewport('
build_test test_mupdf_mosaic -- -D__3DS__ -DDSLIBRIS_TEST_CLOCK -I"$TASK_TMP" \
  -I"$TEST_ROOT/third_party/mupdf/include" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_mupdf_mosaic.cpp" \
  "$TEST_ROOT/source/formats/mupdf/mupdf_mosaic.cpp" \
  "$TEST_ROOT/source/formats/common/fixed_layout_mosaic_utils.cpp" \
  "$TEST_ROOT/source/formats/common/pdf_view_utils.cpp" \
  "$TEST_ROOT/source/shared/app_flow_utils.cpp"
