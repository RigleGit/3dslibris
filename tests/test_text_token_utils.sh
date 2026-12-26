#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
# TEXT_STYLE_* are font styles and the flags are payload bits, not tokens.
declared=$(sed -nE 's/^#define (TEXT_[A-Z0-9_]+).*/\1/p' \
  "$TEST_ROOT/include/shared/text_token_constants.h" |
  grep -vE '^TEXT_(STYLE_.*|COLOR_FLAG|IMAGE_PLAN_FLAG)$' | sort)
listed=$(sed -nE 's/^TOKEN\((TEXT_[A-Z0-9_]+),.*/\1/p' \
  "$TEST_ROOT/tests/text_token_list.inc" | sort)
if [ "$declared" != "$listed" ]; then
  echo 'FAIL: declare every token and its payload in tests/text_token_list.inc'
  diff <(echo "$declared") <(echo "$listed") || true
  exit 1
fi
build_test test_text_token_utils -- -I"$TEST_ROOT/include" \
  "$TEST_ROOT/tests/test_text_token_utils.cpp"
