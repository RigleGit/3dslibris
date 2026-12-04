#!/usr/bin/env python3
"""Azahar check of MOBI/AZW3 chapter pages and inline links on the debug 3dsx.

Usage (project root):
  AZ=/path/to/azahar-mcp
  $AZ/.venv/bin/python tests/azahar/mobi_links_regression.py \
      --mcp-repo $AZ --rom 3dslibris-debug.3dsx --output <NEW_DIR>

Books (each opened in its own emulator process on a fresh copied SDMC):
  midpara  generated MOBI7 whose second chapter opens inside a multi-page
           paragraph: chapter pages must match the page that holds the text
  links    generated MOBI7 with a forward and a back <a filepos> link
  azw3     calibre KF8 fixture: chapters, then the chapter-one link to the
           "Section Marker" heading of chapter two
  old      the MOBI7 conversion of the same book
Every book is then reopened in a NEW process on a copy of the first SDMC: the
page cache serves it and the links must still be there and still work.

Verdicts come from live memory (Book.position / chapters / pages and the link
focus state resolved from the matching ELF's DWARF), never from app output.
Focus is entered with a Y hold and the link is followed with A.
"""
import argparse
import asyncio
import json
import shutil
import subprocess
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
KF8 = ROOT / "tests" / "fixtures" / "kf8"
TEXT_LINK_START = 0x110005


def generated_books(tmp):
    """midpara.mobi and links.mobi from the host-test generator."""
    out = Path(tmp) / "mobi"
    subprocess.check_call([sys.executable, str(ROOT / "tests/fixtures/generate_mobi_reading.py"), str(out)])
    return {"midpara": out / "midpara.mobi", "links": out / "links.mobi",
            "azw3": KF8 / "kf8-book.azw3", "old": KF8 / "kf8-book-old.mobi"}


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


def page_text(tokens):
    return "".join(chr(c) for c, _ in lib.decode_page(tokens) if c is not None)


async def read_pages(run):
    """Every page's tokens, each made resident by visiting it."""
    n = await run.pagecount()
    book = await run.book()
    tokens = []
    for i in range(n):
        await run.goto(i)
        await asyncio.sleep(0.25)
        tokens.append(await run.m.page_at(book, i))
    return tokens


def first_page(texts, needle):
    return next((i for i, t in enumerate(texts) if needle in t), -1)


async def follow_link(run, chk, label, from_page, to_page):
    """Hold Y on `from_page` until link focus is on, A follows it."""
    await run.goto(from_page)
    await asyncio.sleep(0.5)
    await run.inject("Y", 1500)
    await run.idle(800)
    active, idx = await run.focus()
    chk.ok(f"{label}: Y hold enters link focus on page {from_page}", active, (active, idx))
    await run.shot(f"{label}-focus")
    await run.idle(1500)  # the hold has expired; focus stays
    await run.p.press("A")
    await asyncio.sleep(1.0)
    pos = await run.pos()
    active, _ = await run.focus()
    chk.ok(f"{label}: A follows the link to page {to_page}", pos == to_page, (pos, to_page))
    chk.ok(f"{label}: focus left after following", not active)
    await run.shot(f"{label}-target")


async def check_book(kind, run, chk, rec, warm):
    tag = ("warm-" if warm else "") + kind
    book = await run.book()
    tokens = await read_pages(run)
    texts = [page_text(t) for t in tokens]
    chapters = await run.m.chapters(book)
    rec[tag] = {"pages": len(tokens), "chapters": chapters,
                "link_pages": [i for i, t in enumerate(tokens) if TEXT_LINK_START in t]}
    chk.ok(f"{tag}: opened with several pages", len(tokens) >= 4, len(tokens))
    if kind == "midpara":
        marker = first_page(texts, "MIDCHAPTER")
        first = first_page(texts, "ALPHA0001")
        chk.ok(f"{tag}: four chapters", len(chapters) == 4, chapters)
        if len(chapters) == 4:
            chk.ok(f"{tag}: chapter two on the page of its text (page {marker})",
                   chapters[1]["page"] in (marker, marker - 1), (chapters[1]["page"], marker))
            chk.ok(f"{tag}: chapter one on the page of its text (page {first})",
                   chapters[0]["page"] in (first, first - 1), (chapters[0]["page"], first))
        return
    if kind in ("azw3", "old"):
        titles = [c["title"] for c in chapters]
        chk.ok(f"{tag}: chapters from the TOC", titles == ["Chapter One", "Chapter Two", "Chapter Three"], titles)
        for k, c in enumerate(chapters):
            chk.ok(f"{tag}: chapter {k + 1} heading on its page", c["title"] in texts[c["page"]], c)
        from_page = first_page(texts, "marker")
        to_page = first_page(texts, "Section Marker")
        chk.ok(f"{tag}: the link text sits on a page with a link token",
               from_page in rec[tag]["link_pages"], (from_page, rec[tag]["link_pages"]))
        await follow_link(run, chk, tag, from_page, to_page)
        return
    # links.mobi
    note = first_page(texts, "SEENOTE")
    target = first_page(texts, "NOTETARGET")
    back = first_page(texts, "BACKTOSTART")
    chk.ok(f"{tag}: both link pages hold a link token",
           note in rec[tag]["link_pages"] and back in rec[tag]["link_pages"], rec[tag]["link_pages"])
    await follow_link(run, chk, tag + "-forward", note, target)
    await follow_link(run, chk, tag + "-back", back, 0)


