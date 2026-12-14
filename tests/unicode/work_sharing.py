"""Generate isolated full-pair regression TUs using a configured native Makefiles build.

This is a differential work reference, not an independent Unicode implementation.
Only the pair-call gate and the already-proved endpoint seam shortcut are removed.
Normal production archives are read, never modified.
"""

import argparse
import json
from pathlib import Path
import re
import shlex
import subprocess
import sys

repo = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument(
    "build", type=Path, help="built native tree with compile_commands.json/link.txt"
)
parser.add_argument("output", type=Path, help="scratch directory for all generated artifacts")
parser.add_argument("--controls", action="store_true", help="compile/run named semantic mutants")
parser.add_argument(
    "--backend-trap", action="store_true", help="link the optional trapped utf8proc"
)
parser.add_argument(
    "--smoke", action="store_true", help="run small comparisons after generation/linking"
)
options = parser.parse_args()
build, out = options.build.resolve(), options.output.resolve()


def fail(message):
    raise RuntimeError(message)


def read(path):
    if not path.is_file():
        fail(f"missing {path}; configure/build the native tests with exported compile commands")
    return path.read_text()


def replace_one(text, before, after, site):
    count = text.count(before)
    if count != 1:
        fail(
            f"{site}: expected exactly one semantic site, found {count}; "
            "review the current stream before updating the transformation"
        )
    return text.replace(before, after, 1)


def compile_file(path, obj, like, extra=()):
    entries = [c for c in commands if Path(c["file"]).resolve() == repo / like]
    if len(entries) != 1:
        fail(f"compile_commands.json: expected one entry for {like}, found {len(entries)}")
    entry = entries[0]
    args = list(entry["arguments"]) if "arguments" in entry else shlex.split(entry["command"])
    args[args.index("-c") + 1] = str(path)
    args[args.index("-o") + 1] = str(obj)
    args += [
        "-I" + str(repo / "src"),
        "-I" + str(repo / "tests"),
        "-I" + str(repo / "dependencies/utf8proc"),
        *extra,
    ]
    subprocess.run(args, cwd=entry["directory"], check=True)


def symbols(path):
    # CMAKE_NM follows the actual toolchain, including its LTO-aware wrapper when set.
    text = subprocess.check_output([nm, "-g", "--defined-only", str(path)], text=True)
    return {line.split()[-1] for line in text.splitlines() if len(line.split()) >= 3}


def verify_symbols(path, expected, forbidden_calls=()):
    actual = symbols(path)
    # Clang ASan emits this common runtime bookkeeping symbol, not a stream export.
    actual.discard("___asan_globals_registered")
    actual -= {"__odr_asan_gen_" + name for name in expected}
    undefined = subprocess.check_output([nm, "-g", "--undefined-only", str(path)], text=True)
    leaked_calls = {line.split()[-1] for line in undefined.splitlines() if line.split()} & set(
        forbidden_calls
    )
    if leaked_calls:
        fail(f"{path.name}: internal calls escaped symbol isolation: {sorted(leaked_calls)}")
    if actual != expected:
        fail(
            f"{path.name}: incomplete symbol isolation; missing {sorted(expected - actual)}, "
            f"unexpected {sorted(actual - expected)}"
        )


# The harness compiles with this target's flags and takes its link line without the target's own
# harness object (cmake/Tests.cmake; never built itself).
HARNESS_TARGET = "litryn_unicode_work_sharing"
# The session's text-edit corpus (cmake/EditorHost.cmake), relinked with the reference stream:
# built where the editor host is, its link line read from the build.
SESSION_TARGET = "litryn_session_text_edits_tests"


