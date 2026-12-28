#!/usr/bin/env bash
# Needs the real text renderer: built like the layout fingerprint tool.
set -eu
if ! command -v pkg-config >/dev/null || ! pkg-config --exists freetype2; then
  echo "SKIP: native FreeType development files unavailable"
  exit 77
fi
HERE="$(cd "$(dirname "$0")" && pwd)"
LAYOUT_TOOL="$HERE/test_markdown_styles.cpp" LAYOUT_TEST=1 \
  "$HERE/layout_fingerprint.sh"
