#!/bin/bash
set -eu

ROOT="$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)"
COVERAGE_ROOT="${ROOT}/build/coverage-host"
TMP_ROOT="${COVERAGE_ROOT}/tmp"
PROFILE_DIR="${COVERAGE_ROOT}/profiles"
REPORT_DIR="${COVERAGE_ROOT}/report"
SUMMARY_TXT="${REPORT_DIR}/llvm-cov-report.txt"
SUMMARY_JSON="${REPORT_DIR}/llvm-cov-summary.json"
PROFDATA="${REPORT_DIR}/host-tests.profdata"
DIAGNOSTICS="${REPORT_DIR}/llvm-cov-diagnostics.txt"

# Rebuild objects and fixtures so removed tests and old flags cannot skew coverage.
rm -rf "$TMP_ROOT" "$PROFILE_DIR"
mkdir -p "$TMP_ROOT" "$PROFILE_DIR" "$REPORT_DIR"
rm -f "$PROFILE_DIR"/*.profraw "$PROFDATA" "$SUMMARY_TXT" "$SUMMARY_JSON"

if command -v xcrun >/dev/null 2>&1; then
  CC_BIN="$(xcrun --find clang)"
  CXX_BIN="$(xcrun --find clang++)"
  LLVM_COV_BIN="$(xcrun --find llvm-cov)"
  LLVM_PROFDATA_BIN="$(xcrun --find llvm-profdata)"
  SDKROOT_BIN="$(xcrun --show-sdk-path)"
  export SDKROOT="$SDKROOT_BIN"
else
  CC_BIN="${CC:-cc}"
  CXX_BIN="${CXX:-c++}"
  LLVM_COV_BIN="${LLVM_COV:-llvm-cov}"
  LLVM_PROFDATA_BIN="${LLVM_PROFDATA:-llvm-profdata}"
  SDKROOT_BIN=""
fi

export TMPDIR="$TMP_ROOT"
export CC="$CC_BIN"
export CXX="$CXX_BIN"
SYSROOT_FLAGS=""
if [ -n "$SDKROOT_BIN" ]; then
  SYSROOT_FLAGS="-isysroot $SDKROOT_BIN"
fi
export CFLAGS="${CFLAGS:-} $SYSROOT_FLAGS -O0 -fprofile-instr-generate -fcoverage-mapping"
export CXXFLAGS="${CXXFLAGS:-} $SYSROOT_FLAGS -O0 -fprofile-instr-generate -fcoverage-mapping"
export LDFLAGS="${LDFLAGS:-} -fprofile-instr-generate -fcoverage-mapping"
export DSLIBRIS_COVERAGE_DIR="$PROFILE_DIR"

cd "$ROOT/tests"
# Retain the isolated suite outputs until llvm-cov has read their binaries.
DSLIBRIS_TEST_KEEP_OUTPUT=1 ./run_all_tests.sh

python3 "$ROOT/scripts/merge_host_coverage.py" "$PROFILE_DIR" "$REPORT_DIR" \
  "$LLVM_PROFDATA_BIN" "$LLVM_COV_BIN"

cat "$DIAGNOSTICS" >&2

python3 "$ROOT/scripts/summarize_host_coverage.py" "$ROOT" "$SUMMARY_JSON" \
  "$REPORT_DIR/app-coverage.md" "" "$DIAGNOSTICS"

echo "Coverage report written to:"
echo "  $SUMMARY_TXT"
echo "  $SUMMARY_JSON"
