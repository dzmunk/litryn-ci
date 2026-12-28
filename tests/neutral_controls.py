"""Isolated neutral-parser mutants; never modify the worktree or production archive.

Usage: python3 tests/neutral_controls.py BUILD OUTPUT_DIRECTORY
Build litryn_neutral_parser_tests with exported compile commands first.
"""

import json
from pathlib import Path
import shlex
import subprocess
import sys

repo = Path(__file__).resolve().parent.parent
build = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
out.mkdir(parents=True, exist_ok=True)
commands = json.loads((build / "compile_commands.json").read_text())
# Each mutant must fail its designated assertion with ordinary exit 1.
mutants = [
    (
        "bom",
        "parser.c",
        [
            (
                "if (old_start == 0 && first_byte == 0xef && t->new_length >= 3)",
                "if (false && old_start == 0 && first_byte == 0xef && t->new_length >= 3)",
            )
        ],
        "--bom",
        "!f.tree->neutral_work.local",
    ),
    (
        "raw",
        "parser.c",
        [("!cp->as.checkpoint.neutral_raw", "false")],
        "--deletion-contract",
        "status == LITRYN_OK",
    ),
    (
        "endpoint",
        "parser.c",
        [
            (
                "if (deletion && change.old_length >= raw_length - retained_prefix)",
                "if (false && deletion && change.old_length >= raw_length - retained_prefix)",
            )
        ],
        "--deletion-contract",
        "status == LITRYN_OK",
    ),
    (
        "suffix",
        "parser.c",
        [
            (
                "record.as.node.length = new_raw_length;",
                "record.as.node.length = new_raw_length + (deletion ? 1u : 0u);",
            )
        ],
        "--deletion-contract",
        "litryn_syntax_evidence_validate",
    ),
    (
        "publication",
        "token_store.c",
        [
            ("u->new_publication != stream->publication", "false"),
            ("u->new_publication != u->old_publication + 1", "false"),
        ],
        "--deletion-contract",
        "result == (fault == 0 ?",
    ),
    (
        "stale",
        "parser.c",
        [
            (
                "*neutral = state.neutral && children ==",
                "*neutral = (state.neutral || litryn_source_revision(p->cursor.source.source) > 1) && children ==",
            )
        ],
        "--deletion-contract",
        "f->tree->neutral_work.local == local",
    ),
]
for name, filename, replacements, mode, expected in mutants:
    source = repo / "src" / filename
    text = source.read_text()
    for before, after in replacements:
        assert text.count(before) == 1, (name, before)
        text = text.replace(before, after, 1)
    path = out / (name + ".c")
    path.write_text(text)
    command = next(c for c in commands if Path(c["file"]) == source)
    args = shlex.split(command["command"])
    args[args.index("-c") + 1] = str(path)
    args[args.index("-o") + 1] = str(out / (name + ".o"))
    args.append("-I" + str(repo / "src"))
    subprocess.run(args, cwd=build, check=True)
    link = shlex.split((build / "CMakeFiles/litryn_neutral_parser_tests.dir/link.txt").read_text())
    link = [arg for arg in link if not arg.startswith("-Wl,--dependency-file=")]
    link[link.index("-o") + 1] = str(out / name)
    # Override only this TU; all other production objects come from the same build.
    link.insert(link.index("liblitryn_core.a"), str(out / (name + ".o")))
    subprocess.run(link, cwd=build, check=True)
    result = subprocess.run([str(out / name), mode], capture_output=True, text=True)
    (out / (name + ".log")).write_text(
        result.stdout + result.stderr + f"\nexit={result.returncode}\n"
    )
    assert (
        result.returncode == 1 and "check failed:" in result.stderr and expected in result.stderr
    ), (name, result.returncode, result.stderr[-1500:])
    print(name, "ordinary exit 1:", expected)
