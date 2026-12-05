set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_hyphenation \
  "$TEST_ROOT/tests/test_hyphenation.cpp" \
  "$TEST_ROOT/source/shared/hyphenation.cpp"
