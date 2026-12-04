#!/usr/bin/env python3
"""Azahar check of KF8/AZW3 support on the real debug 3dsx.

Scenarios (each in its own emulator process, fresh copied SDMC):
  library  an .azw3 listed with title/cover next to a combo, a MOBI7 and a DRM book
  open     the .azw3 opens; chapters from its NCX, text markers, page turns,
           chapter menu jump, an inline image page
  warm     NEW process on a copy of the open scenario's SDMC: same pages from
           the persistent cache
  combo    the combo .mobi gives exactly the pages of the MOBI7 reference
  drm      a DRM .azw keeps showing the DRM error

Expected text comes from the calibre-made fixtures (tests/fixtures/kf8), not
from the application. Evidence goes to --output (must not exist).
"""
import argparse
import asyncio
import json
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import changes_fixtures as fx  # noqa: E402
import changes_lib as lib  # noqa: E402
from changes_regression import Check, Run  # noqa: E402
from mcp import ClientSession  # noqa: E402
from mcp.client.stdio import StdioServerParameters, stdio_client  # noqa: E402



async def _raw_chunked(self, address, size):
    """azahar_read_memory accepts at most 4096 bytes per call."""
    out = b""
    while size > 0:
        n = min(size, 4096)
        r = await self.p.call("azahar_read_memory", target=hex(address), size=n, format="bytes")
        out += bytes.fromhex(r["value"])
        address, size = address + n, size - n
    return out


lib.Session.raw = _raw_chunked

FIXTURES = fx.ROOT / "tests" / "fixtures" / "kf8"
BASE = fx.BASE
TEXT_IMAGE = lib.TEXT_IMAGE


def stage(books):
    """Fresh SDMC with the bundled fonts and the named fixture books."""
    dest = Path(tempfile.mkdtemp(prefix="kf8-sdmc-"))
    fx.stage(dest, epub=False, mobi=False)
    folder = dest / BASE / "book"
    for target, source in books.items():
        data = (FIXTURES / source).read_bytes() if isinstance(source, str) else source
        (folder / target).write_bytes(data)
    return dest


def drm_copy():
    """The KF8 book with the PalmDOC encryption type set (Mobipocket DRM)."""
    data = bytearray((FIXTURES / "kf8-book.azw3").read_bytes())
    rec0 = int.from_bytes(data[78:82], "big")
    data[rec0 + 12:rec0 + 14] = (2).to_bytes(2, "big")
    return bytes(data)


def page_text(tokens):
    return "".join(chr(c) for c, _ in lib.decode_page(tokens) if c is not None)


async def all_pages(run, book):
    _, count = await run.mem.pages(book)
    tokens = []
    for i in range(count):
        await run.go_to(book, i)
        await asyncio.sleep(0.25)
        tokens.append(await run.mem.page_at(book, i))
    return tokens


async def wait_book(run, timeout=90):
    """Open the first library entry and wait for the reader (app mode 0)."""
    await run.probe.press("A")
    await run.probe.mode(0, timeout=timeout)
    await asyncio.sleep(1.5)


