#!/usr/bin/env python3
"""Azahar check of real Kindle books (KF8/AZW3/AZW) on the debug 3dsx.

Usage (project root):
  AZ=/path/to/azahar-mcp
  $AZ/.venv/bin/python tests/azahar/real_books_regression.py \
      --mcp-repo $AZ --rom 3dslibris-debug.3dsx --output <NEW_DIR> \
      --book /abs/path/book.azw3 [--book ...] [--old3ds-book /abs/path/book.azw] \\
      [--host-dir DIR]

The books are real, copyrighted files supplied by the caller: they are copied
into a throw-away SDMC and never written anywhere in the repository. Verdicts
come from live memory (Book.position/pages/chapters resolved from the ELF's
DWARF), the archived app log and the emulator, not from the app's own report.

Per book, one emulator process runs: library (cover job, listing), open,
forward and backward page turns, chapter menu jumps to several chapters (the
landing page must hold the heading), an inline link followed from the page of
the table of contents. A second NEW process reopens it from the page cache
and compares chapters and pages. --old3ds-book additionally opens a book with
is_new_3ds=False.
"""
import argparse
import asyncio
import json
import re
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import kf8_regression  # noqa: E402,F401  (patches Session.raw to read in 4 KiB pieces)
import reader_input_regression as rir  # noqa: E402
import changes_lib as lib  # noqa: E402
from mcp import ClientSession  # noqa: E402
from mcp.client.stdio import StdioServerParameters, stdio_client  # noqa: E402

ROOT = rir.ROOT
BASE = rir.BASE
TEXT_LINK_START = 0x110005


def stage(dest, book_path):
    app = Path(dest) / BASE
    (app / "book").mkdir(parents=True)
    shutil.copytree(ROOT / "sdmc" / BASE / "font", app / "font")
    (app / "3dslibris.xml").write_text(
        '<?xml version="1.0"?><dslibris><screen colorMode="0" flip="0" landscape="0"/>'
        '<font size="12"/><paragraph indent="0" spacing="0"/>'
        '<option swapshoulder="0" time24h="1" showTimeRemaining="0" browserView="gallery" '
        'fixedLayoutRtl="0" fixedLayoutWideTopScreen="0" circlePadPageTurn="0" librarySortMode="0" '
        'disableEbookImages="0" />'
        '<books path="sdmc:/3ds/3dslibris/book" reopen="0"/></dslibris>', encoding="utf-8")
    shutil.copy(book_path, app / "book" / Path(book_path).name)
    return Path(dest)


class RealRun(rir.Run):
    def __init__(self, session, rom, outdir, label, new_3ds=True):
        super().__init__(session, rom, outdir, label)
        self.new_3ds = new_3ds

    async def start(self, sdmc):
        r = await self.p.call("azahar_launch", rom_path=str(self.rom), source_sdmc=str(sdmc),
                              sdmc_mode="copy", is_new_3ds=self.new_3ds,
                              app_logs={"app_log": f"{BASE}/3dslibris.log"},
                              log_archive_dir=str(self.out / f"logs-{self.label}"))
        if not r["has_elf"] or not r["has_mailbox"]:
            raise RuntimeError("ELF/mailbox unavailable")
        self.pid = r.get("pid")
        await self.p.mode(1)
        return r

    async def open_book(self):
        await self.p.press("A")
        await self.p.mode(0, timeout=180)
        await asyncio.sleep(2.0)


def page_text(tokens):
    return "".join(chr(c) for c, _ in lib.decode_page(tokens) if c is not None)


def norm(text):
    return re.sub(r"\s+", " ", text)


def archived_log(out, label):
    found = sorted(Path(out).glob(f"logs-{label}/**/3dslibris.log"))
    return found[-1].read_text(errors="replace") if found else ""


