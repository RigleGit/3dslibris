#!/usr/bin/env python3
"""Benchmark Spanish justified EPUB composition through real Azahar MCP.

Each repetition parses a new cold fixture, then reopens its persistent cache in a
new emulator process. Timing values are emulator observations, not hardware timings.
"""
import argparse
import asyncio
import hashlib
import json
import os
import re
import shutil
import sys
import time
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
import changes_lib as lib
from font_size_regression import Layout, Probe
from mcp import ClientSession
from mcp.client.stdio import StdioServerParameters, stdio_client

BASE = '3ds/3dslibris'
SIZES = {'small': 16, 'medium': 100, 'large': 400}
TEXT = ('La extraordinaria responsabilidad de investigadores internacionales explica '
        'circunstancias desconocidas y transformaciones profundamente significativas. '
        'Una conversación tranquila entre vecinos revela posibilidades diferentes '
        'para comprender cuidadosamente los acontecimientos de nuestra comunidad.')
PREP = re.compile(r'EPUB preparation done pages=(\d+) parse_ms=(\d+) cache_ms=(\d+) total_ms=(\d+) saved=(\d+)')


def stage(dest, size, hyph):
    app = dest / BASE
    (app / 'book').mkdir(parents=True)
    for name in ('font', 'hyph'):
        shutil.copytree(ROOT / 'sdmc' / BASE / name, app / name)
    (app / '3dslibris.xml').write_text(
        '<?xml version="1.0"?><dslibris><screen colorMode="0" flip="0" landscape="0"/>'
        '<font size="12"/><paragraph indent="0" spacing="0" textAlign="2" hyphenation="%d"/>'
        '<option swapshoulder="0" time24h="1" showTimeRemaining="0" browserView="gallery" '
        'fixedLayoutRtl="0" fixedLayoutWideTopScreen="0" circlePadPageTurn="0" librarySortMode="0" '
        'disableEbookImages="0"/><books path="sdmc:/3ds/3dslibris/book" reopen="0"/></dslibris>' % hyph,
        encoding='utf-8')
    body = ''.join('<p>Parrafo %04d. %s</p>' % (i, TEXT) for i in range(SIZES[size]))
    with zipfile.ZipFile(app / 'book/justified.epub', 'w') as z:
        z.writestr('mimetype', 'application/epub+zip', compress_type=zipfile.ZIP_STORED)
        z.writestr('META-INF/container.xml', '<container xmlns="urn:oasis:names:tc:opendocument:xmlns:container" version="1.0"><rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles></container>')
        z.writestr('content.opf', '<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="id"><metadata xmlns:dc="http://purl.org/dc/elements/1.1/"><dc:identifier id="id">justify-%s</dc:identifier><dc:title>Justify benchmark</dc:title><dc:language>es</dc:language></metadata><manifest><item id="body" href="body.xhtml" media-type="application/xhtml+xml"/></manifest><spine><itemref idref="body"/></spine></package>' % size)
        z.writestr('body.xhtml', '<html xmlns="http://www.w3.org/1999/xhtml" xml:lang="es"><head><title>Justify benchmark</title></head><body>%s</body></html>' % body)
    # Cache identity includes source timestamps. Use whole seconds so the
    # emulator and copied SD agree even when timestamp precision differs.
    for item in app.rglob('*'):
        if item.is_file():
            os.utime(item, (1700000000, 1700000000))
    return dest


def token_stats(tokens):
    # The raw tokens are retained for offline inspection; counts are not pixel widths.
    return {'length': len(tokens), 'hash': lib.page_hash(tokens),
            'soft_wraps': tokens.count(0x11000e), 'newlines': tokens.count(10),
            'spaces': tokens.count(32), 'justify_markers': tokens.count(0x11000d),
            'tokens': tokens}


def log_lines(path):
    return path.read_text(encoding='utf-8', errors='replace').splitlines() if path.exists() else []


class Reader(lib.Session):
    async def raw(self, address, size):
        # The MCP transport caps each memory read at 4096 bytes.
        data = bytearray()
        for start in range(0, size, 4096):
            data.extend(await super().raw(address + start, min(4096, size - start)))
        return bytes(data)


