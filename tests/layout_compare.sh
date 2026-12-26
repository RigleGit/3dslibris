#!/usr/bin/env bash
# Shows which pages change between a commit and this tree.
# Usage: layout_compare.sh [COMMIT]   (default: HEAD, against uncommitted work)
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
if cmp -s "$WORK/before" "$WORK/after"; then
  echo "IDENTICAL"
  exit 0
fi
diff "$WORK/before" "$WORK/after" | grep '^[<>]' > "$WORK/diff" || true
echo "books that changed:"
awk '{print $2}' "$WORK/diff" | sort | uniq -c
echo "first changes:"
head -"${LAYOUT_LINES:-12}" "$WORK/diff"
exit 1
