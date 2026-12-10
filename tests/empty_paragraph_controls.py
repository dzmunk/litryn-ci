#!/usr/bin/env python3
"""Optional isolated mutation checks for bounded empty-Paragraph correction.

Build the normal action tests with CMAKE_EXPORT_COMPILE_COMMANDS=ON first.
No mutated object enters a production target; each is linked ahead of the archives
in a separate executable and must fail a named assertion with ordinary exit 1.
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
            "authored_edit_structure.c",
            "correction_boundary_start(",
            "*start = position;",
            "*start = position + record->as.node.length;",
            "transition.new_length == expected_length",
        ),
        (
            "separation",
            "authored_edit_structure.c",
            "litryn_authored_paragraph_correction_stage(",
            "if (need_separator)",
            "if (false && need_separator)",
            "post.start == expected_post",
        ),
        (
            "target-role",
            "authored_edit_structure.c",
            "litryn_authored_paragraph_correction_stage(",
            "kind = LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START;",
            "kind = LITRYN_AUTHORED_EDIT_POST_TEXT;",
            "tagged.kind == LITRYN_AUTHORED_EDIT_POST_PARAGRAPH_START",
        ),
        (
            "unicode-boundary",
            "editor_action.c",
            "litryn_editor_paragraph_correction_plan_create(",
            "boundary.outcome != LITRYN_EDITOR_DELETE_EDGE",
            "(false && boundary.outcome != LITRYN_EDITOR_DELETE_EDGE)",
            "disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED",
        ),
        (
            "marker-comment",
            "authored_edit_structure.c",
            "correction_marker(",
            "record->as.node.kind == LITRYN_SYNTAX_COMMENT",
            "(false && record->as.node.kind == LITRYN_SYNTAX_COMMENT)",
            "disposition == LITRYN_AUTHORED_EDIT_UNSUPPORTED",
        ),
    ]
    with tempfile.TemporaryDirectory(prefix="litryn-empty-controls-") as directory:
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
                (build / "CMakeFiles/litryn_editor_action_tests.dir/link.txt").read_text()
            )
            link_args = [s for s in link_args if not s.startswith("-Wl,--dependency-file=")]
            binary = output / name
            link_args[link_args.index("-o") + 1] = str(binary)
            link_args.insert(link_args.index("liblitryn_editing.a"), str(obj))
            subprocess.run(link_args, cwd=build, check=True)
            result = subprocess.run(
                [str(binary), "--paragraph-backward"], capture_output=True, text=True, check=False
            )
            if result.returncode != 1 or assertion not in result.stderr:
                raise RuntimeError(f"{name}: unexpected exit {result.returncode}\n{result.stderr}")
            print(f"{name}: ordinary exit 1 at {assertion}")


if __name__ == "__main__":
    main()
