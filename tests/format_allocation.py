"""Observe real document-format planning with Linux/glibc malloc interposition.

The caller allocator uses preallocated storage. A libc qsort positive control must
allocate observably, otherwise this platform cannot establish a negative result.
Production archives are linked unchanged. An isolated copy of the file-local sorter
also checks ordering/permutation and measures its CPU time, not publication or DOM.
"""

import argparse
import json
from pathlib import Path
import platform
import re
import shlex
import subprocess

repo = Path(__file__).resolve().parents[1]
p = argparse.ArgumentParser(description=__doc__)
p.add_argument("build", type=Path)
p.add_argument("output", type=Path)
p.add_argument("--expect-escape", action="store_true", help="baseline reproduction only")
p.add_argument(
    "--compare", type=Path, help="existing baseline witness for nine alternating matched samples"
)
p.add_argument("--samples", type=int, default=9)
a = p.parse_args()
assert a.samples > 0
if platform.system() != "Linux" or platform.libc_ver()[0] != "glibc":
    raise SystemExit(
        "BLOCKED: observation requires Linux/glibc; portable native witnesses still apply"
    )
build, out = a.build.resolve(), a.output.resolve()
out.mkdir(parents=True, exist_ok=True)
commands = json.loads((build / "compile_commands.json").read_text())
entry = next(c for c in commands if Path(c["file"]).resolve() == repo / "tests/test_forward_edit.c")
args = entry.get("arguments") or shlex.split(entry["command"])
if any("sanitize" in arg for arg in args):
    raise SystemExit(
        "BLOCKED: run this interposer separately from sanitizer allocator interception"
    )
compiler = args[0]
observer = out / "observer.so"
subprocess.run(
    [
        compiler,
        "-std=c17",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-Werror",
        "-O2",
        "-fPIC",
        "-shared",
        "-fno-builtin",
        str(repo / "tests/format_allocation_observer.c"),
        "-o",
        str(observer),
    ],
    check=True,
)
source = (repo / "src/authored_edit_range.c").read_text()
if "qsort(edits, count," in source:
    first = source.index("static int format_edit_order(")
    sorter = source[first : source.index("static litryn_result format_map_endpoint(", first)]
    sorter += (
        "\nstatic void format_edits_order(litryn_authored_plan_edit *edits, size_t count)\n"
        "{ qsort(edits, count, sizeof(*edits), format_edit_order); }\n"
    )
else:
    first = source.index("static void format_edit_sift(")
    sorter = source[first : source.index("static litryn_result format_map_endpoint(", first)]
