#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/app/app_views.cpp" 'static void LayoutBookInfoFooter(' > "$TASK_TMP/book_info.inc"
python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/app/app_views.cpp" 'void App::ShowBookInfoView(' >> "$TASK_TMP/book_info.inc"
python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/app/app_menu_frames.cpp" 'void App::RunBookInfoFrame(' >> "$TASK_TMP/book_info.inc"
build_test test_book_info_first_draw -- -I"$TASK_TMP" -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" "$TEST_ROOT/tests/test_book_info_first_draw.cpp" "$TEST_ROOT/source/stats/reading_stats.cpp" "$TEST_ROOT/source/settings/prefs_file_utils.cpp" "$TEST_ROOT/source/shared/text_wrap_utils.cpp" "$TEST_ROOT/source/shared/app_flow_utils.cpp"
