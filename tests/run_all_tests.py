"""Run host suites with a private build directory per worker."""
from concurrent.futures import ThreadPoolExecutor, as_completed
import argparse
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

# char is unsigned on the console. Set here too for the runners that do not
# source test_build.sh.
os.environ['CXXFLAGS'] = os.environ.get('CXXFLAGS', '') + ' -funsigned-char'
root = Path(__file__).resolve().parent
scripts = sorted(p for p in root.glob('test_*.sh') if p.name != 'test_build.sh')
parser = argparse.ArgumentParser()
parser.add_argument('suite', nargs='?', choices=('host', 'fast', 'integration', 'runner'), default='host')
suite = parser.parse_args().suite
# Small opt-in sets. The default still discovers every test, including new ones,
# except the slow check of this runner: use 'runner' after changing the runner.
groups = {
    'fast': """app_flow_utils book_switch_utils book_xml_text_emit bug_regressions
        browser_job_queue_utils home_suspend reader_preparation_error reader_relayout_state
        page_cache_codec epub_ncx_parser mobi_record_decode
        text_layout_utils text_wrap_utils utf8_utils shutdown_persistence""",
    'integration': """book_parser_debug book_parser_integration djvu_document
        epub_html_rendering epub_parser_integration epub_page_cache mobi_page_cache
        cbz_archive cbz_decode cbz_source_reuse folder_cover_jobs library_metadata
        home_suspend reader_preparation_error book_switch_utils shutdown_persistence
        prefs_deferred_write cover_mupdf_decode library_metadata_mupdf mupdf_stream_seek
        mupdf_wide_render pdf_cover""",
    'runner': 'host_test_runner',
}
if suite in groups:
    scripts = [root / f'test_{name}.sh' for name in groups[suite].split()]
    for script in scripts:
        if not script.is_file():
            sys.exit(f'Missing {suite} test: {script.name}')
else:
    scripts = [p for p in scripts if p.stem != 'test_host_test_runner']

jobs = int(os.environ.get('DSLIBRIS_TEST_JOBS', min(4, os.cpu_count() or 1)))
if jobs < 1:
    sys.exit('DSLIBRIS_TEST_JOBS must be positive')

# Keep the expensive DjVu archive on one worker. Other suites can start
# while it builds. A serial run retains the original alphabetical order.
djvu = {'test_book_parser_debug', 'test_book_parser_integration', 'test_djvu_document'}
shared = [p for p in scripts if jobs > 1 and p.stem in djvu]
batches = ([shared] if shared else []) + [[p] for p in scripts if p not in shared]
worker = threading.local()
running = set()
running_lock = threading.Lock()
stopping = threading.Event()


def run_batch(batch):
    if not hasattr(worker, 'tmp'):
        worker.tmp = tempfile.mkdtemp(prefix='worker-', dir=os.environ['TMPDIR'])
    results = []
    for script in batch:
        start = time.monotonic()
        env = dict(os.environ, TMPDIR=worker.tmp)
        coverage = env.pop('DSLIBRIS_COVERAGE_DIR', None)
        if coverage:
            directory = Path(coverage) / script.stem
            (directory / 'bin').mkdir(parents=True)
            env['DSLIBRIS_COVERAGE_BIN'] = str(directory / 'bin')
            env['LLVM_PROFILE_FILE'] = str(directory / '%p-%m.profraw')
        if stopping.is_set():
            break
        proc = subprocess.Popen(['bash', str(script)], cwd=root.parent, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        with running_lock:
            running.add(proc)
        try:
            out, err = proc.communicate()
        finally:
            with running_lock:
                running.discard(proc)
        result = subprocess.CompletedProcess(proc.args, proc.returncode, out, err)
        if coverage:
            # Save the exact executable before another suite (e.g. debug vs
            # release parser) can overwrite it. Leave shared objects in place.
            out = Path(worker.tmp) / '3dslibris-tests'
            for path in out.rglob('*'):
                if path.is_file() and path.stat().st_mode & 0o111:
                    target = directory / 'bin' / path.relative_to(out)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    path.rename(target)
        results.append((script.stem, result, time.monotonic() - start))
    return results


passed = skipped = 0
failures = []
skip_notes = []
pool = ThreadPoolExecutor(max_workers=jobs)
try:
    for future in as_completed([pool.submit(run_batch, batch) for batch in batches]):
        for name, result, elapsed in future.result():
            sys.stdout.buffer.write(result.stdout)
            if result.returncode == 0:
                status = 'PASS'
                passed += 1
            elif result.returncode == 77:
                status = 'SKIP'
                skipped += 1
                reason = next((l.strip() for l in result.stdout.decode(errors='replace').splitlines()
                               if l.strip().startswith('SKIP')), 'no reason printed')
                skip_notes.append(f'{name}: {reason}')
            else:
                status = 'FAIL'
                failures.append(name)
                sys.stdout.buffer.writelines(result.stderr.splitlines(True)[:5])
            print(f'  {status}  {name} ({elapsed:.1f}s)', flush=True)
    pool.shutdown()
except KeyboardInterrupt:
    stopping.set()
    pool.shutdown(wait=False, cancel_futures=True)
    with running_lock:
        for proc in list(running):
            proc.terminate()
    print('\nInterrupted', file=sys.stderr)
    sys.exit(130)

print(f'\nResults: {passed}/{len(scripts)} passed, {len(failures)} failed, {skipped} skipped')
if skip_notes:
    print('SKIPPED tests (not run):', *skip_notes, sep='\n  - ')
if failures:
    print('Failed tests:', *failures, sep='\n  - ')
    sys.exit(1)
