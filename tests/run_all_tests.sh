#!/bin/bash
# Run all host tests and report results
set -u

TEST_ROOT="$(CDPATH= cd -- "$(dirname "$0")" && pwd)"
TEST_TMP_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/3dslibris-host-tests.XXXXXX")" || exit 1
if [ "${DSLIBRIS_TEST_KEEP_OUTPUT:-0}" != 1 ]; then
  trap 'rm -rf "$TEST_TMP_ROOT"' EXIT
fi
trap 'exit 130' INT
trap 'exit 143' TERM
export TMPDIR="$TEST_TMP_ROOT"
# Nested runner tests use the same immutable system headers for this run.
export DSLIBRIS_HOST_NAMESPACE_DIR="${DSLIBRIS_HOST_NAMESPACE_DIR:-$TEST_TMP_ROOT/host-namespaces}"
python3 "$TEST_ROOT/run_all_tests.py" "$@"
