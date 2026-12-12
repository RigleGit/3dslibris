#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

# Stubs must precede include/ so ui/text.h resolves to the Text stub.
"${CXX:-c++}" -std=c++11 ${CXXFLAGS:-} -DDSLIBRIS_STUB_KEYS \
  -I"$TEST_ROOT/tests/stubs" -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_notice_popup.cpp" \
  "$TEST_ROOT/source/ui/notice_popup.cpp" \
  -o "$TEST_OUTDIR/test_notice_popup"
"$TEST_OUTDIR/test_notice_popup"
