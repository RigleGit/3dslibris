#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
build_test test_glyph_blend_utils "$TEST_ROOT/tests/test_glyph_blend_utils.cpp" "$TEST_ROOT/source/shared/glyph_blend_utils.cpp"
