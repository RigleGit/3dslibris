#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
build_test test_scoped_text_state -- -I"$TEST_ROOT/tests/stubs/scoped_text" \
  -I"$TEST_ROOT/include" "$TEST_ROOT/tests/test_scoped_text_state.cpp"
