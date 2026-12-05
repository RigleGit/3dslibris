#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

build_test test_footnote_utils \
  "$TEST_ROOT/tests/test_footnote_utils.cpp" \
  "$TEST_ROOT/source/reader/footnote_utils.cpp"
"$TEST_OUTDIR/test_footnote_utils"
