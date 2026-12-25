#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"

expat_objs_list="$(_build_expat_objs)" || exit 1
EXPAT_OBJS=()
while IFS= read -r obj; do
  [ -n "$obj" ] && EXPAT_OBJS+=("$obj")
done <<EOFOBJS
$expat_objs_list
EOFOBJS

build_test test_docx_numbering \
  "$TEST_ROOT/tests/test_docx_numbering.cpp" \
  "$TEST_ROOT/source/formats/docx/docx_numbering.cpp" \
  ${EXPAT_OBJS[@]+"${EXPAT_OBJS[@]}"} \
  "-I$TEST_ROOT/third_party/expat"
"$TEST_OUTDIR/test_docx_numbering"
