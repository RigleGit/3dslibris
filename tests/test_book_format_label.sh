#!/usr/bin/env bash
set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_book_format_label \
  "$TEST_ROOT/tests/test_book_format_label.cpp" \
  "$TEST_ROOT/source/shared/app_flow_utils.cpp"
