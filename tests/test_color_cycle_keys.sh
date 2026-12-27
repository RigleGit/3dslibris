#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/library/app_browser.cpp" 'if (keys & app_.key.x)' > "$TASK_TMP/library_color_key.inc"
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/reader/reflow_reader_input.cpp" 'if (keys & ctrl.color_cycle)' > "$TASK_TMP/reader_color_key.inc"
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/app/app_accessors.cpp" 'void App::SetColorMode(' > "$TASK_TMP/set_color_mode.inc"
build_test test_color_cycle_keys -- -I"$TASK_TMP" -I"$ROOT/tests/stubs" -I"$ROOT/include" \
  "$ROOT/tests/test_color_cycle_keys.cpp" "$ROOT/source/settings/prefs_action_utils.cpp" \
  "$ROOT/source/shared/hyphenation.cpp"
