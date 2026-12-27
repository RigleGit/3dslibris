#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
python3 - "$TEST_ROOT" "$TASK_TMP" <<'PY'
from pathlib import Path
import sys
root, out = Path(sys.argv[1]), Path(sys.argv[2])
for name, start, target in (
    ("book_page_nav", "namespace book_nav {", "page_nav.inc"),
    ("reflow_reader_input", "namespace {", "reflow_input.inc")):
    source = root / f"source/reader/{name}.cpp"
    text = source.read_text()
    at = text.index(start)
    line = text.count("\n", 0, at) + 1
    out.joinpath(target).write_text(f'#line {line} "{source}"\n' + text[at:])
PY
extract() {
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/$1" "$2" >> "$TASK_TMP/link_focus.inc"
}
extract reader/image_viewer.cpp 'void ReaderController::InvalidateImageViewer('
extract reader/image_viewer.cpp 'void ReaderController::CloseImageViewer('
extract app/app_views.cpp 'void App::ShowSettingsView('
if grep -q '^void App::LeaveLinkFocus(' "$TEST_ROOT/source/app/app_views.cpp"; then
  extract app/app_views.cpp 'void App::LeaveLinkFocus('
fi
extract app/app_accessors.cpp 'void App::SetColorMode('
build_test test_page_jumps -- -I"$TASK_TMP" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_page_jumps.cpp" "$TEST_ROOT/source/reader/footnote_utils.cpp" \
  "$TEST_ROOT/source/reader/page_repeat_utils.cpp" "$TEST_ROOT/source/reader/fixed_layout_input_utils.cpp" \
  "$TEST_ROOT/source/shared/app_flow_utils.cpp" "$TEST_ROOT/source/settings/prefs_action_utils.cpp" \
  "$TEST_ROOT/source/shared/hyphenation.cpp"