driver = out / "driver.c"
driver.write_text(
    r"""
#include "authored_plan_build.h"
void litryn_test_allocation_begin(void);
void litryn_test_allocation_end(void);
#define LITRYN_TEST_FORMAT_BEGIN() litryn_test_allocation_begin()
#define LITRYN_TEST_FORMAT_END() litryn_test_allocation_end()
int litryn_test_forward_main(int argc, char **argv);
#define main litryn_test_forward_main
#include "test_forward_edit.c"
#undef main
"""
    + sorter
    + r"""
static int control_order(const void *left, const void *right)
{
    const litryn_authored_plan_edit *a = left, *b = right;
    return a->start < b->start ? -1 : a->start > b->start ? 1 : 0;
}
static bool order_cases(size_t samples)
{
    const size_t counts[] = {0, 1, 2, 3, 32, 64, 128, 1024};
    litryn_authored_plan_edit records[1024];
    for (size_t c = 0; c < sizeof(counts) / sizeof(*counts); ++c)
        for (size_t shape = 0; shape < 4; ++shape)
            for (size_t sample = 0; sample < samples; ++sample)
            {
                const size_t count = counts[c];
                double micros = 0;
                for (size_t repeat = 0; repeat < 64; ++repeat)
                {
                    for (size_t i = 0; i < count; ++i)
                    {
                        const size_t key = shape == 0 ? i : shape == 1 ? count - 1 - i :
                            (i % 2 == 0 ? i / 2 : count - 1 - i / 2);
                        records[i] = (litryn_authored_plan_edit){.start = shape == 3 ? key / 2 : key,
                            .delete_length = key, .insert = (const unsigned char *)"x", .insert_length = key + 1};
                    }
                    const clock_t start = clock();
                    format_edits_order(records, count);
                    micros += (double)(clock() - start) * 1000000.0 / CLOCKS_PER_SEC;
                    bool seen[1024] = {false};
                    for (size_t i = 0; i < count; ++i)
                    {
                        CHECK(records[i].start == (shape == 3 ? i / 2 : i));
                        CHECK(records[i].delete_length < count && !seen[records[i].delete_length]);
                        seen[records[i].delete_length] = true;
                        CHECK(records[i].insert_length == records[i].delete_length + 1 && records[i].insert[0] == 'x');
                    }
                }
                printf("ordering count=%zu shape=%zu sample=%zu us=%.6f\n", count, shape, sample, micros / 64.0);
            }
    litryn_authored_plan_edit extreme[] = {{.start = SIZE_MAX}, {.start = 0}, {.start = SIZE_MAX - 1}, {.start = 1}};
    const size_t expected[] = {0, 1, SIZE_MAX - 1, SIZE_MAX};
    format_edits_order(extreme, 4);
    for (size_t i = 0; i < 4; ++i) CHECK(extreme[i].start == expected[i]);
    return true;
}
int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "control") == 0)
    {
        litryn_authored_plan_edit records[1024];
        const size_t counts[] = {32, 64, 128, 1024};
        printf("control record_bytes=%zu\n", sizeof(records[0]));
        for (size_t c = 0; c < sizeof(counts) / sizeof(*counts); ++c)
        {
            for (size_t i = 0; i < counts[c]; ++i)
                records[i] = (litryn_authored_plan_edit){.start = i};
            printf("control edits=%zu\n", counts[c]);
            litryn_test_allocation_begin();
            qsort(records, counts[c], sizeof(records[0]), control_order);
            litryn_test_allocation_end();
        }
        return EXIT_SUCCESS;
    }
    if (argc == 3 && strcmp(argv[1], "order") == 0)
        return order_cases((size_t)strtoul(argv[2], NULL, 10)) ? EXIT_SUCCESS : EXIT_FAILURE;
    if (argc != 3) return EXIT_FAILURE;
    return document_format_large((size_t)strtoul(argv[1], NULL, 10),
                                 (size_t)strtoul(argv[2], NULL, 10)) ? EXIT_SUCCESS : EXIT_FAILURE;
}
"""
)
obj = out / "driver.o"
compile_args = args.copy()
compile_args[compile_args.index("-c") + 1] = str(driver)
compile_args[compile_args.index("-o") + 1] = str(obj)
compile_args += ["-I" + str(repo / "tests"), "-I" + str(repo / "src")]
subprocess.run(compile_args, cwd=entry["directory"], check=True)
link = shlex.split((build / "CMakeFiles/litryn_forward_edit_tests.dir/link.txt").read_text())
link = [x for x in link if not x.startswith("-Wl,--dependency-file=")]
old = next(x for x in link if x.endswith("/test_forward_edit.c.o"))
link[link.index(old)] = str(obj)
exe = out / "witness"
link[link.index("-o") + 1] = str(exe)
link.insert(next(i for i, x in enumerate(link) if x.startswith("liblitryn")), str(observer))
subprocess.run(link, cwd=build, check=True)
control = subprocess.check_output([str(exe), "control"], text=True)
(out / "control.log").write_text(control)
print(platform.libc_ver(), control, end="", flush=True)
traffic = lambda text: [
    tuple(map(int, row)) for row in re.findall(r"system calls=(\d+) bytes=(\d+) frees=(\d+)", text)
]
assert traffic(control)[-1][0] > 0, (
    "BLOCKED: libc qsort allocation positive control was not detected"
)
print("PASS shared-library allocation positive control", flush=True)
for count in [32, 64, 512]:
    result = subprocess.check_output([str(exe), str(count), str(a.samples)], text=True)
    (out / f"planning-{count}.log").write_text(result)
    observed = traffic(result)
    assert len(observed) == 4 * a.samples
    assert (
        all(c > 0 for c, _, _ in observed)
        if a.expect_escape
        else all(c == b == f == 0 for c, b, f in observed)
    )
    print(
        f"PASS real planning paragraphs={count} samples={a.samples} escaped_calls={sum(c for c, _, _ in observed)}",
        flush=True,
    )
result = subprocess.check_output([str(exe), "order", str(a.samples)], text=True)
(out / "ordering.log").write_text(result)
print(
    "PASS independent ordering/permutation witnesses: ordered, reverse, interleaved, duplicate keys",
    flush=True,
)

if a.compare:
    paired = []
    for sample in range(9):
        pair = {}
        for label, executable in (
            [("before", a.compare.resolve()), ("after", exe)]
            if sample % 2 == 0
            else [("after", exe), ("before", a.compare.resolve())]
        ):
            text = subprocess.check_output([str(executable), "64", "1"], text=True)
            (out / f"paired-{sample}-{label}.log").write_text(text)
            ordering = subprocess.check_output([str(executable), "order", "1"], text=True)
            (out / f"paired-order-{sample}-{label}.log").write_text(ordering)
            pair[label] = [
                dict(re.findall(r"(\w+)=([0-9.]+)", line))
                for line in text.splitlines()
                if line.startswith("format allocation")
            ]
        for old, new in zip(pair["before"], pair["after"]):
            assert {k: v for k, v in old.items() if k != "plan_us"} == {
                k: v for k, v in new.items() if k != "plan_us"
            }
        paired.append(pair)
    (out / "paired.json").write_text(json.dumps(paired, indent=2) + "\n")
    print(
        "PASS nine alternating matched planner/ordering samples: identical caller allocation/work/batches",
        flush=True,
    )
