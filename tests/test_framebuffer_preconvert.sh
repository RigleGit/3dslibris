set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_framebuffer_preconvert \
  "$TEST_ROOT/tests/test_framebuffer_preconvert.cpp"
