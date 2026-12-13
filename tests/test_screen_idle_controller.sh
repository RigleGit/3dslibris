#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

"${CXX:-c++}" -std=c++11 ${CXXFLAGS:-} \
  -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_screen_idle_controller.cpp" \
  "$TEST_ROOT/source/app/screen_idle_controller.cpp" \
  -o "$TEST_OUTDIR/test_screen_idle_controller"
"$TEST_OUTDIR/test_screen_idle_controller"
