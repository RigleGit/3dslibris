#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

build_test test_notice_popup -DDSLIBRIS_STUB_KEYS -I"$TEST_ROOT/tests/stubs" \
  "$TEST_ROOT/tests/test_notice_popup.cpp" \
  "$TEST_ROOT/source/ui/notice_popup.cpp"
