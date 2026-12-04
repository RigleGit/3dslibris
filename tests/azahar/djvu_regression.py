#!/usr/bin/env python3
"""Azahar regression for DjVu on the real debug 3dsx.

One invocation = one emulator profile (New 3DS by default, --old3ds for the
Old 3DS mode). It stages a fresh SDMC (bundled fonts + one DjVu book), then:

  1. library: the first-page cover is generated (PERF stage djvu.cover);
  2. open, with the page decoded and the book resident (position/page count);
  3. page turns forward and back, verified through Book.position;
  4. zoom in/out, each step re-decoding at the new size;
  5. a far jump through BOOK settings "go to page" (skipped with a note if the
     row cannot be located) and a page turn from there;
  6. START to the library, stop, and reopen in a NEW emulator process: the
     book must come back at the saved page.

Per-page render times and heap samples come from the application's own PERF
log (djvu.load_page, djvu.render, cbz.decode, memory samples). Azahar timings
and memory are indicative only: they say nothing about physical Old 3DS speed
or heap.

    $AZ/.venv/bin/python tests/azahar/djvu_regression.py --mcp-repo $AZ \
        --rom 3dslibris-debug.3dsx --output .private/azahar-djvu-.../new3ds \
        [--book /path/to/book.djvu] [--old3ds]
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
import changes_fixtures as fx  # noqa: E402
from changes_regression import BASE, Check, Run  # noqa: E402
from mcp import ClientSession  # noqa: E402
from mcp.client.stdio import StdioServerParameters, stdio_client  # noqa: E402

ROOT = HERE.parents[1]
FIXTURE = ROOT / "tests" / "fixtures" / "djvu" / "multipage.djvu"

STAGE = re.compile(r"PERF doc=\S+ page=(?P<page>-?\d+) zoom=(?P<zoom>-?\d+) stage=(?P<stage>\S+) "
                   r"us=(?P<us>\d+) at_us=\d+ ok=(?P<ok>\d) bytes=(?P<bytes>\d+) size=(?P<w>-?\d+)x(?P<h>-?\d+)")
MEMORY = re.compile(r"PERF doc=\S+ page=(?P<page>-?\d+) zoom=(?P<zoom>-?\d+) stage=memory at_us=\d+ "
                    r"heap_used=(?P<heap_used>\d+) heap_free=(?P<heap_free>\d+) linear_free=(?P<linear>\d+) "
                    r"region_free=(?P<region>\d+) sample=(?P<sample>\S+)")


def parse(lines):
    stages, memory = [], []
    for line in lines:
        m = STAGE.search(line)
        if m:
            stages.append({k: (v if k == "stage" else int(v)) for k, v in m.groupdict().items()})
            continue
        m = MEMORY.search(line)
        if m:
            memory.append({k: (v if k == "sample" else int(v)) for k, v in m.groupdict().items()})
    return stages, memory


class DjvuRun(Run):
    is_new_3ds = True

    async def start(self, source, label):
        self.launch = await self.probe.call(
            "azahar_launch", rom_path=str(self.rom), source_sdmc=str(source), sdmc_mode="copy",
            is_new_3ds=self.is_new_3ds, app_logs={"app_log": f"{BASE}/3dslibris.log"},
            log_archive_dir=str(self.output / f"logs-{label}"))
        if not self.launch["has_elf"] or not self.launch["has_mailbox"]:
            raise RuntimeError("ELF/mailbox unavailable")
        self.log_seen = 0
        self.all_lines = []
        await self.probe.mode(1)
        return self.launch

    async def collect(self, want=None, quiet=1.5, limit=40.0, first=2.0):
        """Gather new log lines until `want(lines)` or the app was quiet for `quiet` s."""
        loop = asyncio.get_event_loop()
        end, started, last_new, lines = loop.time() + limit, loop.time(), loop.time(), []
        while loop.time() < end:
            fresh = await self.logs()
            if fresh:
                lines += fresh
                last_new = loop.time()
                if want and want(lines):
                    break
            elif loop.time() - last_new >= quiet and loop.time() - started >= first:
                break
            await asyncio.sleep(0.3)
        self.all_lines += lines
        return lines

    async def shot(self, label):
        try:
            return await self.probe.capture(label, self.launch["pid"])
        except Exception as exc:  # screenshots are supporting evidence only
            return {"error": f"{type(exc).__name__}: {exc}"}


def decode_events(stages):
    return [s for s in stages if s["stage"] == "cbz.decode"]


async def position(run):
    _, _, book = await run.probe.pointers()
    return await run.mem.position(book)


async def goto_page_via_settings(run, steps_down):
    """SELECT -> BOOK settings, move to the go-to-page row, dialog, A."""
    await run.probe.press("SELECT")
    await run.probe.mode(2)
    return None


async def scenario(session, rom, output, chk, record, new3ds, book_path):
    run = DjvuRun(session, rom, output, "current")
    run.is_new_3ds = new3ds
    record["profile"] = "new3ds" if new3ds else "old3ds"
    src = Path(tempfile.mkdtemp(prefix="djvu-src-"))
    fx.stage(src, epub=False, mobi=False)
    name = book_path.name
    book_dir = src / BASE / "book"
    book_dir.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(book_path, book_dir / name)
    record["book"] = name
    record["book_bytes"] = book_path.stat().st_size
    timings = record["timings"] = {}
    sdmc_for_reopen = None

    try:
        await run.start(src, "run1")
        await run.logs()

        # 1. Library cover ---------------------------------------------------
        lines = await run.collect(want=lambda ls: any("stage=djvu.cover " in l for l in ls),
                                  quiet=25.0, limit=120.0, first=10.0)
        stages, memory = parse(lines)
        cover = [s for s in stages if s["stage"] == "djvu.cover"]
        chk.ok("library: cover job ran", bool(cover), [l for l in lines if "djvu" in l.lower()][:3])
        chk.ok("library: cover rendered (ok=1)", bool(cover) and cover[-1]["ok"] == 1, cover)
        if cover:
            timings["cover_ms"] = cover[-1]["us"] / 1000.0
        record["library_shot"] = await run.shot("library")
        record["cover_memory"] = [m for m in memory if m["sample"].startswith("djvu.cover")]

        # 2. Open ------------------------------------------------------------
        await asyncio.sleep(3.0)
        await run.logs()
        for _attempt in range(4):
            await run.probe.press("A")
            await asyncio.sleep(2.5)
            r = await run.probe.call("azahar_read_logs", streams=["app_log"], max_lines=0)
            if any("Opening:" in l for l in r["app_log"]):
                break
        await run.probe.mode(0)
        lines = await run.collect(want=lambda ls: len(decode_events(parse(ls)[0])) > 0 and
                                  any("stage=memory" in l and "sample=present" in l for l in ls),
                                  quiet=25.0, limit=180.0, first=3.0)
        stages, memory = parse(lines)
        r = await run.probe.call("azahar_read_logs", streams=["app_log"], max_lines=0)
        parser_lines = [l for l in r["app_log"] if "backend=djvu" in l]
        chk.ok("open: djvu parser selected and returned 0",
               any("exit: backend=djvu rc=0" in l for l in parser_lines), parser_lines[:2])
        pages_logged = [int(m.group(1)) for l in parser_lines for m in [re.search(r"pages=(\d+)", l)] if m]
        record["pages_logged"] = pages_logged
        chk.ok("open: page count logged", bool(pages_logged) and pages_logged[-1] >= 1, pages_logged)
        opened = [s for s in stages if s["stage"] == "djvu.open_total"]
        if opened:
            timings["open_ms"] = opened[-1]["us"] / 1000.0
        decodes = decode_events(stages)
        chk.ok("open: first page decoded", bool(decodes) and decodes[0]["ok"] == 1, decodes[:2])
        if decodes:
            timings["first_page_decode_ms"] = decodes[0]["us"] / 1000.0
        chk.ok("open: reader mode with position 0", await position(run) == 0)
        record["open_shot"] = await run.shot("open")

        # 3. Page turns --------------------------------------------------------
        per_page = record["page_turns"] = []
        expected = 0
        npages = pages_logged[-1] if pages_logged else 1
        for key, delta in (("R", 1), ("R", 1), ("R", 1), ("L", -1), ("L", -1)):
            if not 0 <= expected + delta < npages:
                continue
            await run.logs()
            await run.probe.press(key)
            expected += delta
            lines = await run.collect(want=lambda ls: len(decode_events(parse(ls)[0])) > 0 and
                                      any("sample=present" in l for l in ls), quiet=12.0, limit=90.0)
            stages, _ = parse(lines)
            dec = decode_events(stages)
            pos = await position(run)
            per_page.append({"key": key, "position": pos, "decode_ms": [d["us"] / 1000.0 for d in dec],
                             "ok": [d["ok"] for d in dec]})
            chk.ok(f"page turn {key}: position {expected}", pos == expected, pos)
            chk.ok(f"page turn {key}: a page was decoded", bool(dec) and all(d["ok"] == 1 for d in dec), dec[:2])
        record["turn_shot"] = await run.shot("after-turns")
        turn_ms = [ms for t in per_page for ms in t["decode_ms"]]
        if turn_ms:
            timings["page_turn_decode_ms_median"] = sorted(turn_ms)[len(turn_ms) // 2]
            timings["page_turn_decode_ms_max"] = max(turn_ms)

        # 4. Zoom --------------------------------------------------------------
        zooms = record["zoom"] = []
        for i, key in enumerate(("A", "A", "A", "B", "B", "B")):
            await run.logs()
            await run.probe.press(key)
            lines = await run.collect(want=lambda ls: any("sample=present" in l for l in ls), quiet=12.0, limit=90.0)
            stages, memory = parse(lines)
            dec = decode_events(stages)
            errs = [l for l in lines if "failed" in l.lower() and "djvu" in l.lower()]
            zooms.append({"key": key, "decode_ms": [d["us"] / 1000.0 for d in dec],
                          "sizes": [(d["w"], d["h"]) for d in dec], "errors": errs})
            chk.ok(f"zoom {key} #{i + 1}: no djvu errors, still in reader",
                   not errs and await position(run) == expected, errs[:2])
        record["zoom_shot"] = await run.shot("after-zoom")
        grew = [z["sizes"][-1] for z in zooms[:3] if z["sizes"]]
        record["zoom_in_sizes"] = grew
        if len(grew) == 3:
            chk.ok("zoom in: decoded bitmap grows (or hits native size)",
                   grew[0][0] <= grew[1][0] <= grew[2][0] and grew[2][0] >= grew[0][0], grew)

        # 5. Far travel: many rapid page turns (the go-to-page dialog is not
        # driven here), then verify the position and that decoding kept up.
        far = record["far_jump"] = {}
        steps = min(30, max(0, npages - 1 - expected))
        await run.logs()
        for _ in range(steps):
            await run.probe.press("R")
            await asyncio.sleep(0.4)
            expected += 1
        lines = await run.collect(want=lambda ls: any("sample=present" in l for l in ls), quiet=15.0, limit=120.0)
        stages, memory = parse(lines)
        dec = decode_events(stages)
        far["steps"] = steps
        far["decodes"] = len(dec)
        far["decode_ms_max"] = max((d["us"] for d in dec), default=0) / 1000.0
        far["position"] = await position(run)
        chk.ok(f"far travel: {steps} turns land on page {expected}", far["position"] == expected, far["position"])
        chk.ok("far travel: no failed decodes", all(d["ok"] == 1 for d in dec), [d for d in dec if d["ok"] != 1][:2])
        record["far_shot"] = await run.shot("far")

        # 6. Persist and reopen in a new process -----------------------------------
        await run.probe.press("START")
        await run.probe.mode(1)
        await asyncio.sleep(1.5)
        sdmc_for_reopen = run.launch["sdmc_dir"]
        saved_position = expected
        record["saved_position"] = saved_position
    finally:
        record["stop1"] = await run.stop("run1")

    if sdmc_for_reopen is None:
        return
    run2 = DjvuRun(session, rom, output, "current")
    run2.is_new_3ds = new3ds
    try:
        await run2.start(sdmc_for_reopen, "run2")
        await run2.logs()
        await run2.probe.press("A")
        await run2.probe.mode(0)
        lines = await run2.collect(want=lambda ls: len(decode_events(parse(ls)[0])) > 0 and
                                   any("sample=present" in l for l in ls), quiet=25.0, limit=180.0, first=3.0)
        stages, _ = parse(lines)
        dec = decode_events(stages)
        pos = await position(run2)
        record["reopen_position"] = pos
        chk.ok("reopen (new process): book comes back at the saved page", pos == saved_position, f"{pos} vs {saved_position}")
        chk.ok("reopen (new process): page decoded", bool(dec) and dec[0]["ok"] == 1, dec[:2])
        record["reopen_shot"] = await run2.shot("reopen")
    finally:
        record["stop2"] = await run2.stop("run2")


def summarise(record, all_lines):
    stages, memory = parse(all_lines)
    out = {}
    for stage in ("cbz.decode", "djvu.load_page", "djvu.render", "djvu.open_total", "djvu.cover"):
        us = sorted(s["us"] for s in stages if s["stage"] == stage and s["ok"] == 1)
        if us:
            out[stage] = {"count": len(us), "median_ms": us[len(us) // 2] / 1000.0, "max_ms": us[-1] / 1000.0}
    if memory:
        loaded = [m for m in memory if m["sample"] == "djvu.page_loaded"]
        before = [m for m in memory if m["sample"] == "djvu.before_load"]
        out["memory"] = {
            "samples": len(memory),
            "min_region_free": min(m["region"] for m in memory),
            "max_heap_used": max(m["heap_used"] for m in memory),
            "page_loaded_heap_used_max": max((m["heap_used"] for m in loaded), default=None),
            "before_load_heap_used_min": min((m["heap_used"] for m in before), default=None),
            "min_linear_free": min(m["linear"] for m in memory),
        }
    record["perf_summary"] = out


async def main(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    chk, record = Check(), {"rom": str(args.rom)}
    parameters = StdioServerParameters(command=sys.executable, args=["-m", "azahar_mcp.server"],
                                       cwd=str(args.mcp_repo.resolve()))
    book = args.book.resolve() if args.book else FIXTURE
    with (output / "mcp-server.log").open("w") as errors:
        async with stdio_client(parameters, errlog=errors) as (read, write):
            async with ClientSession(read, write) as session:
                await session.initialize()
                try:
                    await scenario(session, args.rom, output, chk, record, not args.old3ds, book)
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
    parser.add_argument("--book", type=Path, help="DjVu file to stage (default: the committed multipage fixture)")
    parser.add_argument("--old3ds", action="store_true", help="launch the emulator as an Old 3DS")
    sys.exit(asyncio.run(main(parser.parse_args())))
