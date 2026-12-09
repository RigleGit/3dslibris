#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
build_test test_sd_space_policy -- -I"$ROOT/include" "$ROOT/tests/test_sd_space_policy.cpp"
