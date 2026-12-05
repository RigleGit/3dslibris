set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_sfnt_advance \
  "$TEST_ROOT/tests/test_sfnt_advance.cpp"
