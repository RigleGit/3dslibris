#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/$1" "$2" >> "$TASK_TMP/prefs_reset_under_test.inc"
}
if grep -q '^void Prefs::ResetSettings()' "$ROOT/source/settings/prefs.cpp"; then
  extract source/settings/prefs.cpp 'void Prefs::ResetSettings()'
fi
extract source/settings/prefs.cpp 'void Prefs::Init()'
extract source/settings/app_prefs.cpp 'static void ShowSelectedBrowserPage('
extract source/app/app_accessors.cpp 'void App::SelectBookAndShowPage('
extract source/app/app_accessors.cpp 'void App::SetColorMode('
extract source/settings/app_prefs.cpp 'void SettingsController::ResetToDefaults('
build_test test_prefs_reset -- -I"$TASK_TMP" -I"$ROOT/tests/stubs" -I"$ROOT/include" \
  "$ROOT/tests/test_prefs_reset.cpp" "$ROOT/source/library/browser_view_utils.cpp" \
  "$ROOT/source/shared/utf8_utils.cpp"
