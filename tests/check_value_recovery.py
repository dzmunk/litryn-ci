#!/usr/bin/env python3
"""Build a test-only premature-restart mutant from a configured native build.

Requires built litryn_syntax_revision_tests and compile_commands.json. Leaves the
production source/archive untouched. This is a compiler mutation control, not a
second parser configuration or a normal runtime dependency.
"""

import argparse
import json
import pathlib
import shlex
import shutil
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("build_dir", type=pathlib.Path)
args = parser.parse_args()
build = args.build_dir.resolve()
repo = pathlib.Path(__file__).resolve().parent.parent
original = (repo / "src/parser.c").read_text()
mutant = original
for condition in (
    "need_separator || !lua_value_ahead(p->cursor)",
    "separator || record || !lua_value_ahead(p->cursor)",
):
    decision = "(restart(p, &p->cursor) && (" + condition + "))"
    if mutant.count(decision) != 1:
        raise SystemExit("restart shape changed: update the named mutation deliberately")
    mutant = mutant.replace(decision, "restart(p, &p->cursor)")

with tempfile.TemporaryDirectory(prefix="litryn-recovery-control-") as directory:
    root = pathlib.Path(directory)
    (root / "parser.c").write_text(mutant)
    commands = json.loads((build / "compile_commands.json").read_text())
    command = next(c for c in commands if pathlib.Path(c["file"]) == repo / "src/parser.c")
    compile_args = shlex.split(command["command"])
    compile_args[compile_args.index("-o") + 1] = str(root / "parser.c.o")
    compile_args[compile_args.index("-c") + 1] = str(root / "parser.c")
    # Avoid touching the production dependency file as well as the object.
    if "-MF" in compile_args:
        compile_args[compile_args.index("-MF") + 1] = str(root / "parser.d")
    compile_args.append("-I" + str(repo / "src"))
    subprocess.run(compile_args, cwd=command["directory"], check=True)
    archive = root / "control.a"
    shutil.copyfile(build / "liblitryn_core.a", archive)
    subprocess.run(["ar", "r", str(archive), str(root / "parser.c.o")], check=True)
    link = shlex.split((build / "CMakeFiles/litryn_syntax_revision_tests.dir/link.txt").read_text())
    link = [
        str(archive) if x == "liblitryn_core.a" else x
        for x in link
        if not x.startswith("-Wl,--dependency-file=")
    ]
    link[link.index("-o") + 1] = str(root / "test")
    subprocess.run(link, cwd=build, check=True)
    result = subprocess.run([str(root / "test")], capture_output=True)
    if (
        result.returncode != 1
        or b"valid multiline Lua ownership assertion failed" not in result.stderr
    ):
        raise SystemExit("control did not fail the intended assertion with ordinary exit 1")
    print("Premature restart: named multiline ownership assertion, ordinary exit 1")
