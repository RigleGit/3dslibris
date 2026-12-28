#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
source "$TEST_ROOT/tests/mupdf_bidi_host.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/$1" "$2" >> "$TASK_TMP/footer_under_test.inc"
}
extract source/ui/ui_button_skin.cpp 'UiButtonIconId UiButtonSkin_IconFromLabel('
extract source/library/app_browser.cpp 'void LibraryController::LayoutBrowserNavButtons('
extract source/settings/app_prefs.cpp 'static void SyncLibraryButtonLayout('
extract source/menus/paged_list_menu.cpp 'void PagedListMenu::LayoutFooterButtons('
extract source/settings/font.cpp 'static void LayoutFooterButtons('
extract source/app/app_views.cpp 'static void LayoutBookInfoFooter('
build_test test_footer_buttons -- -I"$ROOT/tests/stubs/image_viewer" -I"$TASK_TMP" -I"$ROOT/tests/stubs" -I"$ROOT/include" -I"$ROOT/third_party/utf8proc" -I"$ROOT/third_party/libunibreak/src" \
  "$ROOT/tests/test_footer_buttons.cpp" "$ROOT/source/ui/button.cpp" \
  "$ROOT/source/shared/text_unicode_utils.cpp" "$ROOT/source/shared/text_wrap_utils.cpp" "$ROOT/source/shared/text_layout_utils.cpp" \
  "$ROOT/source/shared/text_bidi_utils.cpp" "$ROOT/source/shared/text_arabic_shaping.cpp" \
  "${MUPDF_BIDI_HOST[@]}"
"$TEST_OUTDIR/test_footer_buttons"