async def run_process(probe, mem, rom, source, out, tag, screenshot):
    launched = None
    result = {'tag': tag, 'status': 'error'}
    try:
        launched = await probe.call('azahar_launch', rom_path=str(rom), source_sdmc=str(source), sdmc_mode='copy',
                                    app_logs={'app_log': f'{BASE}/3dslibris.log'}, log_archive_dir=str(out / ('logs-' + tag)))
        if not launched.get('has_elf') or not launched.get('has_mailbox'):
            raise RuntimeError('ELF/mailbox integration unavailable')
        result['sdmc_dir'] = launched['sdmc_dir']
        await probe.mode(1, timeout=120)
        path = Path(launched['sdmc_dir']) / BASE / '3dslibris.log'
        # Let the browser settle before starting the timer. Opening while
        # metadata is still being indexed can change the language cache key.
        await asyncio.sleep(1.25)
        before = len(log_lines(path))
        t0 = time.monotonic()
        await probe.press('A')
        await probe.mode(0, timeout=600)
        result['open_wall_ms'] = round((time.monotonic() - t0) * 1000)
        await asyncio.sleep(0.2)
        book = await mem.book()
        if not book:
            raise RuntimeError('Reader book pointer is null')
        _, count = await mem.pages(book)
        if count <= 0:
            raise RuntimeError('Reader contains no pages')
        tokens = await mem.page_at(book, 0)
        text = ''.join(chr(c) for c, _ in lib.decode_page(tokens) if c is not None)
        if 'Parrafo' not in text:
            raise RuntimeError('Expected fixture content absent from first page')
        result['page_count'] = count
        result['first_page'] = token_stats(tokens)
        result['resident_cache_reader'] = bool(await mem.u32(book + mem.t.at('Book', 'reflow_cache_reader_')))
        if screenshot:
            paths = await probe.call('azahar_screenshot', split=True, backend='rpc')
            for screen in ('top', 'bottom'):
                shutil.copyfile(paths[screen], out / f'{tag}-{screen}.png')
        lines = log_lines(path)[before:]
        result['log_excerpt'] = [line for line in lines if 'EPUB preparation done' in line or 'page cache hit' in line or 'CACHE IO' in line]
        timings = [PREP.search(line) for line in lines]
        timings = [m for m in timings if m]
        if timings:
            result['preparation'] = dict(zip(('pages', 'parse_ms', 'cache_ms', 'total_ms', 'saved'), map(int, timings[-1].groups())))
        result['cache_hit_log'] = any('CACHE IO load' in line for line in lines) and not timings
        result['heap_samples'] = [int(n) for line in lines for n in re.findall(r'heap_used=(\d+)', line)]
        if not result['first_page']['soft_wraps']:
            raise RuntimeError('No justified lines on first page')
        if tag.endswith('-cold'):
            # Some server versions discard the session SD on stop. Preserve
            # this fixture's cache together with its original book and prefs.
            shutil.copytree(Path(launched['sdmc_dir']) / BASE, source / BASE,
                            dirs_exist_ok=True, ignore=shutil.ignore_patterns('*.log'))
        result['status'] = 'ok'
    finally:
        if launched is not None:
            stop = await probe.call('azahar_stop', label=tag)
            result['stop'] = stop
            if stop.get('status') != 'stopped' or stop.get('returncode') != 0:
                raise RuntimeError('Unclean emulator stop: %s' % stop)
    return result


async def main(args):
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=False)
    rom = args.rom.resolve()
    if not rom.is_file() or not rom.with_suffix('.elf').is_file():
        raise RuntimeError('ROM and adjacent matching ELF are required')
    report = {'label': args.label, 'rom': str(rom), 'rom_sha256': hashlib.sha256(rom.read_bytes()).hexdigest(),
              'elf_sha256': hashlib.sha256(rom.with_suffix('.elf').read_bytes()).hexdigest(), 'cases': [], 'status': 'error'}
    params = StdioServerParameters(command=sys.executable, args=['-m', 'azahar_mcp.server'], cwd=str(args.mcp_repo.resolve()))
    probe = None
    try:
        with (out / 'mcp-server.log').open('w') as errors:
            async with stdio_client(params, errlog=errors) as (read, write):
                async with ClientSession(read, write) as session:
                    await session.initialize()
                    probe = Probe(session, out, Layout(rom.with_suffix('.elf')))
                    mem = Reader(probe, lib.Types(rom.with_suffix('.elf')))
                    sizes = args.sizes or (['small'] if args.quick else list(SIZES))
                    hyphens = args.hyphenation if args.hyphenation is not None else ([0] if args.quick else [0, 1])
                    repeats = args.repeats if args.repeats is not None else (1 if args.quick else 5)
                    for size in sizes:
                        for hyph in hyphens:
                            for rep in range(repeats):
                                case = {'size': size, 'hyphenation': hyph, 'repeat': rep + 1}
                                report['cases'].append(case)
                                tag = '%s-%s-h%d-r%d' % (args.label, size, hyph, rep + 1)
                                print(tag, flush=True)
                                source = stage(out / ('source-' + tag), size, hyph)
                                cold = await run_process(probe, mem, rom, source, out, tag + '-cold', rep == 0)
                                case['cold'] = cold
                                cache = list((source / BASE / 'cache').rglob('*.epc'))
                                if not cache or not cold.get('preparation') or cold['preparation']['saved'] != 1:
                                    raise RuntimeError('Cold run did not prepare and save persistent EPUB cache')
                                warm = await run_process(probe, mem, rom, source, out, tag + '-warm', False)
                                case['warm'] = warm
                                if not warm['resident_cache_reader'] or not warm['cache_hit_log'] or warm['page_count'] != cold['page_count'] or warm['first_page']['hash'] != cold['first_page']['hash']:
                                    raise RuntimeError('Warm cache hit or page roundtrip verification failed')
                                (out / 'progress.json').write_text(json.dumps(report, indent=2, default=str))
                                print('  cold %s; warm cache verified' % cold['preparation'], flush=True)
        report['status'] = 'passed'
    except Exception as exc:
        report['error'] = '%s: %s' % (type(exc).__name__, exc)
        import traceback
        traceback.print_exc()
    finally:
        if probe:
            (out / 'calls.json').write_text(json.dumps(probe.calls, indent=2, default=str) + '\n')
        (out / 'summary.json').write_text(json.dumps(report, indent=2, default=str) + '\n')
    print('Result: %s; evidence: %s' % (report['status'], out), flush=True)
    return 0 if report['status'] == 'passed' else 1


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--mcp-repo', type=Path, default=ROOT.parent / 'azahar-mcp')
    p.add_argument('--rom', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--label', default='current')
    p.add_argument('--repeats', type=int)
    p.add_argument('--quick', action='store_true')
    p.add_argument('--sizes', nargs='+', choices=list(SIZES))
    p.add_argument('--hyphenation', nargs='+', type=int, choices=[0, 1])
    args = p.parse_args()
    if args.repeats is not None and args.repeats < 1:
        p.error('--repeats must be positive')
    sys.exit(asyncio.run(main(args)))
