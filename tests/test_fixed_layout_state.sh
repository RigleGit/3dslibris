#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/$1" "$2" >> "$TASK_TMP/fixed_layout.inc"
}
extract source/formats/cbz/cbz_view.cpp 'bool Book::JumpCbzChapter('
extract source/formats/mupdf/mupdf_viewport.cpp 'bool Book::JumpMuPdfChapter('
extract source/formats/mupdf/mupdf_document.cpp 'void Book::ResetMuPdfState('
build_test test_fixed_layout_state -- -I"$TASK_TMP" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_fixed_layout_state.cpp"
