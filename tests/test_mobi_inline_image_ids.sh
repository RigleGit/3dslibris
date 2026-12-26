#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
. ./tests/test_build.sh

build_test test_mobi_inline_image_ids \
  --expat -I"$PWD/tests/stubs" \
  tests/test_mobi_inline_image_ids.cpp \
  source/formats/mobi/mobi_safe_markup_extract.cpp \
  source/formats/mobi/mobi_position_map.cpp \
  source/formats/mobi/mobi_heading_markers.cpp \
  source/formats/common/html_entity_utils.cpp \
  source/formats/common/text_helpers.cpp \
  source/formats/common/plain_text_stream.cpp \
  source/formats/common/plain_text_perf_utils.cpp \
  source/core/parse.cpp \
  source/shared/utf8_utils.cpp \
  source/shared/debug_log.cpp \
  --stubs mobi_safe_markup_extract_deps.cpp