async def scenario_library(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    books = {"a-kf8.azw3": "kf8-book.azw3", "b-combo.mobi": "kf8-book-both.mobi",
             "c-old.mobi": "kf8-book-old.mobi", "d-drm.azw": drm_copy()}
    src = stage(books)
    try:
        await run.start(src, "library")
        await asyncio.sleep(25)  # metadata and cover jobs
        shots = await run.probe.capture("library", run.launch["pid"])
        record["library_screens"] = shots
        sdmc = Path(run.launch["sdmc_dir"]) / BASE
        files = sorted(str(p.relative_to(sdmc)) for p in (sdmc / "cache").rglob("*") if p.is_file())
        record["library_cache_files"] = files
        log = next(Path(run.launch["sdmc_dir"]).rglob("3dslibris.log"), None)
        text = log.read_text(errors="replace") if log else ""
        chk.ok("library: .azw3 cover job succeeded", "job=cover rc=0" in text and "book=a-kf8.azw3" in text.replace("\n", " "))
        chk.ok("library: .azw3 queued by the browser as format=1", "book=a-kf8.azw3 format=1" in text)
        covers = [f for f in files if "cover" in f]
        chk.ok("library: cover cache written", bool(covers), files)
    finally:
        await run.stop("library")


async def open_menu_chapters(run):
    """Settings -> Index (chapter menu); the Index row is found by trying rows."""
    for attempt in range(3):  # a SELECT right after the screenshot/page jump can be dropped
        await asyncio.sleep(2)
        await run.probe.press("SELECT")
        try:
            await run.probe.mode(2, timeout=8)
            break
        except TimeoutError:
            if attempt == 2:
                raise
    await run.probe.press("L", 12)
    # Empirical (screenshots, run dbg5): after L x12, R x14 selects the "index" row of the
    # book-context settings; neighbours are tried if the layout differs.
    for presses in (14, 13, 15):
        await run.probe.press("L", 30)
        await run.probe.press("R", presses)
        await run.probe.press("A")
        await asyncio.sleep(1.0)
        status = await run.probe.call("azahar_status")
        mode = status["mailbox"]["user"][0]
        if mode == 9:
            return True
        if mode == 0:
            await run.probe.press("SELECT")
            await run.probe.mode(2)
    return False


async def scenario_open(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    src = stage({"a-kf8.azw3": "kf8-book.azw3"})
    try:
        await run.start(src, "open")
        await asyncio.sleep(10)
        record["open_browser"] = await run.probe.capture("open-browser", run.launch["pid"])
        await wait_book(run)
        book = await run.mem.book()
        _, count = await run.mem.pages(book)
        chapters = await run.mem.chapters(book)
        title = await run.mem.string(book + run.types.at("Book", "title"))
        author = await run.mem.string(book + run.types.at("Book", "author")) if "author" in run.types.fields["Book"] else None
        record["open"] = {"pages": count, "chapters": chapters, "title": title, "author": author}
        chk.ok("open: Book.title from the .azw3 metadata", title == "KF8 Fixture Book", (title, author))
        chk.ok("open: paginated", count >= 4, count)
        titles = [c["title"] for c in chapters]
        chk.ok("open: NCX chapters", titles == ["Chapter One", "Chapter Two", "Chapter Three"], titles)
        pages = [c["page"] for c in chapters]
        chk.ok("open: chapter pages strictly ascend", pages == sorted(set(pages)) and len(pages) == 3, pages)
        tokens = await all_pages(run, book)
        text = [page_text(t) for t in tokens]
        record["open"]["page_hashes"] = [lib.page_hash(t) for t in tokens]
        chk.ok("open: every page resident", all(tokens))
        joined = " ".join(text)
        for marker in ("CHAPTER1START", "CHAPTER2START", "SECTIONBODY", "CHAPTER3END", "KF8TEXT"):
            chk.ok(f"open: marker {marker} laid out", marker in joined)
        chk.ok("open: head title not printed", "Chapter One Chapter One" not in joined and "Chapter OneChapter One" not in joined)
        chk.ok("open: no kindle: links in the text", "kindle:" not in joined)
        for k, chapter in enumerate(chapters):
            chk.ok(f"open: chapter {k + 1} heading on its page", chapter["title"] in text[chapter["page"]], text[chapter["page"]][:60])
        # Page turns move the reader's position by one.
        await run.go_to(book, 0)
        before = await run.mem.position(book)
        await run.probe.press("R")
        await run.probe.mode(0)
        after = await run.mem.position(book)
        chk.ok("open: R turns one page", (before, after) == (0, 1), (before, after))
        await run.probe.press("L")
        await run.probe.mode(0)
        chk.ok("open: L turns back", await run.mem.position(book) == 0)
        # Inline image: a TEXT_IMAGE token on a page, shown on the screen.
        image_pages = [i for i, t in enumerate(tokens) if TEXT_IMAGE in t]
        chk.ok("open: an inline image token is laid out", len(image_pages) == 1, image_pages)
        if image_pages:
            await run.go_to(book, image_pages[0])
            await asyncio.sleep(1.5)
            record["open_image_screens"] = await run.probe.capture("open-image", run.launch["pid"])
        # Chapter menu: opens, and A on the second entry jumps to its page.
        await run.go_to(book, 0)  # SELECT is not taken on the inline-image page
        opened = await open_menu_chapters(run)
        chk.ok("open: chapter menu opens from Settings", opened)
        if opened:
            record["open_menu_screens"] = await run.probe.capture("open-chapters", run.launch["pid"])
            await run.probe.press("DOWN")
            await asyncio.sleep(0.4)
            await run.probe.press("A")
            await run.probe.mode(0)
            await asyncio.sleep(1.0)
            pos = await run.mem.position(book)
            chk.ok("open: chapter menu jumps to chapter two", pos == chapters[1]["page"], (pos, chapters[1]["page"]))
        # The sandbox is deleted at stop: keep a copy for the warm scenario.
        kept = Path(tempfile.mkdtemp(prefix="kf8-cold-"))
        shutil.copytree(run.launch["sdmc_dir"], kept, dirs_exist_ok=True)
        record["open_sdmc"] = str(kept)
        cache = kept / BASE / "cache"
        record["open_cache_files"] = sorted(str(p.relative_to(cache)) for p in cache.rglob("*.mpc"))
        chk.ok("open: page cache (.mpc) written", bool(record["open_cache_files"]), record["open_cache_files"])
    finally:
        await run.stop("open")


async def scenario_warm(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    cold = Path(record["open_sdmc"])
    warm_src = Path(tempfile.mkdtemp(prefix="kf8-warm-"))
    shutil.copytree(cold, warm_src, dirs_exist_ok=True)
    cache = warm_src / BASE / "cache"
    before = {str(p.relative_to(cache)): (p.stat().st_size, p.stat().st_mtime_ns) for p in cache.rglob("*.mpc")}
    try:
        await run.start(warm_src, "warm")
        await wait_book(run)
        book = await run.mem.book()
        _, count = await run.mem.pages(book)
        chk.ok("warm: same page count in a new process", count == record["open"]["pages"], (count, record["open"]["pages"]))
        tokens = await all_pages(run, book)
        hashes = [lib.page_hash(t) for t in tokens]
        chk.ok("warm: every page equals the cold parse", hashes == record["open"]["page_hashes"],
               [i for i, (a, b) in enumerate(zip(hashes, record["open"]["page_hashes"])) if a != b])
        chapters = await run.mem.chapters(book)
        chk.ok("warm: chapters survive the cache", chapters == record["open"]["chapters"], chapters)
        live = Path(run.launch["sdmc_dir"]) / BASE / "cache"
        after = {str(p.relative_to(live)): (p.stat().st_size, p.stat().st_mtime_ns) for p in live.rglob("*.mpc")}
        chk.ok("warm: cache file served, not rewritten", before == after, (before, after))
    finally:
        await run.stop("warm")


async def scenario_reference(session, rom, output, chk, record, label, name, source):
    run = Run(session, rom, output, "current")
    src = stage({name: source})
    try:
        await run.start(src, label)
        await wait_book(run)
        book = await run.mem.book()
        chapters = await run.mem.chapters(book)
        tokens = await all_pages(run, book)
        return {"chapters": chapters, "hashes": [lib.page_hash(t) for t in tokens],
                "texts": [page_text(t) for t in tokens]}
    finally:
        await run.stop(label)


async def scenario_combo(session, rom, output, chk, record):
    old = await scenario_reference(session, rom, output, chk, record, "mobi7", "a-old.mobi", "kf8-book-old.mobi")
    combo = await scenario_reference(session, rom, output, chk, record, "combo", "a-combo.mobi", "kf8-book-both.mobi")
    record["combo"] = {"pages": len(combo["hashes"]), "chapters": combo["chapters"]}
    chk.ok("combo: three chapters like the MOBI7 book", [c["title"] for c in combo["chapters"]] ==
           ["Chapter One", "Chapter Two", "Chapter Three"], combo["chapters"])
    chk.ok("combo: pages identical to the MOBI7 book (its MOBI7 part is used)", combo["hashes"] == old["hashes"])
    chk.ok("combo: chapters identical to the MOBI7 book", combo["chapters"] == old["chapters"])
    record["mobi7"] = {"pages": len(old["hashes"]), "chapters": old["chapters"], "texts": old["texts"]}
    return old


async def scenario_kf8_vs_mobi7(chk, record, old):
    """The KF8 book against its own MOBI7 conversion: same chapters, same words."""
    kf8 = record["open"]
    chk.ok("kf8 vs mobi7: same page count", kf8["pages"] == len(old["hashes"]), (kf8["pages"], len(old["hashes"])))
    chk.ok("kf8 vs mobi7: same chapter pages", [c["page"] for c in kf8["chapters"]] == [c["page"] for c in old["chapters"]],
           (kf8["chapters"], old["chapters"]))


async def scenario_drm(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    src = stage({"a-drm.azw": drm_copy()})
    try:
        await run.start(src, "drm")
        await asyncio.sleep(5)
        await run.logs()
        await run.probe.press("A")
        await asyncio.sleep(8)
        lines = await run.logs()
        record["drm_log"] = lines[-40:]
        shots = await run.probe.capture("drm", run.launch["pid"])
        record["drm_screens"] = shots
        status = await run.probe.call("azahar_status")
        mode = status["mailbox"]["user"][0]
        # Mode 10 (Opening) stays up with the error text until B; the reader (0) never opens.
        chk.ok("drm: the reader did not open (Opening screen holds the error)", mode == 10, mode)
    finally:
        await run.stop("drm")
    # app_log reads miss lines: use the archived log written at stop.
    archived = sorted(Path(output).glob("logs-drm/*/drm/3ds/3dslibris/3dslibris.log"))
    text = archived[-1].read_text(errors="replace") if archived else ""
    record["drm_error_lines"] = [l for l in text.splitlines() if "password-protected" in l]
    chk.ok("drm: the DRM error is reported", bool(record["drm_error_lines"]), record["drm_error_lines"])


async def main(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    chk, record = Check(), {"rom": str(args.rom)}
    parameters = StdioServerParameters(command=sys.executable, args=["-m", "azahar_mcp.server"],
                                       cwd=str(args.mcp_repo.resolve()))
    with (output / "mcp-server.log").open("w") as errors:
        async with stdio_client(parameters, errlog=errors) as (read, write):
            async with ClientSession(read, write) as session:
                await session.initialize()
                old = None
                try:
                    for name in args.scenarios:
                        print(f"== {name}", flush=True)
                        if name == "library":
                            await scenario_library(session, args.rom, output, chk, record)
                        elif name == "open":
                            await scenario_open(session, args.rom, output, chk, record)
                        elif name == "warm":
                            await scenario_warm(session, args.rom, output, chk, record)
                        elif name == "combo":
                            old = await scenario_combo(session, args.rom, output, chk, record)
                            if "open" in record:
                                await scenario_kf8_vs_mobi7(chk, record, old)
                        elif name == "drm":
                            await scenario_drm(session, args.rom, output, chk, record)
                except Exception as exc:  # keep partial evidence
                    import traceback
                    chk.ok("scenario completed without exception", False, f"{type(exc).__name__}: {exc}")
                    traceback.print_exc()
    record["checks"] = chk.items
    (output / "result.json").write_text(json.dumps(record, indent=2, default=str) + "\n")
    print(f"\n{len(chk.items) - len(chk.failed)}/{len(chk.items)} checks passed; evidence {output}")
    return 0 if not chk.failed else 1


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mcp-repo", type=Path, required=True)
    parser.add_argument("--rom", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--scenarios", nargs="+", default=["library", "open", "warm", "combo", "drm"])
    sys.exit(asyncio.run(main(parser.parse_args())))
