#!/usr/bin/env bash
# Shows which pages change between a commit and this tree.
# Usage: layout_compare.sh [COMMIT]   (default: HEAD, against uncommitted work)
# Exit: 0 identical, 1 pages differ, 2 not valid, 3 the reopen check failed.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir "$WORK/tree"
git -C "$HERE/.." archive "${1:-HEAD}" 2>/dev/null | tar -x -C "$WORK/tree"
"$HERE/layout_fingerprint.sh" "$WORK/tree" > "$WORK/before" &
before=$!
"$HERE/layout_fingerprint.sh" > "$WORK/after"
wait "$before"
if grep -h '^tool failed on ' "$WORK/before" "$WORK/after"; then
  echo "a book could not be laid out: comparison not valid" >&2
  exit 2
fi
echo "pages compared: $(grep -c ' tokens=' "$WORK/after")"
for side in before after; do
  grep -v '^REOPEN DIFFERS ' "$WORK/$side" > "$WORK/$side.pages" || true
done
status=0
if cmp -s "$WORK/before.pages" "$WORK/after.pages"; then
  echo "IDENTICAL"
else
  diff "$WORK/before.pages" "$WORK/after.pages" | grep '^[<>]' > "$WORK/diff" || true
  echo "books that changed:"
  awk '{print $2}' "$WORK/diff" | sort | uniq -c
  echo "first changes:"
  head -"${LAYOUT_LINES:-12}" "$WORK/diff"
  status=1
fi
if grep '^REOPEN DIFFERS ' "$WORK/after"; then
  echo "FAIL: a book does not reopen with the pages of its first opening" >&2
  status=3
fi
exit $status
