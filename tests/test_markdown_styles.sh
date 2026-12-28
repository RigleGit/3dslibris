#!/usr/bin/env bash
# Needs the real text renderer: built like the layout fingerprint tool.
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
LAYOUT_TOOL="$HERE/test_markdown_styles.cpp" LAYOUT_TEST=1 \
  "$HERE/layout_fingerprint.sh"