async def open_chapter_menu(run):
    """Settings -> Index (chapter menu), as in the KF8 runner (mode 9)."""
    for attempt in range(3):
        await asyncio.sleep(2)
        await run.p.press("SELECT")
        try:
            await run.p.mode(2, timeout=8)
            break
        except TimeoutError:
            if attempt == 2:
                raise
    await run.p.press("L", 12)
    for presses in (14, 13, 15):
        await run.p.press("L", 30)
        await run.p.press("R", presses)
        await run.p.press("A")
        await asyncio.sleep(1.0)
        status = await run.p.call("azahar_status")
        mode = status["mailbox"]["user"][0]
        if mode == 9:
            return True
        if mode == 0:
            await run.p.press("SELECT")
            await run.p.mode(2)
    return False


async def jump_to_chapter(run, chk, tag, chapters, k):
    """Open the chapter menu from page 0 and jump to entry k (DOWN k, A)."""
    await run.goto(0)
    if not await open_chapter_menu(run):
        chk.ok(f"{tag}: chapter menu opens", False)
        return None
    for _ in range(k):
        await run.p.press("DOWN")
        await asyncio.sleep(0.15)
    await asyncio.sleep(0.4)
    await run.p.press("A")
    await run.p.mode(0, timeout=60)
    await asyncio.sleep(1.2)
    pos = await run.pos()
    book = await run.book()
    text = norm(page_text(await run.m.page_at(book, pos)))
    title = norm(chapters[k]["title"])
    ok_pos = pos == chapters[k]["page"]
    ok_head = title[:18] in text or title[:18] in norm(page_text(await run.m.page_at(book, pos + 1)))
    chk.ok(f"{tag}: menu entry {k} '{chapters[k]['title'][:40]}' lands on page {chapters[k]['page']}",
           ok_pos, (pos, chapters[k]["page"]))
    chk.ok(f"{tag}: landing page shows the heading of entry {k}", ok_head, text[:80])
    return pos


HOST_REF = {}  # book file name -> (first link target page, pages) from the host driver


def host_reference(host_dir, name):
    """First link target and page count from a host-driver output file
    (<name>-safe.out): the same book through the host parser."""
    out = Path(host_dir) / f"{name}-safe.out"
    if not out.exists():
        return None
    text = out.read_text(errors="replace")
    link = re.search(r"href\[1\]=\S+ -> page (\d+)", text)
    pages = re.search(r" pages=(\d+) ", text)
    return (int(link[1]), int(pages[1])) if link and pages else None


async def follow_first_link(run, chk, tag, chapters, link_pages, ref=None):
    """Y hold -> link focus on the first page that has a link, A follows it."""
    if not link_pages:
        chk.ok(f"{tag}: the book has link tokens on the probed pages", False)
        return
    src = link_pages[0]
    await run.goto(src)
    await asyncio.sleep(0.5)
    await run.inject("Y", 1500)
    await run.idle(800)
    active, idx = await run.focus()
    chk.ok(f"{tag}: Y hold enters link focus on page {src}", active, (active, idx))
    await run.shot(f"{tag}-link-focus")
    await run.idle(1500)
    await run.p.press("A")
    await asyncio.sleep(1.5)
    pos = await run.pos()
    active, _ = await run.focus()
    pages = {c["page"] for c in chapters}
    chk.ok(f"{tag}: A follows the link to a different page ({src} -> {pos})", pos != src, (src, pos))
    if ref:
        count = await run.pagecount()
        want = ref[0] / ref[1]
        chk.ok(f"{tag}: the link lands where the host parser puts it ({pos}/{count} vs {ref[0]}/{ref[1]})",
               abs(pos / count - want) <= 0.03, (pos / count, want))
    else:
        chk.ok(f"{tag}: the link target is a chapter start (+-1)",
               any(abs(pos - p) <= 1 for p in pages), (pos, sorted(pages)[:12]))
    chk.ok(f"{tag}: focus left after following", not active)
    await run.shot(f"{tag}-link-target")
    return pos


