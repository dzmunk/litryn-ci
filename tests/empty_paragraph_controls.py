#!/usr/bin/env python3
"""Optional isolated mutation checks for an empty paragraph that a key takes alone.

Build the session's text-edit corpus (an editor-profile build) with
CMAKE_EXPORT_COMPILE_COMMANDS=ON first. No mutated object enters a production target; each is
linked ahead of the archives in a separate copy of the corpus and must fail its named row with
ordinary exit 1.
"""

import argparse
import json
from pathlib import Path
import shlex
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    build = args.build.resolve()
    commands = json.loads((build / "compile_commands.json").read_text())
    mutations = [
        (
            "terminal-boundary",
            "edit_general_keys.c",
            "static span cut_alone(",
            "after->brace != before->brace ? after->brace",
            "after->brace != before->brace ? before->brace",
            # Delete the final empty paragraph after nested inline formatting. The mutant
            # leaves the blank line between the last wrapper and the end of the paginate.
            "case 1039: committed (0, reason 0)\n"
            "  want [\\paginate(s){\\strong{\\emph{A}}}\n]\n"
            "  got  [\\paginate(s){\\strong{\\emph{A}}\n\n}\n]",
        ),
        (
            "separation",
            "edit_general_keys.c",
            "static span cut_alone(",
            "span cut = {start, t.end};",
            "span cut = {start, after->edge};",
            # Backspace at the marker between A and B must leave two paragraphs.
            "case 1031: committed (0, reason 0)\n"
            "  want [\\paginate(s){A\n\nB}\n]\n"
            "  got  [\\paginate(s){AB}\n]",
        ),
        (
            "target-role",
            "edit_general_keys.c",
            "static litryn_result plan_empty(",
            ": LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START",
            # An emptied story accepts a collapsed text caret at its gap. A blank-line
            # target instead requires an actual marker, which the deletion removed: with
            # no place for the caret the edit is refused.
            ": LITRYN_AUTHORED_EDIT_POST_BLANKLINE",
            "case 1026: refused (0, reason 0)\n",
        ),
    ]
    with tempfile.TemporaryDirectory(prefix="empty-controls-", dir=build) as directory:
        output = Path(directory)
        for name, filename, function, before, after, assertion in mutations:
            original = root / "src" / filename
            source = original.read_text()
            start = source.index(function)
            end = source.index("\n}\n", start) + 3
            region = source[start:end]
            if region.count(before) != 1:
                raise RuntimeError(f"{name}: mutation no longer matches exactly once")
            mutated = output / (name + ".c")
            mutated.write_text(source[:start] + region.replace(before, after) + source[end:])
            obj = output / (name + ".o")
            command = next(c for c in commands if Path(c["file"]).resolve() == original)
            compile_args = shlex.split(command["command"])
            compile_args[compile_args.index(command["file"])] = str(mutated)
            compile_args[compile_args.index("-o") + 1] = str(obj)
            compile_args.append("-I" + str(root / "src"))
            subprocess.run(compile_args, cwd=command["directory"], check=True)
            link_args = shlex.split(
                (build / "CMakeFiles/litryn_session_text_edits_tests.dir/link.txt").read_text()
            )
            link_args = [s for s in link_args if not s.startswith("-Wl,--dependency-file=")]
            binary = output / name
            link_args[link_args.index("-o") + 1] = str(binary)
            link_args.insert(link_args.index("liblitryn_editing.a"), str(obj))
            subprocess.run(link_args, cwd=build, check=True)
            result = subprocess.run(
                [str(binary), "--keep-going"], cwd=root, capture_output=True, text=True, check=False
            )
            if result.returncode != 1 or assertion not in result.stderr:
                raise RuntimeError(f"{name}: unexpected exit {result.returncode}\n{result.stderr}")
            print(f"{name}: ordinary exit 1 at {assertion.splitlines()[0]}")


if __name__ == "__main__":
    main()
