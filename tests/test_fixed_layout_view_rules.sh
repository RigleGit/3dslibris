#!/usr/bin/env bash
# PDF/XPS and comics must move their view the same way.
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  local file="$1"; shift
  for signature in "$@"; do
    python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/$file" "$signature" >> "$TASK_TMP/view_rules.inc"
  done
}
extract source/formats/mupdf/mupdf_viewport.cpp \
  'MuPdfNavigationBounds GetMuPdfNavigationBounds(' \
  'static pdf_view_utils::NormalizedPoint RecenterMuPdfViewportFromPreview(' \
  'static void GetMuPdfPreviewContentBounds(' \
  'pdf_view_utils::NormalizedRect ComputeCurrentMuPdfViewport(' \
  'bool Book::ChangeMuPdfZoom(' 'bool Book::MoveMuPdfViewportToPreview(' \
  'bool Book::TranslateMuPdfViewport(' 'void Book::SetMuPdfViewportInteraction(' \
  'void Book::ResetMuPdfViewport('
extract source/formats/cbz/cbz_view.cpp \
  'pdf_view_utils::NormalizedRect ComputeCurrentCbzViewport(' \
  'bool Book::ChangeCbzZoom(' 'bool Book::MoveCbzViewportToPreview(' \
  'bool Book::TranslateCbzViewport(' 'void Book::SetCbzViewportInteraction(' \
  'void Book::ResetCbzViewport('
build_test test_fixed_layout_view_rules -- -I"$TASK_TMP" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_fixed_layout_view_rules.cpp" \
  "$TEST_ROOT/source/formats/common/pdf_view_utils.cpp"
