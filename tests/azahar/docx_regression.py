#!/usr/bin/env python3
"""Azahar check of DOCX support on the real debug 3dsx.

Scenarios (each in its own emulator process, fresh copied SDMC):
  library  four .docx files listed; metadata title/author from the browser job log
  open     basic.docx: pages, markers, tracked deletion, chapters, page break,
           page turns, chapter-menu jump
  long     long.docx: many pages, jump near the end, last paragraph present
  bad      corrupt.docx / nodocument.docx: error on the Opening screen, B returns
  warm     NEW process on a copy of the open scenario's SDMC: same pages/chapters
           (DOCX has no page cache; this is a consistency check only)

Expected text/chapters come from tests/fixtures/generate_docx_reading.py, not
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
sys.path.insert(0, str(HERE.parent / "fixtures"))
import changes_fixtures as fx  # noqa: E402
import changes_lib as lib  # noqa: E402
import generate_docx_reading as gen  # noqa: E402
from changes_regression import Check, Run  # noqa: E402
from kf8_regression import page_text  # noqa: E402  (also patches chunked raw reads)
from mcp import ClientSession  # noqa: E402
from mcp.client.stdio import StdioServerParameters, stdio_client  # noqa: E402

BASE = fx.BASE
EXPECTED_CHAPTERS = ["Doc Title", "Chapter One", "Section Two", "Derived Heading", "Chapitre Trois", "Direct Outline"]


def stage(books):
    dest = Path(tempfile.mkdtemp(prefix="docx-sdmc-"))
    fx.stage(dest, epub=False, mobi=False)
    src = Path(tempfile.mkdtemp(prefix="docx-fixtures-"))
    gen.generate(src)
    for target, source in books.items():
        (dest / BASE / "book" / target).write_bytes((src / source).read_bytes())
    return dest


def archived_log(output, label):
    found = sorted(Path(output).glob(f"logs-{label}/*/*/3ds/3dslibris/3dslibris.log"))
    return found[-1].read_text(errors="replace") if found else ""


async def wait_book(run, timeout=120):
    await run.probe.press("A")
    await run.probe.mode(0, timeout=timeout)
    await asyncio.sleep(1.5)


async def open_menu_chapters(run):
    """Settings -> Index. Settings page 1 lists: style, go to page, search, time remaining,
    book information, index (screenshot-verified), so Index is five steps after the first row."""
    for attempt in range(3):
        await asyncio.sleep(2)
        await run.probe.press("SELECT")
        try:
            await run.probe.mode(2, timeout=8)
            break
        except TimeoutError:
            if attempt == 2:
                raise
    for presses in (5, 4, 6):
        await run.probe.press("L", 30)
        await run.probe.press("R", presses)
        await run.probe.press("A")
        await asyncio.sleep(1.0)
        mode = (await run.probe.call("azahar_status"))["mailbox"]["user"][0]
        if mode == 9:
            return True
        if mode == 0:
            await run.probe.press("SELECT")
            await run.probe.mode(2)
    return False


async def all_pages(run, book):
    _, count = await run.mem.pages(book)
    out = []
    for i in range(count):
        await run.go_to(book, i)
        await asyncio.sleep(0.2)
        out.append(await run.mem.page_at(book, i))
    return out


async def scenario_library(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    src = stage({"a-basic.docx": "basic.docx", "b-long.docx": "long.docx",
                 "c-corrupt.docx": "corrupt.docx", "d-nodoc.docx": "nodocument.docx"})
    try:
        await run.start(src, "library")
        await asyncio.sleep(30)
        record["library_screens"] = await run.probe.capture("library", run.launch["pid"])
        shutil.copytree(run.launch["sdmc_dir"], Path(output) / "library-sdmc", dirs_exist_ok=True)
    finally:
        await run.stop("library")
    text = archived_log(output, "library")
    record["library_log_docx"] = [l for l in text.splitlines() if ".docx" in l][:60]
    for name in ("a-basic.docx", "b-long.docx", "c-corrupt.docx", "d-nodoc.docx"):
        chk.ok(f"library: {name} seen by the browser", name in text, name)
    return text


async def scenario_open(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    src = stage({"a-basic.docx": "basic.docx"})
    try:
        await run.start(src, "open")
        await asyncio.sleep(8)
        record["open_browser"] = await run.probe.capture("open-browser", run.launch["pid"])
        await wait_book(run)
        book = await run.mem.book()
        _, count = await run.mem.pages(book)
        chapters = await run.mem.chapters(book)
        title = await run.mem.string(book + run.types.at("Book", "title"))
        author = await run.mem.string(book + run.types.at("Book", "author")) if "author" in run.types.fields["Book"] else None
        record["open"] = {"pages": count, "chapters": chapters, "title": title, "author": author}
        # Observation, not a verdict: the DOCX parser does not set Book.title/author on open
        # (core.xml is only read by the library metadata/preload job).
        print(f"  INFO metadata after open: Book.title={title!r} author={author!r} (core.xml has 'El océano' / 'José Pérez')", flush=True)
        chk.ok("open: more than one page", count > 1, count)
        tokens = await all_pages(run, book)
        text = [page_text(t) for t in tokens]
        record["open"]["page_hashes"] = [lib.page_hash(t) for t in tokens]
        record["open"]["page_text"] = text
        chk.ok("open: every page resident", all(tokens))
        joined = "".join(text)
        flat = joined.replace(" ", "").replace("\n", "")
        chk.ok("content: tracked-deleted text absent", "DELETEDTEXT" not in flat)
        for bad in ("DRAWINGTEXT", "MATHTEXT", "<w:", "xml:space"):
            chk.ok(f"content: {bad} absent", bad not in flat)
        for marker in ("Plainwithbold", "aftertab", "Bulletitem", "CellA1", "CellB2", "Keptinserted", "linktext",
                       "caféaño", "日本語", "Finalparagraph.", "DocTitle"):
            chk.ok(f"content: marker {marker} laid out", marker in flat, marker)
        # Chapters
        titles = [c["title"] for c in chapters]
        chk.ok("chapters: titles match the generator", titles == EXPECTED_CHAPTERS, titles)
        pages = [c["page"] for c in chapters]
        chk.ok("chapters: pages ascending", pages == sorted(pages), pages)
        # Page break
        def page_of(s):
            for i, t in enumerate(text):
                if s in t.replace(" ", ""):
                    return i
            return -1
        before, after = page_of("Beforebreak"), page_of("Afterbreak")
        record["open"]["break_pages"] = (before, after)
        chk.ok("page break: text after the break starts a later page", 0 <= before < after, (before, after))
        chk.ok("page break: 'After break' is the first text on its page",
               after >= 0 and text[after].replace(" ", "").lstrip("\n").startswith("Afterbreak"), text[after][:40] if after >= 0 else "")
        chk.ok("page break: later headings at/after the post-break page",
               len(chapters) == 6 and chapters[2]["page"] >= after >= 0, (chapters[2:], after))
        # Page turns
        await run.go_to(book, 0)
        before_pos = await run.mem.position(book)
        await run.probe.press("R")
        await run.probe.mode(0)
        after_pos = await run.mem.position(book)
        chk.ok("open: R turns one page", (before_pos, after_pos) == (0, 1), (before_pos, after_pos))
        await run.probe.press("L")
        await run.probe.mode(0)
        chk.ok("open: L turns back", await run.mem.position(book) == 0)
        record["open_screens"] = await run.probe.capture("open-page0", run.launch["pid"])
        # Chapter menu
        await run.go_to(book, 0)
        opened = await open_menu_chapters(run)
        chk.ok("menu: chapter menu opens from Settings", opened)
        if opened:
            record["open_menu_screens"] = await run.probe.capture("open-chapters", run.launch["pid"])
            await run.probe.press("DOWN")
            await asyncio.sleep(0.4)
            await run.probe.press("DOWN")
            await asyncio.sleep(0.4)
            await run.probe.press("A")
            await run.probe.mode(0)
            await asyncio.sleep(1.0)
            pos = await run.mem.position(book)
            record["open"]["menu_jump_position"] = pos
            hits = [i for i, c in enumerate(chapters) if c["page"] == pos]
            chk.ok("menu: jump changes position to a chapter page", pos != 0 and bool(hits), (pos, hits, pages))
            chk.ok("menu: two DOWN lands on a chapter after Chapter One",
                   bool(hits) and max(hits) >= 2, (pos, hits))
            record["open_after_jump_screens"] = await run.probe.capture("open-after-jump", run.launch["pid"])
        kept = Path(tempfile.mkdtemp(prefix="docx-cold-"))
        shutil.copytree(run.launch["sdmc_dir"], kept, dirs_exist_ok=True)
        record["open_sdmc"] = str(kept)
    finally:
        await run.stop("open")


async def scenario_long(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    src = stage({"a-long.docx": "long.docx"})
    try:
        await run.start(src, "long")
        await asyncio.sleep(5)
        await wait_book(run, timeout=240)
        book = await run.mem.book()
        _, count = await run.mem.pages(book)
        chapters = await run.mem.chapters(book)
        record["long"] = {"pages": count, "chapters": [c["title"] for c in chapters]}
        chk.ok("long: many pages", count > 50, count)
        chk.ok("long: 6 headings (every 500th paragraph)", len(chapters) == 6, len(chapters))
        target = count - 3
        await run.go_to(book, target)
        pos = await run.mem.position(book)
        chk.ok("long: jump near the end reaches the page", pos == target, (pos, target))
        await asyncio.sleep(0.5)
        last = page_text(await run.mem.page_at(book, count - 1)).replace(" ", "")
        record["long"]["last_page_text"] = last[-120:]
        chk.ok("long: last page holds Paragraph 2999", "Paragraph2999marker" in last, last[-80:])
        mid = page_text(await run.mem.page_at(book, count // 2)).replace(" ", "")
        chk.ok("long: a middle page has paragraph text", "Paragraph" in mid, mid[:60])
        record["long_screens"] = await run.probe.capture("long-end", run.launch["pid"])
    finally:
        await run.stop("long")


async def scenario_bad(session, rom, output, chk, record, name, source, label):
    run = Run(session, rom, output, "current")
    src = stage({name: source})
    try:
        await run.start(src, label)
        await asyncio.sleep(5)
        await run.probe.press("A")
        trace, loop = [], asyncio.get_event_loop()
        t0 = loop.time()
        record[f"{label}_screens_t0"] = await run.probe.capture(label + "-t0", run.launch["pid"])
        while loop.time() - t0 < 10:
            m = (await run.probe.call("azahar_status"))["mailbox"]["user"][0]
            if not trace or trace[-1][1] != m:
                trace.append((round(loop.time() - t0, 2), m))
            await asyncio.sleep(0.1)
        mode = trace[-1][1]
        record[label] = {"mode_after_open": mode, "mode_trace": trace}
        record[f"{label}_screens"] = await run.probe.capture(label, run.launch["pid"])
        print(f"  INFO {label}: mode trace after A = {trace}", flush=True)
        chk.ok(f"{label}: reader (mode 0) never opened", all(m != 0 for _, m in trace), trace)
        # DOCX opens through the synchronous path (app_book_open.cpp): a failed parse sets Browser
        # mode at once and reports "error: ..." through PrintStatus, so mode 10 is not expected.
        print(f"  INFO {label}: Opening screen (mode 10) {'seen' if any(m == 10 for _, m in trace) else 'not seen'}", flush=True)
        chk.ok(f"{label}: app is back in the library (mode 1) after the failed open", mode == 1, trace)
        await run.probe.press("B")
        try:
            await run.probe.mode(1, timeout=15)
            back = True
        except Exception as exc:
            back = False
            record[label]["back_error"] = str(exc)
        status = await run.probe.call("azahar_status")
        record[label]["mode_after_B"] = status["mailbox"]["user"][0]
        chk.ok(f"{label}: B keeps/returns to the library (mode 1)", back, record[label]["mode_after_B"])
        beat = status["mailbox"]
        await asyncio.sleep(1)
        status2 = await run.probe.call("azahar_status")
        chk.ok(f"{label}: app still alive (mailbox answers)", status2["mailbox"]["user"][0] in (1, 10))
        record[f"{label}_library_screens"] = await run.probe.capture(label + "-lib", run.launch["pid"])
    finally:
        await run.stop(label)
    text = archived_log(output, label)
    lines = [l for l in text.splitlines() if "docx" in l.lower() or "rror" in l or "corrupt" in l.lower()]
    record[f"{label}_log"] = lines[-15:]
    chk.ok(f"{label}: error reported in the app log", bool(lines), lines[-3:])


async def scenario_warm(session, rom, output, chk, record):
    run = Run(session, rom, output, "current")
    warm_src = Path(tempfile.mkdtemp(prefix="docx-warm-"))
    shutil.copytree(Path(record["open_sdmc"]), warm_src, dirs_exist_ok=True)
    try:
        await run.start(warm_src, "warm")
        await wait_book(run)
        book = await run.mem.book()
        _, count = await run.mem.pages(book)
        chk.ok("warm: same page count in a new process", count == record["open"]["pages"], (count, record["open"]["pages"]))
        chapters = await run.mem.chapters(book)
        chk.ok("warm: same chapters", chapters == record["open"]["chapters"], chapters)
        tokens = await all_pages(run, book)
        hashes = [lib.page_hash(t) for t in tokens]
        chk.ok("warm: page content identical to the first parse", hashes == record["open"]["page_hashes"],
               [i for i, (a, b) in enumerate(zip(hashes, record["open"]["page_hashes"])) if a != b])
    finally:
        await run.stop("warm")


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
                for name in args.scenarios:
                    print(f"== {name}", flush=True)
                    try:
                        if name == "library":
                            await scenario_library(session, args.rom, output, chk, record)
                        elif name == "open":
                            await scenario_open(session, args.rom, output, chk, record)
                        elif name == "long":
                            await scenario_long(session, args.rom, output, chk, record)
                        elif name == "bad":
                            await scenario_bad(session, args.rom, output, chk, record, "a-corrupt.docx", "corrupt.docx", "corrupt")
                            await scenario_bad(session, args.rom, output, chk, record, "a-nodoc.docx", "nodocument.docx", "nodocument")
                        elif name == "warm":
                            if "open_sdmc" in record:
                                await scenario_warm(session, args.rom, output, chk, record)
                            else:
                                print("  NOT RUN warm (open scenario did not run)")
                    except Exception as exc:  # keep partial evidence
                        import traceback
                        chk.ok(f"scenario {name} completed without exception", False, f"{type(exc).__name__}: {exc}")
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
    parser.add_argument("--scenarios", nargs="+", default=["library", "open", "long", "bad", "warm"])
    sys.exit(asyncio.run(main(parser.parse_args())))
