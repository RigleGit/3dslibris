#!/usr/bin/env bash
# The reading position and bookmarks across layouts: real preference XML, real
# relayout capture and real ReaderController opening, over fake books.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
source "$ROOT/tests/test_build.sh"
TASK_TMP="$(mktemp -d)"
trap 'rm -rf "$TASK_TMP"' EXIT
extract() {
  python3 "$ROOT/tests/extract_test_function.py" "$ROOT/source/$1" "$2" >> "$TASK_TMP/$3.inc"
}
extract settings/prefs.cpp 'static void ApplyParagraphPreferences(' prefs_read
extract settings/prefs.cpp 'static void ApplySavedOverrides(' prefs_read
extract app/app_accessors.cpp 'void App::SetColorMode(' prefs_read
extract settings/prefs.cpp 'static SavedBookState CaptureSavedState(' prefs_read
printf '%s\n' 'namespace xml { namespace prefs {' >> "$TASK_TMP/prefs_read.inc"
for signature in 'static bool MatchesBookFilename(' 'void start(' 'void end('; do
  extract settings/prefs.cpp "$signature" prefs_read
done
printf '%s\n' '} }' >> "$TASK_TMP/prefs_read.inc"
for signature in 'static std::string XmlEscapeAttr(' 'static void Appendf(' 'static bool MoveAside(' \
    'Prefs::Prefs(' 'Prefs::~Prefs()' 'void Prefs::ResetSettings()' 'void Prefs::Init()' 'int Prefs::Read()' \
    'void Prefs::ClearPendingCurrentBookRestore()' 'void Prefs::SetPendingCurrentBookRestore(' \
    'void Prefs::AddPendingCurrentBookBookmark(' 'void Prefs::EndPendingCurrentBookRestoreEntry()' \
    'bool Prefs::ApplyPendingCurrentBookRestore()' 'void Prefs::RememberSavedBookState(' \
    'void Prefs::BeginSavedBookBookmarks(' 'void Prefs::RememberSavedBookBookmark(' \
    'void Prefs::EndSavedBookBookmarks()' \
    'void Prefs::ApplySavedBookState(' 'int Prefs::Write()' 'void Prefs::RequestWrite()'; do
  extract settings/prefs.cpp "$signature" prefs
done
python3 - "$ROOT/source/reader/app_book_internal.cpp" > "$TASK_TMP/reader.inc" <<'PY'
import pathlib, sys
source = pathlib.Path(sys.argv[1]).read_text()
start = source.index('namespace reader_internal {') + len('namespace reader_internal {')
end = source.index('const char *SafeBookName(', start)
print('namespace reader_internal {' + source[start:end] + '}')
PY
printf '%s\n' 'namespace reader_internal {' >> "$TASK_TMP/reader.inc"
for signature in 'std::list<int> CopyBookmarksAsInts(' 'void ApplyRemappedBookmarks(' 'bool ReuseParsedBook(' \
    'OpenBookRelayoutState CaptureRelayoutState(' 'void ResetOpeningState(' 'void DetachCurrentBookForSwitch(' \
    'u8 OpenSelectedBook(' 'void CloseFailedOpenBook(' 'void BackToLibrary(' 'void AbandonOpen('; do
  extract reader/app_book_internal.cpp "$signature" reader
done
printf '%s\n' '}' 'using namespace reader_internal;' >> "$TASK_TMP/reader.inc"
if grep -q '^static void CommitLayoutPageCount(' "$ROOT/source/reader/app_book_open.cpp"; then
  extract reader/app_book_open.cpp 'static void CommitLayoutPageCount(' reader
fi
for signature in 'u8 ReaderController::FailOpen(' 'u8 ReaderController::OpenBook()'; do
  extract reader/app_book_open.cpp "$signature" reader
done
for signature in 'void ReaderController::TryPersistProgress(' 'void ReaderController::ResetProgressAutosave(' \
    'bool ReaderController::HasUnsavedPosition(' \
    'bool ReaderController::AdvanceCachePreparation('; do
  extract reader/app_book.cpp "$signature" reader
done
for signature in 'static bool CanOpenBookIndexInCurrentContext(' 'static bool CanOpenSelectedBookIndex(' \
    'static bool CurrentBookSupportsReadingDirection(' 'static bool CurrentBookCanGoToPage(' \
    'void SettingsController::PrefsHandlePress('; do
  extract settings/app_prefs.cpp "$signature" settings_row
done
extract app/app_views.cpp 'void App::ReturnFromPrefs(' reader
for signature in 'void App::ReopenAndRepeatSettingsRow(' 'void App::RepeatSettingsRow('; do
  if grep -q "^$signature" "$ROOT/source/app/app_views.cpp"; then
    extract app/app_views.cpp "$signature" reader
  fi
done
export POSITION_TEST_DIR="$TASK_TMP"
build_test test_reading_position --expat -- -I"$TASK_TMP" -I"$ROOT/tests/stubs" -I"$ROOT/include" \
  "$ROOT/tests/test_reading_position.cpp" "$ROOT/source/book/layout_reflow.cpp" \
  "$ROOT/source/settings/prefs_action_utils.cpp" "$ROOT/source/settings/prefs_file_utils.cpp" "$ROOT/source/settings/prefs_book_state.cpp" \
  "$ROOT/source/settings/font_config_utils.cpp" "$ROOT/source/settings/prefs_style_value_utils.cpp" \
  "$ROOT/source/shared/hyphenation.cpp" "$ROOT/source/settings/screen_idle_prefs_utils.cpp" \
  "$ROOT/source/library/browser_view_utils.cpp" "$ROOT/source/shared/utf8_utils.cpp" \
  "$ROOT/source/formats/common/xml_parse_utils.cpp" "$ROOT/tests/stubs/minizip_unzip_stubs.cpp"
