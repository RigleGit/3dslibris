#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
build_test test_reading_stats -- -I"$ROOT/include" "$ROOT/tests/test_reading_stats.cpp" "$ROOT/source/stats/reading_stats.cpp" "$ROOT/source/settings/prefs_file_utils.cpp"
