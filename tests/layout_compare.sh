#!/usr/bin/env bash
# Shows which pages change between a commit and this tree.
# Usage: layout_compare.sh [COMMIT]   (default: HEAD, against uncommitted work)
# Exit: 0 identical, 1 pages differ, 2 not valid, 3 a cache version or reopen
# check failed.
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
  grep -v -e '^CACHE ' -e '^REOPEN DIFFERS ' "$WORK/$side" > "$WORK/$side.pages" || true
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
# Cached pages outlive the code that made them: if what a cache stores (tokens,
# chapters) changes, its version must change too. Drawing alone does not count.
python3 - "$WORK/before" "$WORK/after" <<'PY' || status=3
import re, sys

def load(path):
    versions, stored = {}, {}
    for line in open(path, errors="replace"):
        line = line.rstrip("\n")
        if line.startswith("CACHE "):
            _, fmt, version, name = line.split(" ", 3)
            versions[name] = (fmt, version)
        elif not line.startswith("REOPEN "):
            name = line.split(" size=")[0]
            stored.setdefault(name, []).append(
                re.sub(r" first=\S+ second=\S+$", "", line))
    return versions, stored

old_versions, old = load(sys.argv[1])
versions, new = load(sys.argv[2])
if not old_versions or not versions:
    sys.exit("FAIL: no page cache version could be read")
stale = {}
for name, (fmt, version) in versions.items():
    if old_versions.get(name) == (fmt, version) and old.get(name) != new.get(name):
        stale.setdefault((fmt, version), []).append(name)
for (fmt, version), names in sorted(stale.items()):
    print("FAIL: %s tokens or chapters changed but its page cache version is "
          "still %s: raise it in reflow_block_cache::Version() (%s)"
          % (fmt, version, ", ".join(sorted(names))), file=sys.stderr)
sys.exit(1 if stale else 0)
PY
exit $status
