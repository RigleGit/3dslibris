#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
{ echo 'namespace book_nav {'
  echo 'bool Jump(Book *, uint16_t, bool, bool = false);'
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/reader/book_page_nav.cpp" 'bool Jump('
  echo '}'; } > "$TASK_TMP/jump_owner.inc"
for signature in 'static u16 ClampPageTarget(' 'void PagedListMenu::ActivateSelected('; do
  python3 "$TEST_ROOT/tests/extract_test_function.py" "$TEST_ROOT/source/menus/paged_list_menu.cpp" "$signature" >> "$TASK_TMP/activate_owner.inc"
done
build_test test_paged_list_menu_activate -- -I"$TASK_TMP" "$TEST_ROOT/tests/test_paged_list_menu_activate.cpp"
