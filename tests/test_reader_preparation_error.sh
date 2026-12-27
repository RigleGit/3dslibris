#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/reader/app_book.cpp" 'bool ReaderController::AdvanceCachePreparation(' > "$TASK_TMP/preparation_error_owner.inc"
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/reader/app_book_internal.cpp" 'void BackToLibrary(' > "$TASK_TMP/back_to_library.inc"
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/reader/app_book_internal.cpp" 'void AbandonOpen(' > "$TASK_TMP/fail_open.inc"
python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/reader/app_book_open.cpp" 'u8 ReaderController::FailOpen(' >> "$TASK_TMP/fail_open.inc"
build_test test_reader_preparation_error -- -I"$TASK_TMP" -I"$ROOT/include" "$ROOT/tests/test_reader_preparation_error.cpp" "$ROOT/source/book/layout_reflow.cpp"
