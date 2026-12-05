set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_font_memory_policy \
  "$TEST_ROOT/tests/test_font_memory_policy.cpp"
