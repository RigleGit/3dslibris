#!/usr/bin/env python3
"""Azahar timing/behaviour runner for CBZ/PDF/XPS/DjVu page turns (New or Old 3DS mode).

Pattern of the DjVu perf runner; adds per-stage statistics and a raw event dump. It reads the application's own PERF log (the
whole file through azahar_manage_sdmc, never the lossy log stream) and reports
per view the `first_present` time (view start to first present), which is what
the reader feels as "press to page shown".

Scenario: library cover time, open, 12 paced page turns (the preload worker has
time to finish), 3 turns back, 5 rapid R presses, zoom in/out, a 25-page run,
30 more paced turns (heap samples) and a reopen in a new emulator process.
Azahar timings are indicative only (no SD latency, no real CPU speed).

    $AZ/.venv/bin/python tests/azahar/cbz_pdf_perf.py --mcp-repo $AZ \
        --rom 3dslibris-debug.3dsx --output .private/azahar-cbz-pdf-perf-.../x \
        --book /path/to/book.{cbz,pdf,djvu} [--old3ds]
"""
import argparse
import asyncio
import json
import re
import shutil
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import changes_fixtures as fx  # noqa: E402
from changes_regression import BASE, Check, Run  # noqa: E402
from mcp import ClientSession  # noqa: E402
from mcp.client.stdio import StdioServerParameters, stdio_client  # noqa: E402

PERF = re.compile(r"PERF doc=\S+ page=(?P<page>-?\d+) zoom=(?P<zoom>-?\d+) stage=(?P<stage>\S+) "
                  r"us=(?P<us>\d+) at_us=(?P<at>\d+) ok=(?P<ok>\d)")
MEM = re.compile(r"stage=memory at_us=\d+ heap_used=(?P<heap>\d+) heap_free=(?P<free>\d+) linear_free=(?P<linear>\d+) "
                 r"region_free=(?P<region>\d+) sample=(?P<sample>\S+)")


