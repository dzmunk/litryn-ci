#!/usr/bin/env python3
"""Opt-in, offline Unicode table maintenance. Requires Python 3 and sed, not CMake."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parent
proof = root.parent.parent / 'tests/unicode'
manifest = json.loads((proof / 'manifest.json').read_text())
assert manifest['unicode'] == '18.0.0' and manifest['uax14_revision'] == 57
names = ('LineBreak.txt', 'EastAsianWidth.txt', 'DerivedGeneralCategory.txt', 'emoji-data.txt')
for name in names:
    record = next(r for r in manifest['files'] if r['path'] == 'data/' + name)
    assert hashlib.sha256((proof / record['path']).read_bytes()).hexdigest() == record['sha256']
src = root / 'src'
data = proof / 'data'
filtered = subprocess.check_output(['sed', '-E', '-n', '-f', str(src / 'extract_data.sed'), str(data / 'LineBreak.txt')])
expanded = subprocess.check_output(['sed', '-E', '-f', str(src / 'expand_single.sed')], input=filtered)
table = subprocess.check_output([sys.executable, "-B", str(src / 'generate_linebreakdata.py')], input=expanded)
header = b''.join((data / 'LineBreak.txt').read_bytes().splitlines(keepends=True)[:2])
(src / 'linebreakdata.c').write_bytes((src / 'linebreakdata1.tmpl').read_bytes() + header + table)
for script, inputs, output in (
    ('generate_linebreak_aux.py', ('DerivedGeneralCategory.txt', 'LineBreak.txt', 'emoji-data.txt'), 'linebreakauxdata.c'),
    ('generate_east_asian_width.py', ('EastAsianWidth.txt', 'LineBreak.txt'), 'eastasianwidthdata.c'),
):
    result = subprocess.check_output([sys.executable, "-B", str(src / script), *(str(data / name) for name in inputs)])
    (src / output).write_bytes(result)
print('Regenerated three Unicode-18 tables using retained upstream generators; review/update dependency manifest hashes.')
