#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/formats/cbz/cbz_view.cpp" 'void DrawCbzLoadFailure(' > "$TASK_TMP/failure_panels.inc"
python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/formats/mupdf/mupdf_draw.cpp" 'static void DrawMuPdfLoadFailure(' >> "$TASK_TMP/failure_panels.inc"
build_test test_fixed_layout_failure_text -- -I"$TASK_TMP" -I"$TEST_ROOT/include" "$TEST_ROOT/tests/test_fixed_layout_failure_text.cpp"