def link(name, objects, harness=False, replacement=True):
    target = HARNESS_TARGET if harness else SESSION_TARGET
    args = shlex.split(read(build / f"CMakeFiles/{target}.dir/link.txt"))
    args = [a for a in args if not a.startswith("-Wl,--dependency-file=")]
    if harness:
        args.append("-Wl,--wrap=litryn_allocate")
        args = [a for a in args if not a.endswith("/work_sharing.c.o")]
    if options.backend_trap:
        trap = build / "tests/unicode/liblitryn_probe_utf8proc.a"
        if not trap.is_file():
            fail("backend trap requires a built LITRYN_BUILD_UNICODE_PROBE=ON configuration")
        args[args.index("liblitryn_utf8proc.a")] = str(trap)
    args[args.index("-o") + 1] = str(out / name)
    index = args.index("liblitryn_editing.a")
    args[index:index] = [str(o) for o in objects]
    # Link maps prove the integrated TU supplies the stream and the archive copy stays out.
    args.append("-Wl,-Map=" + str(out / (name + ".map")))
    subprocess.run(args, cwd=build, check=True)
    if replacement:
        if "liblitryn_editing.a(editor_delete.c.o)" in read(out / (name + ".map")):
            fail(
                f"{name}: production stream unexpectedly extracted into reference/mutant executable"
            )


def generate():
    source = read(repo / "src/editor_delete.c")
    optimized = (
        "if (scan->have_previous && (scan->navigating || scan->validating ||\n"
        "                                (scan->surviving ? !scan->seam_checked : !scan->selected)))"
    )
    endpoint = (
        "                        .seam_checked = selected.start == domain.start + domain.suppressed_prefix ||\n"
        "                                        selected.end == domain.end - domain.suppressed_suffix,\n"
    )
    reference = replace_one(source, optimized, "if (scan->have_previous)", "consecutive-pair gate")
    reference = replace_one(reference, endpoint, "", "endpoint survivor seam")
    functions = {
        "litryn_editor_delete_" + f: f
        for f in (
            "select",
            "discover",
            "survivors",
            "state_bytes",
            "validate_range",
            "validate_document_seam",
            "validate_text_seam",
        )
    }
    functions["litryn_editor_boundary_query"] = "boundary_query"
    functions["litryn_editor_boundary_validate_range"] = "boundary_validate_range"
    functions["litryn_editor_boundary_validate_replacement"] = "boundary_validate_replacement"
    # Inspect real object exports, not just spelling in the source. New exports fail closed.
    original_obj = out / "production.o"
    compile_file(repo / "src/editor_delete.c", original_obj, "src/editor_delete.c")
    verify_symbols(original_obj, set(functions))
    for label, text in [("observed", source), ("reference", reference), ("full_pair", reference)]:
        renames = {
            name: "litryn_test_" + label + "_" + suffix for name, suffix in functions.items()
        }
        for name, renamed in renames.items():
            text = re.sub(r"\b" + name + r"\b", renamed, text)
        counters = {f"litryn_test_{label}_{suffix}" for suffix in ("traversed", "decoded_scalars")}
        if label != "full_pair":
            text = replace_one(
                text,
                "observe(&scan->measurement.spans_visited);",
                "observe(&scan->measurement.spans_visited);\n"
                f"    litryn_test_{label}_traversed += length;",
                "physical-byte observation",
            )
            before = "if (complete)\n        {"
            text = replace_one(
                text,
                before,
                before + f"\n            ++litryn_test_{label}_decoded_scalars;",
                "decoded-scalar observation",
            )
        text = (
            '#include "work_sharing.h"\n'
            + "".join("size_t " + counter + ";\n" for counter in sorted(counters))
            + text
        )
        path = out / (label + ".c")
        path.write_text(text)
        obj = out / (label + ".o")
        compile_file(path, obj, "src/editor_delete.c", ["-I" + str(repo / "tests/unicode")])
        verify_symbols(obj, set(renames.values()) | counters, functions)
    compile_file(
        repo / "tests/unicode/work_sharing.c", out / "harness.o", "tests/unicode/work_sharing.c"
    )
    copies = [out / (label + ".o") for label in ("observed", "reference", "full_pair")]
    link("work-sharing", [out / "harness.o", *copies], harness=True, replacement=False)
    (out / "integrated.c").write_text(reference)
    compile_file(out / "integrated.c", out / "integrated.o", "src/editor_delete.c")
    verify_symbols(out / "integrated.o", set(functions))
    if (build / f"CMakeFiles/{SESSION_TARGET}.dir/link.txt").is_file():
        link("session-reference", [out / "integrated.o"])
    else:
        print("SKIP: session-reference (this build has no session corpus)", flush=True)
    print("PASS: generated and linked isolated objects in", out, flush=True)
    if options.smoke:
        subprocess.run([str(out / "work-sharing"), "--smoke"], cwd=repo, check=True)
    if options.controls:
        controls(source, copies)


