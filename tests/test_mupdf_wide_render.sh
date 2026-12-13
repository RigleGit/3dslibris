#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
if [ -z "${MUPDF_HOST_LIB_DIR:-}" ]; then
  echo 'SKIP: native MuPDF libraries required (MUPDF_HOST_LIB_DIR)'
  exit 77
fi
if ! pkg-config --exists freetype2; then
  echo 'SKIP: PDF surface integration needs host FreeType headers'
  exit 77
fi
TASK_TMP="$(mktemp -d)"
binary="${DSLIBRIS_COVERAGE_BIN:-$TASK_TMP}/test_mupdf_wide_render"
trap 'rm -rf "$TASK_TMP"' EXIT
if [ "$(uname -s)" = Darwin ]; then
  DEAD_STRIP=-Wl,-dead_strip
else
  DEAD_STRIP=-Wl,--gc-sections
fi
for signature in 'TextRenderer::TextRenderer(' 'TextRenderer::~TextRenderer(' 'void TextRenderer::SetScreen(' 'u16 *TextRenderer::GetScreen(' 'void TextRenderer::SetOrientation(' 'u8 TextRenderer::GetOrientation(' 'void TextRenderer::SetColorMode(' 'int TextRenderer::GetColorMode('; do
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/ui/text_renderer.cpp" "$signature" >> "$TASK_TMP/renderer_accessors.inc"
done
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/formats/mupdf/mupdf_draw.cpp" 'static bool BlitBitmapCacheViewport(' > "$TASK_TMP/viewport_blit.inc"
# Exercise the actual interactive-cache owner with real MuPDF. Only inactive
# worker platform operations are substituted in the test.
for signature in 'void ResetMuPdfRenderFailureState(' 'bool HasMuPdfInteractiveRenderFailed(' 'bool IsMuPdfPageRenderBlocked(' 'void CancelMuPdfIncrementalRenderState(' 'bool PromoteMuPdfAdjacentSlotIfMatching(' 'static void RetireMuPdfDisplayList(' 'bool EnsureMuPdfDisplayListForPage(' 'bool EnsureCurrentMuPdfInteractiveTile(' 'bool EnsureCurrentMuPdfPreviewCache('; do
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/formats/mupdf/mupdf_worker.cpp" "$signature" >> "$TASK_TMP/interactive_owner.inc"
done
for signature in 'bool MuPdfInteractiveTileCoversViewport(' 'bool CanReuseMuPdfInteractiveRaster(' 'MuPdfNavigationBounds GetMuPdfNavigationBounds(' 'static void GetMuPdfPreviewContentBounds(' 'pdf_view_utils::NormalizedRect ComputeCurrentMuPdfViewport('; do
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/formats/mupdf/mupdf_viewport.cpp" "$signature" >> "$TASK_TMP/viewport_owner.inc"
done
for signature in 'float ComputeFitScale(' 'float ComputeEffectiveMuPdfZoom('; do
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/formats/mupdf/mupdf_common.cpp" "$signature" >> "$TASK_TMP/viewport_owner.inc"
done
"${CXX:-c++}" -std=c++11 -ffunction-sections -fdata-sections ${CXXFLAGS:-} \
  $(pkg-config --cflags freetype2) \
  -I"$TASK_TMP" -I"$ROOT/tests/stubs/wide_surface" -I"$ROOT/include" \
  -I"$ROOT/third_party/mupdf/include" \
  "$ROOT/tests/test_mupdf_wide_render.cpp" \
  "$ROOT/source/formats/mupdf/mupdf_render.cpp" \
  "$ROOT/source/ui/text.cpp" "$ROOT/source/ui/text_screen_surface.cpp" \
  "$ROOT/source/ui/text_wide_surface.cpp" \
  "$ROOT/source/formats/common/fixed_layout_blit_utils.cpp" "$ROOT/source/formats/common/fixed_layout_surface.cpp" \
  "$ROOT/source/formats/common/pdf_view_utils.cpp" \
  "$ROOT/source/shared/app_flow_utils.cpp" \
  "$MUPDF_HOST_LIB_DIR/libmupdf.a" "$MUPDF_HOST_LIB_DIR/libmupdf-third.a" \
  ${LDFLAGS:-} "$DEAD_STRIP" -lm -o "$binary"
"$binary" "$TASK_TMP/stripes.pdf"
