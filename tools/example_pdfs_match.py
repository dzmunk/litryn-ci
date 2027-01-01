#!/usr/bin/env python3
"""Every bundled example typesets to the same bytes with two builds of `litryn`.

example_pdfs_match.py REFERENCE CANDIDATE
    compiles each examples/**/*.litryn with both CLIs (from its own folder, its Lua allowed)
    and requires the same exit status and, where a PDF is written, byte-identical PDFs. A file
    that only another includes is refused alike by both. Prints one line per difference and the
    counts; exits 1 on any difference or when no example wrote a PDF.
"""

import argparse
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def compile_pdf(litryn: Path, source: Path, output: Path) -> int:
    return subprocess.run(
        [str(litryn), "compile", source.name, "--evaluate", "-o", str(output)],
        check=False,
        cwd=source.parent,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        timeout=600,
    ).returncode


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    reference, candidate = args.reference.resolve(), args.candidate.resolve()
    same = refused = differ = 0
    with tempfile.TemporaryDirectory(prefix="litryn-example-pdfs-") as tmp:
        for source in sorted((ROOT / "examples").rglob("*.litryn")):
            name = source.relative_to(ROOT).as_posix()
            a = Path(tmp) / "reference.pdf"
            b = Path(tmp) / "candidate.pdf"
            a.unlink(missing_ok=True)
            b.unlink(missing_ok=True)
            status_a = compile_pdf(reference, source, a)
            status_b = compile_pdf(candidate, source, b)
            if status_a != status_b:
                print(f"DIFFER {name}: exit {status_a} against {status_b}")
                differ += 1
            elif a.exists() != b.exists() or (a.exists() and a.read_bytes() != b.read_bytes()):
                print(f"DIFFER {name}: the PDFs differ")
                differ += 1
            elif a.exists():
                same += 1
            else:
                refused += 1
    print(f"identical {same}, refused alike {refused}, different {differ}")
    return 1 if differ or same == 0 else 0


if __name__ == "__main__":
    sys.exit(main())
