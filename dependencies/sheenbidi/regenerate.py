#!/usr/bin/env python3
"""Opt-in offline dependency maintenance, never called by CMake.

Build the retained upstream C++ generator and reproduce its eight runtime files.
Default verifies; --write replaces only those generated files. Requires a C++14
compiler for maintenance, not for ordinary Litryn builds or conformance probes.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

root = Path(__file__).resolve().parent
repo = root.parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cxx', default='c++')
parser.add_argument('--write', action='store_true')
args = parser.parse_args()
manifest = json.loads((repo / 'tests/unicode/manifest.json').read_text())
assert manifest['unicode'] == '18.0.0'
for record in manifest['files']:
    if record['path']:
        data = (repo / 'tests/unicode' / record['path']).read_bytes()
        assert hashlib.sha256(data).hexdigest() == record['sha256'], record['path']
sources = sorted((root / 'Tools').rglob('*.cpp'))
with tempfile.TemporaryDirectory(prefix='litryn-sheenbidi-') as directory:
    work = Path(directory)
    generator = work / 'generator'
    subprocess.run([args.cxx, '-std=c++14', '-O2', '-I', str(root / 'Tools'),
                    '-I', str(root / 'Source'), '-I', str(root / 'Headers'),
                    *map(str, sources), '-o', str(generator)], check=True)
    output = work / 'output'
    output.mkdir()
    subprocess.run([str(generator), str(repo / 'tests/unicode/data'), str(output)],
                   input=b'', check=True)
    files = sorted(output.glob('*'))
    assert len(files) == 8
    for path in files:
        target = root / 'Source/Data' / path.name
        if args.write:
            shutil.copyfile(path, target)
        else:
            assert path.read_bytes() == target.read_bytes(), path.name
        print(path.name, hashlib.sha256(path.read_bytes()).hexdigest())
