#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
build_test test_cache_file_utils -- -I"$ROOT/include" "$ROOT/tests/test_cache_file_utils.cpp"