async def check_book(kind, run, chk, rec, warm, out):
    tag = ("warm-" if warm else "") + kind
    book = await run.book()
    count = await run.pagecount()
    chapters = await run.m.chapters(book)
    title = await run.m.string(book + run.t.at("Book", "title"))
    rec[tag] = {"pages": count, "chapters": chapters, "title": title}
    chk.ok(f"{tag}: opened with many pages ({count}) and chapters ({len(chapters)})",
           count >= 20 and len(chapters) >= 3, (count, len(chapters), title))
    chk.ok(f"{tag}: chapter pages inside the book", all(0 <= c["page"] < count for c in chapters))
    # Page turns: forward and back through many pages, one at a time.
    await run.goto(0)
    await asyncio.sleep(0.5)
    seen = []
    steps = 60
    bad = []
    for i in range(steps):
        before = await run.pos()
        await run.p.press("R")
        await asyncio.sleep(0.12)
        after = await run.pos()
        if after != before + 1:
            bad.append((i, before, after))
        if i % 10 == 9:
            seen.append(after)
    chk.ok(f"{tag}: {steps} single R presses advance one page each", not bad, bad[:5])
    for i in range(steps):
        before = await run.pos()
        await run.p.press("L")
        await asyncio.sleep(0.12)
        after = await run.pos()
        if after != before - 1:
            bad.append((i, before, after))
    chk.ok(f"{tag}: {steps} single L presses return to page 0", not bad and await run.pos() == 0, (bad[:5], await run.pos()))
    # Text of a page deep in the book is real text.
    mid = count // 2
    await run.goto(mid)
    await asyncio.sleep(0.6)
    text = norm(page_text(await run.m.page_at(book, mid)))
    printable = sum(1 for ch in text if ch.isprintable())
    chk.ok(f"{tag}: page {mid} text is readable ({len(text)} chars)",
           len(text) > 80 and printable == len(text) and "kindle:" not in text and "<" not in text, text[:100])
    rec[tag]["mid_text"] = text[:300]
    await run.shot(f"{tag}-mid")
    # Link pages: scan the first pages only (making each one resident).
    link_pages = []
    for p in range(0, min(count, 14)):
        await run.goto(p)
        await asyncio.sleep(0.2)
        if TEXT_LINK_START in await run.m.page_at(book, p):
            link_pages.append(p)
    rec[tag]["link_pages"] = link_pages
    # Chapter menu jumps: first, a middle one and the last one.
    picks = sorted({1, len(chapters) // 2, len(chapters) - 1})
    picks = [k for k in picks if 0 <= k < len(chapters)]
    for k in picks:
        await jump_to_chapter(run, chk, tag, chapters, k)
    if warm:
        return
    await follow_first_link(run, chk, tag, chapters, link_pages, HOST_REF.get(tag))


async def scenario(session, rom, out, chk, rec, kind, path):
    sdmc = Path(tempfile.mkdtemp(prefix=f"real-{kind}-"))
    stage(sdmc, path)
    kept = Path(tempfile.mkdtemp(prefix=f"real-{kind}-cold-"))
    run = RealRun(session, rom, out, kind)
    try:
        launch = await run.start(sdmc)
        await asyncio.sleep(30)  # metadata and cover jobs
        rec[f"{kind}_library"] = await run.shot(f"{kind}-library")
        await run.open_book()
        await check_book(kind, run, chk, rec, False, out)
        shutil.copytree(launch["sdmc_dir"], kept, dirs_exist_ok=True)
    finally:
        rec[f"{kind}_stop"] = await run.stop()
    log = archived_log(out, kind)
    name = Path(path).name
    flat = log.replace("\n", " ")
    chk.ok(f"{kind}: cover job succeeded in the library", "job=cover rc=0" in flat, name)
    cache = list((kept / BASE / "cache").rglob("*.mpc"))
    chk.ok(f"{kind}: page cache (.mpc) written", bool(cache), [str(c.name) for c in cache])
    before = {str(c): (c.stat().st_size, c.stat().st_mtime_ns) for c in cache}
    run2 = RealRun(session, rom, out, "warm-" + kind)
    try:
        await run2.start(kept)
        await asyncio.sleep(3)
        await run2.open_book()
        await check_book(kind, run2, chk, rec, True, out)
        after = {str(c): (c.stat().st_size, c.stat().st_mtime_ns)
                 for c in (kept / BASE / "cache").rglob("*.mpc")}
        chk.ok(f"{kind}: the new process served the page cache without rewriting it", before == after)
    finally:
        rec[f"warm-{kind}_stop"] = await run2.stop()
    a, b = rec[kind], rec["warm-" + kind]
    chk.ok(f"{kind}: pages, chapters and title identical after a new process",
           a["pages"] == b["pages"] and a["chapters"] == b["chapters"] and a["title"] == b["title"],
           (a["pages"], b["pages"]))


async def scenario_old3ds(session, rom, out, chk, rec, path):
    kind = "old3ds-" + Path(path).stem
    sdmc = Path(tempfile.mkdtemp(prefix="real-old3ds-"))
    stage(sdmc, path)
    run = RealRun(session, rom, out, kind, new_3ds=False)
    try:
        await run.start(sdmc)
        await asyncio.sleep(20)
        rec[f"{kind}_library"] = await run.shot(f"{kind}-library")
        await run.open_book()
        book = await run.book()
        count = await run.pagecount()
        chapters = await run.m.chapters(book)
        rec[kind] = {"pages": count, "chapters": len(chapters)}
        chk.ok(f"{kind}: opens with is_new_3ds=False ({count} pages, {len(chapters)} chapters)",
               count >= 20 and len(chapters) >= 3)
        for i in range(10):
            await run.p.press("R")
            await asyncio.sleep(0.15)
        chk.ok(f"{kind}: ten page turns", await run.pos() == 10, await run.pos())
        if len(chapters) > 2:
            await jump_to_chapter(run, chk, kind, chapters, len(chapters) // 2)
    finally:
        rec[f"{kind}_stop"] = await run.stop()
    log = archived_log(out, kind)
    rec[kind]["peak_lines"] = [l for l in log.splitlines() if "peak" in l.lower() or "mem" in l.lower()][-10:]


async def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mcp-repo", type=Path, required=True)
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--book", type=Path, action="append", default=[])
    ap.add_argument("--host-dir", type=Path, help="folder with <book>-safe.out files of the host driver")
    ap.add_argument("--old3ds-book", type=Path, action="append", default=[])
    a = ap.parse_args()
    a.output = a.output.resolve()
    a.rom = a.rom.resolve()
    a.output.mkdir(parents=True, exist_ok=False)
    chk, rec = rir.Check(), {"rom": str(a.rom)}
    if a.host_dir:
        for book in a.book:
            ref = host_reference(a.host_dir, book.name)
            if ref:
                HOST_REF[book.stem] = ref
    params = StdioServerParameters(command=sys.executable, args=["-m", "azahar_mcp.server"],
                                   cwd=str(a.mcp_repo.resolve()))
    with (a.output / "mcp-server.log").open("w") as err:
        async with stdio_client(params, errlog=err) as (rd, wr):
            async with ClientSession(rd, wr) as sess:
                await sess.initialize()
                for book in a.book:
                    kind = book.stem
                    print(f"== {kind}", flush=True)
                    try:
                        await scenario(sess, a.rom, a.output, chk, rec, kind, book.resolve())
                    except Exception as e:
                        import traceback
                        traceback.print_exc()
                        chk.ok(f"{kind} ran to completion", False, repr(e))
                for book in a.old3ds_book:
                    print(f"== old3ds {book.stem}", flush=True)
                    try:
                        await scenario_old3ds(sess, a.rom, a.output, chk, rec, book.resolve())
                    except Exception as e:
                        import traceback
                        traceback.print_exc()
                        chk.ok(f"old3ds {book.stem} ran to completion", False, repr(e))
    rec["checks"] = chk.items
    (a.output / "result.json").write_text(json.dumps(rec, indent=1, default=str))
    print(f"\n{len(chk.items) - len(chk.failed)}/{len(chk.items)} checks passed; evidence {a.output}")
    return 1 if chk.failed else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
