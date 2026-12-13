#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

build_test test_screen_idle_prefs_utils \
  "$TEST_ROOT/tests/test_screen_idle_prefs_utils.cpp" \
  "$TEST_ROOT/source/settings/screen_idle_prefs_utils.cpp"
"$TEST_OUTDIR/test_screen_idle_prefs_utils"
