set -eu
source "$(dirname "$0")/test_build.sh"
build_test test_markdown_parser \
  "$TEST_ROOT/tests/test_markdown_parser.cpp" \
  "$TEST_ROOT/source/formats/markdown/markdown_inline.cpp"
