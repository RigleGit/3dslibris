#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/$1" "$2" >> "$TASK_TMP/$3.inc"
}
extract source/app/app_accessors.cpp 'void App::SetMode(' app_state
extract source/app/app_accessors.cpp 'void App::ReSortLibraryBooks(' app_state
extract source/app/app_accessors.cpp 'void App::SelectBookAndShowPage(' app_state
extract source/reader/app_book_internal.cpp 'void LeaveSettingsBeforeOpen(' reader_state
extract source/reader/app_book_internal.cpp 'void EnsureBookMode(' reader_state
extract source/reader/reflow_reader_input.cpp 'static void FinishInlineLinkHold(' link_hold
build_test test_app_navigation_state -- -I"$TASK_TMP" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_app_navigation_state.cpp" "$TEST_ROOT/source/library/browser_view_utils.cpp"