async def scenario(session, rom, out, chk, rec, kind, path):
    sdmc = Path(tempfile.mkdtemp(prefix=f"mobi-links-{kind}-"))
    stage(sdmc, path)
    kept = Path(tempfile.mkdtemp(prefix=f"mobi-links-{kind}-cold-"))
    run = rir.Run(session, rom, out, kind)
    try:
        launch = await run.start(sdmc)
        await run.open_book()
        await check_book(kind, run, chk, rec, False)
        # the sandbox goes at stop: keep it for the new-process pass
        shutil.copytree(launch["sdmc_dir"], kept, dirs_exist_ok=True)
    finally:
        rec[f"{kind}_stop"] = await run.stop()
    cache = list((kept / BASE / "cache").rglob("*.mpc"))
    chk.ok(f"{kind}: page cache (.mpc) written by the first process", bool(cache), [str(c) for c in cache])
    before = {str(c): (c.stat().st_size, c.stat().st_mtime_ns) for c in cache}
    run2 = rir.Run(session, rom, out, "warm-" + kind)
    try:
        await run2.start(kept)
        await run2.open_book()
        await check_book(kind, run2, chk, rec, True)
        after = {str(c): (c.stat().st_size, c.stat().st_mtime_ns)
                 for c in (kept / BASE / "cache").rglob("*.mpc")}
        chk.ok(f"{kind}: the second process served the cache without rewriting it", before == after, (before, after))
    finally:
        rec[f"warm-{kind}_stop"] = await run2.stop()
    if kind != "midpara":
        a, b = rec[kind], rec["warm-" + kind]
        chk.ok(f"{kind}: links and chapters identical after reopening in a new process",
               a["link_pages"] == b["link_pages"] and a["chapters"] == b["chapters"] and a["pages"] == b["pages"])


async def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mcp-repo", type=Path, required=True)
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--books", nargs="+", default=["midpara", "links", "azw3", "old"])
    a = ap.parse_args()
    a.output = a.output.resolve()
    a.rom = a.rom.resolve()
    a.output.mkdir(parents=True, exist_ok=False)
    chk, rec = rir.Check(), {"rom": str(a.rom)}
    books = generated_books(tempfile.mkdtemp(prefix="mobi-links-gen-"))
    params = StdioServerParameters(command=sys.executable, args=["-m", "azahar_mcp.server"],
                                   cwd=str(a.mcp_repo.resolve()))
    with (a.output / "mcp-server.log").open("w") as err:
        async with stdio_client(params, errlog=err) as (rd, wr):
            async with ClientSession(rd, wr) as sess:
                await sess.initialize()
                for kind in a.books:
                    print(f"== {kind}", flush=True)
                    try:
                        await scenario(sess, a.rom, a.output, chk, rec, kind, books[kind])
                    except Exception as e:
                        import traceback
                        traceback.print_exc()
                        chk.ok(f"{kind} ran to completion", False, repr(e))
    rec["checks"] = chk.items
    (a.output / "result.json").write_text(json.dumps(rec, indent=1, default=str))
    print(f"\n{len(chk.items) - len(chk.failed)}/{len(chk.items)} checks passed; evidence {a.output}")
    return 1 if chk.failed else 0


if __name__ == "__main__":
    sys.exit(asyncio.run(main()))
