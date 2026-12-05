set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_epub_relayout_memo \
  "$TEST_ROOT/tests/test_epub_relayout_memo.cpp"
