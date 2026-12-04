#!/bin/bash
set -eu
source "$(dirname "$0")/test_build.sh"
CXXFLAGS="${CXXFLAGS:-} -I$TEST_ROOT/tests/stubs"
# Committed calibre output; copied so the test can write next to it.
KF8_TMP="$(mktemp -d)"
trap 'rm -rf "$KF8_TMP"' EXIT
cp "$TEST_ROOT"/tests/fixtures/kf8/* "$KF8_TMP"/ 2>/dev/null || true
export TEST_KF8_DIR="$KF8_TMP"
build_test test_mobi_kf8 -- \
  "$TEST_ROOT/tests/test_mobi_kf8.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_kf8.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_kf8_sniff.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_reader.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_scan.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_record_decode.cpp" \
  "$TEST_ROOT/source/formats/mobi/mobi_structured_toc_parser.cpp" \
  "$TEST_ROOT/source/shared/debug_log.cpp"