def controls(source, copies):
    mutants = [
        (
            "suffix",
            "for (size_t i = 0; i < length && scan->decoder.valid; ++i)",
            "for (size_t i = 0; i < length && scan->decoder.valid && !scan->selected && !scan->seam_checked; ++i)",
            "suffix",
            "selected.outcome == LITRYN_EDITOR_DELETE_NONINTERACTIVE",
        ),
        (
            "seam",
            "bool boundary = !scan->have_previous;",
            "if (scan->surviving && start >= scan->selection.end) scan->state = 0;\n"
            "    bool boundary = !scan->have_previous;",
            "seam",
            "selected.outcome == LITRYN_EDITOR_DELETE_SELECTED",
        ),
        (
            "fragment",
            "observe(&scan->measurement.fragments_visited);\n        if (fragment.origin.source_entry",
            "observe(&scan->measurement.fragments_visited);\n"
            "        scan->state = 0; scan->have_previous = false;\n        if (fragment.origin.source_entry",
            "atom",
            "selected.start == 1 && selected.end == 5",
        ),
        (
            "atom",
            "*out_selection = selected;\n    *out_measurement = measurement;",
            "if (selected.outcome == LITRYN_EDITOR_DELETE_SELECTED) --selected.end;\n"
            "    *out_selection = selected;\n    *out_measurement = measurement;",
            "atom",
            "selected.start == 1 && selected.end == 5",
        ),
        (
            "projected-fragment",
            "observe(&scan->measurement.fragments_visited);\n        scan->clip_start",
            "observe(&scan->measurement.fragments_visited);\n"
            "        scan->state = 0; scan->have_previous = false;\n        scan->clip_start",
            "projected-fragment",
            "outcome == LITRYN_EDITOR_BOUNDARY_FOUND && position == 9",
        ),
        (
            "navigation-suffix",
            "for (size_t i = 0; i < length && scan->decoder.valid; ++i)",
            "for (size_t i = 0; i < length && scan->decoder.valid && !scan->nav_found; ++i)",
            "navigation-suffix",
            "outcome == LITRYN_EDITOR_BOUNDARY_UNSUPPORTED",
        ),
    ]
    for name, before, after, control, assertion in mutants:
        path, obj = out / (name + ".c"), out / (name + ".o")
        path.write_text(replace_one(source, before, after, "mutation " + name))
        compile_file(path, obj, "src/editor_delete.c")
        link(name, [out / "harness.o", obj, *copies], harness=True)
        result = subprocess.run(
            [str(out / name), "--control", control], cwd=repo, capture_output=True, text=True
        )
        (out / (name + ".log")).write_text(result.stdout + result.stderr)
        if (
            result.returncode != 1
            or assertion not in result.stderr
            or any(
                marker in result.stderr
                for marker in ("AddressSanitizer", "LeakSanitizer", "runtime error:")
            )
        ):
            fail(
                f"{name}: expected ordinary exit 1 at {assertion!r}; "
                f"got {result.returncode}: {result.stderr}"
            )
        print("PASS:", name, "ordinary exit 1:", assertion, flush=True)


try:
    if out == build or out == repo or out.is_relative_to(repo / "src"):
        fail("OUTPUT must be a separate scratch/build subdirectory")
    out.mkdir(parents=True, exist_ok=True)
    commands = json.loads(read(build / "compile_commands.json"))
    cache = read(build / "CMakeCache.txt")
    match = re.search(r"^CMAKE_NM:FILEPATH=(.+)$", cache, re.MULTILINE)
    if match is None:
        fail("CMakeCache.txt has no CMAKE_NM; configure a native toolchain with object inspection")
    nm = match[1]
    generate()
except (RuntimeError, OSError, ValueError, subprocess.CalledProcessError) as error:
    sys.exit(f"work_sharing: {error}")