class Perf(Run):
    is_new_3ds = True

    async def start(self, source, label):
        self.launch = await self.probe.call(
            "azahar_launch", rom_path=str(self.rom), source_sdmc=str(source), sdmc_mode="copy",
            is_new_3ds=self.is_new_3ds, app_logs={"app_log": f"{BASE}/3dslibris.log"},
            log_archive_dir=str(self.output / f"logs-{label}"))
        if not self.launch["has_elf"] or not self.launch["has_mailbox"]:
            raise RuntimeError("ELF/mailbox unavailable")
        await self.probe.mode(1)

    async def text(self):
        r = await self.probe.call("azahar_manage_sdmc", action="read", path=f"{BASE}/3dslibris.log")
        if isinstance(r, dict):
            r = r.get("content") or r.get("text") or json.dumps(r)
        return r if isinstance(r, str) else str(r)

    async def events(self):
        out = []
        for line in (await self.text()).splitlines():
            m = PERF.search(line)
            if m:
                d = {k: (v if k == "stage" else int(v)) for k, v in m.groupdict().items()}
                out.append(d)
        return out

    async def wait_event(self, pred, timeout=60.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            ev = await self.events()
            hit = [e for e in ev if pred(e)]
            if hit:
                return hit[-1], ev
            await asyncio.sleep(0.4)
        return None, await self.events()

    async def position(self):
        _, _, book = await self.probe.pointers()
        return await self.mem.position(book)


async def scenario(session, rom, output, chk, rec, new3ds, book_path, steps):
    run = Perf(session, rom, output, "perf")
    run.is_new_3ds = new3ds
    rec["profile"] = "new3ds" if new3ds else "old3ds"
    src = Path(tempfile.mkdtemp(prefix="djvu-perf-src-"))
    fx.stage(src, epub=False, mobi=False)
    bd = src / BASE / "book"
    bd.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(book_path, bd / book_path.name)
    reopen_src = Path(tempfile.mkdtemp(prefix="djvu-perf-reopen-"))
    shutil.rmtree(reopen_src)
    turns = rec["turns"] = []
    saved = None
    try:
        await run.start(src, "run1")
        if book_path.suffix.lower() == ".djvu":
            cov, _ = await run.wait_event(lambda e: e["stage"] == "djvu.cover" and e["ok"] == 1, 120)
            chk.ok("cover job finished", cov is not None)
            rec["cover_ms"] = cov["us"] / 1000.0 if cov else None
        else:
            cov, _ = await run.wait_event(lambda e: e["stage"] == "cover.decode", 60)
            rec["cover_decode_ms"] = cov["us"] / 1000.0 if cov else None
            await asyncio.sleep(3.0)
            ev0 = await run.events()
            rec["cover_stages_ms"] = {e["stage"]: e["us"] / 1000.0 for e in ev0 if e["stage"].startswith("cover.")}
        await asyncio.sleep(2.0)
        base_n = len(await run.events())
        await run.probe.press("A")
        await run.probe.mode(0)

        async def shown(page, after_n, timeout=90.0):
            ev, allev = await run.wait_event(
                lambda e: e["stage"] == "first_present" and e["page"] == page, timeout)
            return ev

        # page numbers in PERF are 1-based
        ev = await shown(1, base_n)
        chk.ok("first page presented", ev is not None)
        rec["first_present_ms"] = ev["us"] / 1000.0 if ev else None
        expected = 0

        async def turn(key, delta, label, pace):
            nonlocal expected
            before = len([e for e in await run.events() if e["stage"] == "first_present" and e["page"] == expected + delta + 1])
            await run.probe.press(key)
            expected += delta
            end = time.monotonic() + 60
            hit = None
            while time.monotonic() < end:
                evs = [e for e in await run.events() if e["stage"] == "first_present" and e["page"] == expected + 1]
                if len(evs) > before:
                    hit = evs[-1]
                    break
                await asyncio.sleep(0.3)
            pos = await run.position()
            turns.append({"label": label, "key": key, "page": expected, "position": pos,
                          "first_present_ms": hit["us"] / 1000.0 if hit else None})
            chk.ok(f"{label}: page {expected} shown, position matches", hit is not None and pos == expected, (hit, pos))
            await asyncio.sleep(pace)

        for i in range(steps.paced):
            await turn("R", 1, f"paced R #{i + 1}", 3.0)
        for i in range(min(3, steps.paced)):
            await turn("L", -1, f"paced L #{i + 1}", 3.0)

        # rapid R x5 (no waiting between presses)
        for _ in range(5):
            await run.probe.press("R")
            expected += 1
            await asyncio.sleep(0.1)
        ev, _ = await run.wait_event(lambda e: e["stage"] == "first_present" and e["page"] == expected + 1, 90)
        pos = await run.position()
        rec["rapid"] = {"expected": expected, "position": pos, "shown": bool(ev)}
        chk.ok("rapid R x5 lands on the right page and shows it", ev is not None and pos == expected, (ev, pos))
        await asyncio.sleep(4)

        # zoom
        for key in ("A", "A", "B", "B"):
            await run.probe.press(key)
            await asyncio.sleep(3.0)
        chk.ok("zoom: still in reader at same page", await run.position() == expected)

        # 25-page run
        t0 = time.monotonic()
        for _ in range(steps.run):
            await run.probe.press("R")
            expected += 1
            await asyncio.sleep(0.4)
        ev, _ = await run.wait_event(lambda e: e["stage"] == "first_present" and e["page"] == expected + 1, 120)
        pos = await run.position()
        rec["run25"] = {"expected": expected, "position": pos, "settle_s": time.monotonic() - t0}
        chk.ok("25 quick turns land and show", ev is not None and pos == expected, (ev, pos))
        await asyncio.sleep(3)

        for i in range(steps.heap):
            await turn("R", 1, f"heap paced R #{i + 1}", 1.5)

        evs = await run.events()
        mem = [m.groupdict() for m in (MEM.search(l) for l in (await run.text()).splitlines()) if m]
        rec["heap"] = {
            "samples": len(mem),
            "max_heap_used": max((int(m["heap"]) for m in mem), default=None),
            "min_region_free": min((int(m["region"]) for m in mem), default=None),
            "min_linear_free": min((int(m["linear"]) for m in mem), default=None),
            "heap_used_first_20": [int(m["heap"]) for m in mem if m["sample"] == "present"][:20],
            "heap_used_last_20": [int(m["heap"]) for m in mem if m["sample"] == "present"][-20:],
        }
        (output / "events.json").write_text(json.dumps(evs))
        stats = {}
        for e in evs:
            stats.setdefault(e["stage"], []).append(e["us"] / 1000.0)
        rec["stage_stats_ms"] = {k: {"n": len(v), "median": sorted(v)[len(v) // 2], "max": max(v), "total": sum(v)}
                                 for k, v in sorted(stats.items())}
        rec["failed_decodes"] = [e for e in evs if e["stage"] in ("djvu.load_page", "djvu.render", "cbz.decode", "cbz.prefetch_decode", "pdf.load_page", "pdf.raster") and e["ok"] != 1]
        chk.ok("no failed decodes anywhere", not rec["failed_decodes"], rec["failed_decodes"][:3])
        rec["stage_counts"] = {s: len([e for e in evs if e["stage"] == s]) for s in
                               ("cbz.decode", "cbz.prefetch_decode", "djvu.load_page", "djvu.render")}
        text = await run.text()
        rec["log_errors"] = [l for l in text.splitlines() if "ERROR" in l or "failed" in l.lower()][:10]

        await run.probe.press("START")
        await run.probe.mode(1)
        await asyncio.sleep(1.5)
        shutil.copytree(run.launch["sdmc_dir"], reopen_src)
        saved = expected
        rec["saved_position"] = saved
    finally:
        rec["stop1"] = await run.stop("run1")

    if saved is None:
        return
    run2 = Perf(session, rom, output, "perf2")
    run2.is_new_3ds = new3ds
    try:
        await run2.start(reopen_src, "run2")
        await asyncio.sleep(2.0)
        await run2.probe.press("A")
        await run2.probe.mode(0)
        ev, _ = await run2.wait_event(lambda e: e["stage"] == "first_present" and e["page"] == saved + 1, 120)
        pos = await run2.position()
        rec["reopen"] = {"position": pos, "first_present_ms": ev["us"] / 1000.0 if ev else None}
        chk.ok("reopen in a new process: saved page shown", ev is not None and pos == saved, (ev, pos))
    finally:
        rec["stop2"] = await run2.stop("run2")


async def main(args):
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    chk, rec = Check(), {"rom": str(args.rom)}
    params = StdioServerParameters(command=sys.executable, args=["-m", "azahar_mcp.server"], cwd=str(args.mcp_repo.resolve()))
    with (output / "mcp-server.log").open("w") as errors:
        async with stdio_client(params, errlog=errors) as (read, write):
            async with ClientSession(read, write) as session:
                await session.initialize()
                try:
                    await scenario(session, args.rom, output, chk, rec, not args.old3ds, args.book.resolve(), args)
                except Exception as exc:
                    import traceback
                    chk.ok("scenario completed without exception", False, f"{type(exc).__name__}: {exc}")
                    traceback.print_exc()
                try:
                    await session.call_tool("azahar_stop", {})
                except Exception:
                    pass
    rec["checks"] = chk.items
    (output / "result.json").write_text(json.dumps(rec, indent=2, default=str) + "\n")
    print(f"\n{len(chk.items) - len(chk.failed)}/{len(chk.items)} checks passed; evidence {output}")
    return 0 if not chk.failed else 1


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mcp-repo", type=Path, required=True)
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--output", type=Path, required=True)
    ap.add_argument("--book", type=Path, required=True)
    ap.add_argument("--old3ds", action="store_true")
    ap.add_argument("--paced", type=int, default=12, help="paced R turns (then up to 3 L)")
    ap.add_argument("--run", type=int, default=25, help="quick turns in the long run")
    ap.add_argument("--heap", type=int, default=30, help="extra paced turns for heap samples")
    sys.exit(asyncio.run(main(ap.parse_args())))
