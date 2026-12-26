#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/$1" "$2" >> "$TASK_TMP/prefs_touch_under_test.inc"
}
for signature in 'void Button::Move(' 'void Button::Resize(' 'bool Button::EnclosesPoint('; do
  extract source/ui/button.cpp "$signature"
done
for signature in 'static u8 NormalizeVisibleCount(' 'static void ClampSelectedIndex(' 'static void SyncLibraryButtonLayout('; do
  extract source/settings/app_prefs.cpp "$signature"
done
if grep -q '^static int TouchedPrefsTarget(' "$ROOT/source/settings/app_prefs.cpp"; then
  extract source/settings/app_prefs.cpp 'static int TouchedPrefsTarget('
fi
extract source/settings/app_prefs.cpp 'void SettingsController::PrefsHandleTouch('
build_test test_prefs_touch -- -I"$ROOT/tests/stubs/image_viewer" -I"$TASK_TMP" \
  -I"$ROOT/tests/stubs" -I"$ROOT/include" "$ROOT/tests/test_prefs_touch.cpp" \
  "$ROOT/source/ui/touch_utils.cpp" "$ROOT/source/settings/prefs_button_context_utils.cpp"
