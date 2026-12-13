#!/usr/bin/env python3
"""Union LLVM LCOV locations after matching each suite with its own binaries."""
from collections import defaultdict
from pathlib import Path
import json
import subprocess
import sys

profiles, report, profdata, cov = sys.argv[1:]
report = Path(report)
omitted = []
locations = defaultdict(lambda: {'lines': {}, 'branches': {}, 'functions': {}})
ignore = r'/(tests|third_party|build/coverage-host|source/expat|source/core/stb_image_impl\.cpp)'
with (report / 'llvm-cov-diagnostics.txt').open('w') as log:
    for suite in sorted(Path(profiles).iterdir()):
        raw = sorted(suite.glob('*.profraw'))
        objects = sorted(p for p in (suite / 'bin').rglob('*') if p.is_file())
        if not raw or not objects:
            omitted.append(suite.name)
            continue
        # Most scripts produce one binary. Multi-variant scripts prefix
        # profiles with the executable name to isolate incompatible mappings.
        groups = [(suite.name, raw, objects)]
        if len(objects) > 1:
            variants = [(obj.name, [p for p in raw if p.name.startswith(obj.name + '-')], [obj])
                        for obj in objects]
            if any(matches for _, matches, _ in variants):
                if not all(matches for _, matches, _ in variants) or sum(
                        len(matches) for _, matches, _ in variants) != len(raw):
                    sys.exit(f'Unpaired coverage data in {suite.name}')
                groups = variants
        for label, profiles_for_group, binaries in groups:
            data = suite / (label + '.profdata')
            subprocess.run([profdata, 'merge', '-sparse', *profiles_for_group, '-o', data], check=True)
            args = [cov, 'export', '-format=lcov', '-instr-profile', data,
                    '-ignore-filename-regex', ignore]
            for obj in binaries:
                args.extend(['-object', obj])
            result = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                    text=True)
            if result.stderr:
                print(label, result.stderr.strip(), file=log, flush=True)
            result.check_returncode()
            for row in result.stdout.splitlines():
                kind, _, value = row.partition(':')
                if kind == 'SF':
                    file = locations[value]
                    continue
                if kind == 'DA':
                    key, count = value.split(',')[:2]
                    metric = 'lines'
                elif kind == 'FNDA':
                    count, key = value.split(',', 1)
                    metric = 'functions'
                elif kind == 'BRDA':
                    key, count = value.rsplit(',', 1)
                    metric = 'branches'
                else:
                    continue
                # A location shared by multiple test binaries counts only once.
                file[metric][key] = file[metric].get(key, False) or count not in ('-', '0')

if not locations:
    sys.exit('No LLVM coverage records found')
files = []
with (report / 'llvm-cov-report.txt').open('w') as output:
    print('File\tLines\tBranches\tFunctions (covered/total)', file=output)
    for name, metrics in sorted(locations.items()):
        summary = {k: {'count': len(v), 'covered': sum(v.values())}
                   for k, v in metrics.items()}
        files.append({'filename': name, 'summary': summary})
        print(name, *(f"{v['covered']}/{v['count']}" for v in summary.values()),
              sep='\t', file=output)
(report / 'llvm-cov-summary.json').write_text(json.dumps(
    {'type': '3dslibris.lcov-union', 'omitted': omitted, 'data': [{'files': files}]}))
